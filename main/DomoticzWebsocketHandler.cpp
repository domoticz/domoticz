#include "stdafx.h"
#include "DomoticzWebsocketHandler.h"

#include <utility>
#include <algorithm>
#include "mainworker.h"
#include "Helper.h"
#include "json_helper.h"
#include <libwebem/cWebem.h>
#include <libwebem/session.h>
#include "Logger.h"
#include "SQLHelper.h"
#include "WebServer.h"
#include "../hardware/plugins/PluginWebSocketRegistry.h"
#include "../hardware/plugins/PluginWebSocketBridge.h"


namespace http {
	namespace server {

		CDomoticzWebsocketHandler::CDomoticzWebsocketHandler(cWebem* pWebem, std::function<void(const std::string& packet_data)> _MyWrite, const WebEmSession& session)
			: MyWrite(std::move(_MyWrite))
			, m_session(session)
			, myWebem(pWebem)
			, m_Push(this)
		{
			_log.Debug(DEBUG_WEBSERVER, "WebSocket: handler created");
		}

		CDomoticzWebsocketHandler::~CDomoticzWebsocketHandler()
		{
			_log.Debug(DEBUG_WEBSERVER, "WebSocket: handler destroyed");
			Stop();
		}

		void CDomoticzWebsocketHandler::Start()
		{
			// Refused in OnUpgrade: the close frame follows the 101 response, so do
			// not register for pushes or start the worker for this connection.
			if (m_close_requested.load())
				return;
			if (m_started.exchange(true))
				return;
			RequestStart();

			m_Push.Start();

			//Start worker thread
			m_thread = std::make_shared<std::thread>([this] { Do_Work(); });
			_log.Debug(DEBUG_WEBSERVER, "WebSocket: handler started");
		}

		void CDomoticzWebsocketHandler::Stop()
		{
			if (!m_started.exchange(false))
				return;
			_log.Debug(DEBUG_WEBSERVER, "WebSocket: handler stopping");
			m_Push.Stop();
			{
				std::unique_lock<std::mutex> lock(m_pending_mutex);
				m_pending_device_updates.clear();
				m_pending_scene_updates.clear();
			}
			RequestStop();
			m_stop_requested.store(true);
			m_pending_cv.notify_one();
			if (m_thread)
			{
				m_thread->join();
				m_thread.reset();
			}
			_log.Debug(DEBUG_WEBSERVER, "WebSocket: handler stopped");
		}

		void CDomoticzWebsocketHandler::OnUpgrade(const WebsocketUpgradeInfo& info)
		{
			{
				std::unique_lock<std::mutex> lock(m_close_mutex);
				m_close_fn = info.close;
			}
			// The library checks the Origin of upgrades without a session cookie
			// (trusted network, no users). A cookie login is checked here, and only
			// when 'Allowed CORS origins' has entries: SameSite keeps the cookie from
			// other sites, but not from another origin of the same site (another port
			// on this host, a sibling subdomain). With an empty list every origin is
			// accepted, so a reverse proxy that rewrites the Host header keeps working.
			if (m_session.id.empty() || m_session.istrustednetwork)
				return;
			if (IsUpgradeOriginAllowed(info))
				return;
			_log.Log(LOG_STATUS,
				 "WebSocket: refused connection from %s (user '%s'): 'Allowed CORS origins' (Settings/Security) has entries, and Origin '%s' is neither listed there nor the same as "
				 "Host '%s'. Add the address the browser uses (for example https://domoticz.example.com) to that list",
				 info.remote_address.c_str(), m_session.username.c_str(), info.origin.c_str(), info.host.c_str());
			RequestClose(ws_close_code::policy_violation, "origin not allowed");
		}

		void CDomoticzWebsocketHandler::GetCloseStatus(uint16_t& code, std::string& reason)
		{
			std::unique_lock<std::mutex> lock(m_close_mutex);
			if (m_close_code == 0)
				return;
			code = m_close_code;
			reason = m_close_reason;
		}

		bool CDomoticzWebsocketHandler::RequestClose(const uint16_t code, const std::string& reason)
		{
			std::function<void(uint16_t, const std::string&)> fn;
			{
				std::unique_lock<std::mutex> lock(m_close_mutex);
				if (!m_close_fn || m_close_requested.load())
					return false;
				m_close_requested.store(true);
				// Also kept for GetCloseStatus: a message arriving before the close
				// is out makes Handle() return false, which must not change the code.
				m_close_code = code;
				m_close_reason = reason;
				fn = m_close_fn;
			}
			// Outside the lock: the call only posts the close to the connection.
			fn(code, reason);
			return true;
		}

		bool CDomoticzWebsocketHandler::CloseAfterReply(const uint16_t code, const std::string& reason)
		{
			// Only for a message from the client: the library asks GetCloseStatus on
			// the io thread right after Handle() returned false.
			std::unique_lock<std::mutex> lock(m_close_mutex);
			if (m_close_code == 0)
			{
				m_close_code = code;
				m_close_reason = reason;
			}
			m_close_requested.store(true);
			return false;
		}

		namespace
		{
			// Splits "host[:port]" (IPv6 literal in brackets, brackets kept) as found in
			// a Host header or after the scheme of an Origin. False if malformed.
			bool SplitHostPort(const std::string& hostport, std::string& host, std::string& port)
			{
				port.clear();
				if (hostport.empty())
					return false;
				if (hostport.front() == '[')
				{
					size_t closeBracket = hostport.find(']');
					if (closeBracket == std::string::npos)
						return false;
					host = hostport.substr(0, closeBracket + 1);
					std::string rest = hostport.substr(closeBracket + 1);
					if (!rest.empty())
					{
						if (rest.front() != ':')
							return false;
						port = rest.substr(1);
					}
				}
				else
				{
					size_t colon = hostport.find(':');
					if (colon == std::string::npos)
						host = hostport;
					else
					{
						if (hostport.find(':', colon + 1) != std::string::npos)
							return false; // unbracketed IPv6 literal
						host = hostport.substr(0, colon);
						port = hostport.substr(colon + 1);
					}
				}
				return !host.empty();
			}

			// True when the Origin names the same host and port as the Host header of
			// the upgrade request, the default port of the Origin's scheme meaning
			// "no port". The scheme itself is not compared, on purpose: a reverse
			// proxy that ends TLS and keeps the Host header must still match. The gap
			// this leaves: with a Host header without port, both http://host and
			// https://host match, whichever of the two the connection came in on, so
			// a page served by something else on the other default port of the same
			// host name counts as same origin.
			bool IsSameOrigin(const std::string& origin, const std::string& hostHeader)
			{
				std::string hostport;
				std::string defaultPort;
				if (origin.compare(0, 7, "http://") == 0)
				{
					hostport = origin.substr(7);
					defaultPort = "80";
				}
				else if (origin.compare(0, 8, "https://") == 0)
				{
					hostport = origin.substr(8);
					defaultPort = "443";
				}
				else
					return false; // "null" and other schemes
				if (hostport.find('/') != std::string::npos)
					return false;

				std::string originHost, originPort, hostHost, hostPort;
				if (!SplitHostPort(hostport, originHost, originPort) || !SplitHostPort(hostHeader, hostHost, hostPort))
					return false;
				if (originPort == defaultPort)
					originPort.clear();
				if (hostPort == defaultPort)
					hostPort.clear();
				return boost::iequals(originHost, hostHost) && (originPort == hostPort);
			}
		} // namespace

		bool CDomoticzWebsocketHandler::IsUpgradeOriginAllowed(const WebsocketUpgradeInfo& info) const
		{
			// No entries in the list: origins are not checked. The trusted-network
			// CORS option on its own does not count as an entry, it only adds origins
			// that may access the API and so cannot be meant to refuse any.
			std::string sAllowedCorsOrigins;
			m_sql.GetPreferencesVar("WebAllowedCORSOrigins", sAllowedCorsOrigins);
			if (CWebServer::ParseCorsOrigins(sAllowedCorsOrigins).empty())
				return true;
			if (IsSameOrigin(info.origin, info.host))
				return true;
			// The same list (and trusted-network option) that grants cross-origin
			// HTTP API access; read here, never widened.
			return myWebem->IsCorsOriginAllowed(info.origin);
		}

		// True when the session store still has this session and the account behind
		// it still allows this connection: active, and with no fewer rights than it
		// was opened with. Only the database is used, so it works on any thread.
		bool CDomoticzWebsocketHandler::GetValidStoredSession(WebEmStoredSession& stored) const
		{
			session_store_impl_ptr store = myWebem->GetSessionStore();
			if (store == nullptr)
				return false;
			stored = store->GetSession(m_session.id);
			if (stored.id.empty())
				return false;
			// Disabling a user keeps the stored sessions, and so does deleting,
			// renaming or demoting the account a user does this to himself with. The
			// library refuses to restore the first three, so end them here as well.
			unsigned long userID = 0;
			bool bAllVisible = false;
			if (!CWebServer::ResolveSharedDevicesUser(stored.username, userID, bAllVisible))
				return false;
			if (userID == 0)
				return true; // access token, no row in Users
			std::vector<std::vector<std::string>> result = m_sql.safe_query("SELECT Rights FROM Users WHERE (ID == %lu)", userID);
			// Higher rights are fine: a web server that did not reload its users (HTTP
			// or HTTPS, whichever did not handle the change) still opens connections
			// with the old ones, which must not be closed over and over.
			return !result.empty() && (atoi(result[0][0].c_str()) >= static_cast<int>(m_session.rights));
		}

		bool CDomoticzWebsocketHandler::IsSessionEnded(const bool bCheckStore)
		{
			// No login session to end (basic auth, no users). A trusted network needs
			// none either: the library keeps the id of a cookie such a client still
			// holds without having that session in memory.
			if (m_session.id.empty() || m_session.istrustednetwork)
				return false;
			const time_t now = mytime(nullptr);
			WebEmStoredSession stored;
			WebEmSession current;
			if (myWebem->GetSession(m_session.id, current))
			{
				// Should it leave memory, ask the store at once
				m_store_verified_at = 0;
				if (current.expires < now)
					return true;
				return bCheckStore && !GetValidStoredSession(stored);
			}
			// Not in memory does not mean ended: every reload of the users empties
			// that list, and the next HTTP request restores the session from the
			// store. The store decides, asked at most every other second; a logout
			// removes the session there too and is noticed within about two seconds.
			const time_t verifiedAt = m_store_verified_at;
			if (!bCheckStore && (now >= verifiedAt) && (now - verifiedAt < 2))
				return false;
			if (!GetValidStoredSession(stored) || (stored.expires < now))
				return true;
			// The library renews the session of an open WebSocket only while it is in
			// memory, so do the same here, with its timing: ten more minutes once less
			// than five are left. This only updates an existing row.
			constexpr time_t kRenewBelow = 300;
			constexpr time_t kRenewedLifetime = 600;
			if (stored.expires - now < kRenewBelow)
				myWebem->GetSessionStore()->RenewSessionExpiration(m_session.id, now + kRenewedLifetime);
			m_store_verified_at = now;
			return false;
		}

		void CDomoticzWebsocketHandler::Do_Work()
		{
			// The session store is a database lookup; a session that is in memory is
			// only looked up there now and then.
			constexpr time_t kSessionStoreCheckInterval = 30;
			time_t lastSentDateTime = 0;
			time_t lastSessionCheck = 0;
			time_t lastSessionStoreCheck = mytime(nullptr);

			while (true)
			{
				std::vector<uint64_t> devicesToProcess;
				std::vector<uint64_t> scenesToProcess;
				{
					std::unique_lock<std::mutex> lock(m_pending_mutex);
					m_pending_cv.wait_for(lock, std::chrono::milliseconds(1000), [this] {
						return m_stop_requested.load() || !m_pending_device_updates.empty() || !m_pending_scene_updates.empty();
					});
					if (m_stop_requested.load())
						break;
					devicesToProcess.assign(m_pending_device_updates.begin(), m_pending_device_updates.end());
					m_pending_device_updates.clear();
					scenesToProcess.assign(m_pending_scene_updates.begin(), m_pending_scene_updates.end());
					m_pending_scene_updates.clear();
				}

				time_t atime = mytime(nullptr);
				if (!m_close_requested.load() && (atime != lastSessionCheck))
				{
					lastSessionCheck = atime;
					bool bCheckStore = (atime - lastSessionStoreCheck >= kSessionStoreCheckInterval);
					if (bCheckStore)
						lastSessionStoreCheck = atime;
					if (IsSessionEnded(bCheckStore))
					{
						_log.Debug(DEBUG_WEBSERVER, "WebSocket: login session of user '%s' ended, closing connection", m_session.username.c_str());
						RequestClose(kCloseSessionEnded, "session ended");
					}
				}
				// Closing: nothing more is sent, and the connection may be gone.
				if (m_close_requested.load())
					continue;

				if (!devicesToProcess.empty())
					ProcessDeviceUpdates(devicesToProcess);
				for (uint64_t sceneIdx : scenesToProcess)
					ProcessSceneUpdate(sceneIdx);

				if (atime % 10 == 0 && atime != lastSentDateTime)
				{
					lastSentDateTime = atime;
					SendDateTime();
				}
			}
		}

		// Returning false (a message from the client only, outbound == false) closes
		// the connection with the status set through CloseAfterReply.
		bool CDomoticzWebsocketHandler::Handle(const std::string& packet_data, bool outbound)
		{
			// A close is on its way: nothing more from the client is acted upon.
			if (!outbound && m_close_requested.load())
				return false;
			if (!outbound && IsSessionEnded(false))
			{
				_log.Debug(DEBUG_WEBSERVER, "WebSocket: message after the login session of user '%s' ended, closing connection", m_session.username.c_str());
				return CloseAfterReply(kCloseSessionEnded, "session ended");
			}
			try
			{
				Json::Value value;
				if (!ParseJSon(packet_data, value) || !value.isObject())
				{
					if (outbound)
						return true;
					_log.Log(LOG_ERROR, "WebSocket: message from %s is not a JSON object, closing connection", m_session.remote_host.c_str());
					return CloseAfterReply(ws_close_code::policy_violation, "message is not a JSON object");
				}

				std::string szEvent = value["event"].asString();

				if (szEvent.find("request") != std::string::npos)
				{
					if (HandleRequest(szEvent, value, outbound))
						return true;
				}
				else if (szEvent == "subscribe")
				{
					if (HandleSubscribe(szEvent, value, outbound))
						return true;
				}
				else if (szEvent == "unsubscribe")
				{
					if (HandleUnsubscribe(szEvent, value, outbound))
						return true;
				}
				else if (szEvent == "unsubscribe_devices")
				{
					if (HandleUnsubscribeDevices(value, outbound))
						return true;
				}
				else if (szEvent == "plugin_command")
				{
					if (HandlePluginCommand(value, packet_data.size(), outbound))
						return true;
					std::unique_lock<std::mutex> lock(m_close_mutex);
					if (m_close_code != 0)
						return false; // answered, and closing (CloseAfterReply)
				}
			}
			catch (std::exception& e)
			{
				_log.Log(LOG_ERROR, "WebsocketHandler::%s Exception: %s", __func__, e.what());
			}

			Json::Value jsonValue;
			jsonValue["error"] = "Internal Server Error!!";
			jsonValue["event"] = "response";
			std::string response = JSonToFormatString(jsonValue);
			MyWrite(response);
			return true;
		}

		bool CDomoticzWebsocketHandler::HandleRequest(const std::string& szEvent, const Json::Value& value, const bool outbound)
		{
			WebEmSession session = m_session; // local copy — thread-safe
			request req;
			req.method = "GET";
			std::string querystring = value["query"].asString();
			req.uri = myWebem->GetWebRoot() + "/json.htm?" + querystring;
			req.http_version_major = 1;
			req.http_version_minor = 1;
			req.headers.resize(0); // todo: do we need any headers?
			req.content.clear();
			reply rep;
			if (myWebem->CheckForPageOverride(session, req, rep)) {
				if (rep.status == reply::ok) {

					bool bInternal = false;
					if (value.isMember("internal"))
						bInternal = value["internal"].asBool();

					if ((!bInternal) && (querystring.find("param=getdevices") != std::string::npos))
					{
						std::vector<uint64_t> newDevices;
						if (querystring.find("rid=") != std::string::npos)
						{
							//We are interested in certain devices only
							std::string tstring = querystring.substr(querystring.find("rid=") + 4);
							size_t pos = tstring.find("&");
							if (pos != std::string::npos)
							{
								tstring = tstring.substr(0, pos);
							}
							std::vector<std::string> strarray;
							StringSplit(tstring, ",", strarray);
							for (const auto& itt : strarray)
							{
								newDevices.push_back(std::stoull(itt));
							}
						}
						std::unique_lock<std::mutex> devLock(m_subscribed_devices_mutex);
						m_subscribed_devices.clear();
						for (uint64_t devIDX : newDevices)
						{
							m_subscribed_devices[devIDX] = true;
						}
						m_device_updates_active.store(true);
					}

					Json::Value jsonValue;
					jsonValue["request"] = szEvent;
					jsonValue["event"] = "response";
					jsonValue["requestid"] = value["requestid"];
					jsonValue["data"] = rep.content;
					std::string response = JSonToFormatString(jsonValue);
					MyWrite(response);
					return true;
				}
			}
			return false;
		}

		bool CDomoticzWebsocketHandler::HandleSubscribe(const std::string& szEvent, const Json::Value& value, const bool outbound)
		{
			std::string szTopic = value["topic"].asString();
			if (szTopic.empty())
				return false;

			// Plugin topics require the same rights as the inbound plugin_command path.
			if (szTopic.compare(0, 7, "plugin:") == 0)
			{
				if (m_session.rights < URIGHTS_SWITCHER || m_session.rights > URIGHTS_ADMIN)
				{
					_log.Log(LOG_ERROR, "WebSocket subscribe: rejected plugin topic '%s', insufficient rights (user '%s')", szTopic.c_str(), m_session.username.c_str());
					Json::Value resp;
					resp["request"] = szEvent;
					resp["event"] = "subscribed";
					resp["requestid"] = value["requestid"];
					resp["error"] = "Forbidden";
					MyWrite(JSonToFormatString(resp));
					return true;
				}
			}

			// The live log holds admin-only data (usernames, IP addresses, unshared device names)
			if (szTopic == "log" && m_session.rights != URIGHTS_ADMIN)
			{
				_log.Debug(DEBUG_WEBSERVER, "WebSocket subscribe: rejected log topic, insufficient rights (user '%s')", m_session.username.c_str());
				Json::Value resp;
				resp["request"] = szEvent;
				resp["event"] = "subscribed";
				resp["requestid"] = value["requestid"];
				resp["error"] = "Forbidden";
				MyWrite(JSonToFormatString(resp));
				return true;
			}

			subscribeTo(szTopic);
			Json::Value jsonValue;
			jsonValue["request"] = szEvent;
			jsonValue["event"] = "subscribed";
			jsonValue["requestid"] = value["requestid"];
			std::string response = JSonToFormatString(jsonValue);
			MyWrite(response);
			return true;
		}

		bool CDomoticzWebsocketHandler::HandleUnsubscribe(const std::string& szEvent, const Json::Value& value, const bool outbound)
		{
			std::string szTopic = value["topic"].asString();
			if (szTopic.empty())
				return false;

			unsubscribeFrom(szTopic);
			Json::Value jsonValue;
			jsonValue["request"] = szEvent;
			jsonValue["event"] = "unsubscribed";
			jsonValue["requestid"] = value["requestid"];
			std::string response = JSonToFormatString(jsonValue);
			MyWrite(response);
			return true;
		}


		bool CDomoticzWebsocketHandler::HandleUnsubscribeDevices(const Json::Value& value, const bool outbound)
		{
			std::unique_lock<std::mutex> devLock(m_subscribed_devices_mutex);
			m_device_updates_active.store(false);
			m_subscribed_devices.clear();
			return true;
		}

		bool CDomoticzWebsocketHandler::subscribeTo(const std::string& szTopic)
		{
			std::unique_lock<std::mutex> lock(m_subscribe_mutex);
			m_subscribed_topics[szTopic] = true;
			return true;
		}

		bool CDomoticzWebsocketHandler::unsubscribeFrom(const std::string& szTopic)
		{
			std::unique_lock<std::mutex> lock(m_subscribe_mutex);
			return m_subscribed_topics.erase(szTopic) > 0;
		}

		bool CDomoticzWebsocketHandler::isSubscribed(const std::string& szTopic)
		{
			std::unique_lock<std::mutex> lock(m_subscribe_mutex);
			return (m_subscribed_topics.find(szTopic) != m_subscribed_topics.end());
		}

		void CDomoticzWebsocketHandler::OnDeviceChanged(const uint64_t DeviceRowIdx)
		{
			if (!m_device_updates_active.load())
				return;
			{
				std::unique_lock<std::mutex> lock(m_subscribed_devices_mutex);
				if (!m_subscribed_devices.empty() && m_subscribed_devices.find(DeviceRowIdx) == m_subscribed_devices.end())
					return;
			}
			{
				std::unique_lock<std::mutex> lock(m_pending_mutex);
				m_pending_device_updates.insert(DeviceRowIdx);
			}
			m_pending_cv.notify_one();
		}

		void CDomoticzWebsocketHandler::OnSceneChanged(const uint64_t SceneRowIdx)
		{
			{
				std::unique_lock<std::mutex> lock(m_pending_mutex);
				m_pending_scene_updates.insert(SceneRowIdx);
			}
			m_pending_cv.notify_one();
		}

		void CDomoticzWebsocketHandler::ProcessDeviceUpdates(const std::vector<uint64_t>& deviceIndices)
		{
			try
			{
				std::string ridStr;
				for (size_t i = 0; i < deviceIndices.size(); ++i)
				{
					if (i > 0) ridStr += ',';
					ridStr += std::to_string(deviceIndices[i]);
				}
				std::string query = "type=command&param=getdevices&rid=" + ridStr;
				Json::Value request;
				request["event"] = "device_request";
				request["internal"] = true;
				request["requestid"] = -1;
				request["query"] = query;
				std::string packet = JSonToFormatString(request);
				Handle(packet, true);
			}
			catch (std::exception& e)
			{
				_log.Log(LOG_ERROR, "WebsocketHandler::%s Exception: %s", __func__, e.what());
			}
		}

		void CDomoticzWebsocketHandler::ProcessSceneUpdate(const uint64_t SceneRowIdx)
		{
			try
			{
				std::string query = "type=command&param=getscenes&rid=" + std::to_string(SceneRowIdx);
				Json::Value request;
				request["event"] = "scene_request";
				request["requestid"] = -1;
				request["query"] = query;
				std::string packet = JSonToFormatString(request);
				Handle(packet, true);
			}
			catch (std::exception& e)
			{
				_log.Log(LOG_ERROR, "WebsocketHandler::%s Exception: %s", __func__, e.what());
			}
		}

		void CDomoticzWebsocketHandler::SendNotification(const std::string& Subject, const std::string& Text, const std::string& ExtraData, const int Priority, const std::string& Sound, const bool bFromNotification)
		{
			Json::Value json;
			json["event"] = "notification";
			json["Subject"] = Subject;
			json["Text"] = Text;
			json["ExtraData"] = ExtraData;
			json["Priority"] = Priority;
			json["Sound"] = Sound;
			json["bFromNotification"] = bFromNotification;
			std::string response = json.toStyledString();
			MyWrite(response);
		}

		void CDomoticzWebsocketHandler::SendDateTime()
		{
			if (!m_mainworker.m_LastSunriseSet.empty())
			{
				std::vector<std::string> strarray;
				StringSplit(m_mainworker.m_LastSunriseSet, ";", strarray);
				if (strarray.size() == 10)
				{
					char szTmp[100];
					struct tm loctime;
					time_t now = mytime(nullptr);

					localtime_r(&now, &loctime);
					strftime(szTmp, 80, "%Y-%m-%d %X", &loctime);

					Json::Value json;

					json["event"] = "date_time";
					json["ServerTime"] = szTmp;
					json["Sunrise"] = strarray[0];
					json["Sunset"] = strarray[1];
					std::string response = json.toStyledString();
					MyWrite(response);
				}
			}
		}

		void CDomoticzWebsocketHandler::SendLogMessage(const int iLevel, const std::string& szMessage)
		{
			if (!isSubscribed("log"))
				return;
			if (m_session.rights != URIGHTS_ADMIN)
				return;
			Json::Value json;
			json["event"] = "log";
			json["level"] = iLevel;
			json["message"] = szMessage;
			std::string response = json.toStyledString();
			MyWrite(response);
		}

		// Maximum byte length accepted for a plugin_command (64 KiB).
		// DoS protection: caps the per-message allocation on the plugin's queue so
		// that a misbehaving or compromised frontend cannot exhaust process memory
		// by flooding large payloads before the plugin worker thread drains them.
		static constexpr size_t kPluginCommandMaxPayloadBytes = 65536;

		bool CDomoticzWebsocketHandler::HandlePluginCommand(const Json::Value& value, const size_t messageSize, const bool outbound)
		{
			// Security: only URIGHTS_SWITCHER or above may send commands.
			// This mirrors the rights level enforced for device-command operations
			// (Cmd_UpdateDevice and sSwitcherCommands in WebServerCommands.cpp).
			// The upper-bound guard rejects URIGHTS_NONE (254) and URIGHTS_CLIENTID (255)
			// which are numerically above URIGHTS_ADMIN (2) and must not be allowed.
			if (m_session.rights < URIGHTS_SWITCHER || m_session.rights > URIGHTS_ADMIN)
			{
				_log.Log(LOG_ERROR, "WebSocket plugin_command: rejected, insufficient rights (user '%s')", m_session.username.c_str());
				Json::Value resp;
				resp["event"] = "plugin_command_ack";
				resp["error"] = "Forbidden";
				MyWrite(JSonToFormatString(resp));
				return true;
			}

			// Validate required fields.
			if (!value.isMember("plugin") || !value["plugin"].isString())
			{
				_log.Log(LOG_ERROR, "WebSocket plugin_command: missing or non-string 'plugin' field");
				return false;
			}
			const std::string pluginKey = value["plugin"].asString();
			if (pluginKey.empty())
			{
				_log.Log(LOG_ERROR, "WebSocket plugin_command: empty 'plugin' field");
				return false;
			}
			if (!value.isMember("data"))
			{
				_log.Log(LOG_ERROR, "WebSocket plugin_command: missing 'data' field");
				return false;
			}

			// Serialise the data payload for the plugin queue.
			std::string dataStr;
			const Json::Value& dataVal = value["data"];
			if (dataVal.isString())
				dataStr = dataVal.asString();
			else
				dataStr = JSonToRawString(dataVal);

			// Reject oversized payloads before touching any plugin state: the client
			// is answered and then disconnected with 1009. A message that is within
			// the limit as a whole is always accepted, whatever its data grows to
			// when written out again here (0.1 becomes 0.10000000000000001): that is
			// what sendPluginCommand in livesocket.js checks before sending. A larger
			// message is accepted when its data alone is within the limit.
			if ((messageSize > kPluginCommandMaxPayloadBytes) && (dataStr.size() > kPluginCommandMaxPayloadBytes))
			{
				_log.Log(LOG_ERROR, "WebSocket plugin_command: payload too large (%zu bytes, max %zu), closing connection", dataStr.size(), kPluginCommandMaxPayloadBytes);
				Json::Value resp;
				resp["event"] = "plugin_command_ack";
				resp["plugin"] = pluginKey;
				resp["error"] = "Payload too large";
				resp["delivered"] = 0;
				MyWrite(JSonToFormatString(resp));
				if (outbound)
					return true;
				return CloseAfterReply(ws_close_code::message_too_big, "plugin_command payload too large");
			}

			// Determine target instance(s).
			std::vector<int> hwIds = CPluginWebSocketRegistry::Get().GetInstances(pluginKey);
			if (hwIds.empty())
			{
				_log.Debug(DEBUG_WEBSERVER, "WebSocket plugin_command: no running instances for plugin '%s'", pluginKey.c_str());
				_log.Log(LOG_STATUS, "WebSocket plugin_command: plugin '%s' is not subscribed or not running (check plugin key)", pluginKey.c_str());
				Json::Value resp;
				resp["event"] = "plugin_command_ack";
				resp["plugin"] = pluginKey;
				resp["delivered"] = 0;
				MyWrite(JSonToFormatString(resp));
				return true;
			}

			// Optional single-instance targeting.
			if (value.isMember("hwid") && value["hwid"].isInt())
			{
				int targetHwId = value["hwid"].asInt();
				hwIds.erase(
					std::remove_if(hwIds.begin(), hwIds.end(), [targetHwId](int id) { return id != targetHwId; }),
					hwIds.end());
			}

			// Fan out — each call is non-blocking (enqueues onto the plugin's own queue).
			int delivered = 0;
			for (int hwId : hwIds)
			{
				if (Plugins::EnqueueWebSocketMessage(hwId, dataStr))
					++delivered;
			}

			_log.Debug(DEBUG_WEBSERVER, "WebSocket plugin_command: plugin '%s', delivered to %d instance(s)", pluginKey.c_str(), delivered);

			Json::Value resp;
			resp["event"] = "plugin_command_ack";
			resp["plugin"] = pluginKey;
			resp["delivered"] = delivered;
			MyWrite(JSonToFormatString(resp));
			return true;
		}

		void CDomoticzWebsocketHandler::SendPluginMessage(const std::string& pluginKey, int hwId, const std::string& jsonPayload)
		{
			if (m_session.rights < URIGHTS_SWITCHER || m_session.rights > URIGHTS_ADMIN)
				return;
			if (!isSubscribed("plugin:" + pluginKey))
				return;
			try
			{
				Json::Value json;
				json["event"] = "plugin";
				json["plugin"] = pluginKey;
				json["hwid"] = hwId;
				Json::Value data;
				if (ParseJSon(jsonPayload, data))
					json["data"] = data;
				else
					json["data"] = jsonPayload;
				std::string response = json.toStyledString();
				MyWrite(response);
			}
			catch (std::exception& e)
			{
				_log.Log(LOG_ERROR, "WebsocketHandler::%s Exception: %s", __func__, e.what());
			}
		}
	} // namespace server
} // namespace http
