#include "stdafx.h"
#include <iostream>
#include <fstream>
#include <stdarg.h>
#include <json/json.h>
#include <algorithm>
#include "WebServer.h"
#include "WebAssets.h"
#include "WebAssetFetch.h"
#include "WebServerHelper.h"
#include "mainworker.h"
#include "Helper.h"
#include "EventSystem.h"
#include "HTMLSanitizer.h"
#include "dzVents.h"
#include "json_helper.h"
#include "LuaHandler.h"
#include "Logger.h"
#include "SQLHelper.h"
#include "../httpclient/HTTPClient.h"
#include "../hardware/hardwaretypes.h"
#include <libwebem/Base64.h>
#include "../smtpclient/SMTPClient.h"
#include "../push/BasePush.h"
#include "../push/McpPush.h"
#include "../notifications/NotificationHelper.h"

#include "WebServerLoggerAdapter.h"
#include "DomoticzWebsocketHandler.h"
#include "../mcpserver/McpSseSession.h"
#include "../mcpserver/McpSessionRegistry.h"

#ifdef ENABLE_PYTHON
#include "../hardware/plugins/Plugins.h"
#endif

#ifndef WIN32
#include <sys/utsname.h>
#include <dirent.h>
#else
#include "../msbuild/WindowsHelper.h"
#include "dirent_windows.h"
#endif

#define __STDC_FORMAT_MACROS
#include <inttypes.h>

// Some Hardware related includes
#include "../hardware/AccuWeather.h"
#include "../hardware/Buienradar.h"
#include "../hardware/DarkSky.h"
#include "../hardware/VisualCrossing.h"
#include "../hardware/Meteorologisk.h"
#include "../hardware/OpenWeatherMap.h"
#include "../hardware/Wunderground.h"
#ifdef WITH_OPENZWAVE
#include "../hardware/OpenZWave.h"
#endif

#include "../hardware/Limitless.h"

extern http::server::CWebServerHelper m_webservers;
extern std::string szStartupFolder;
extern std::string szUserDataFolder;
extern std::string szWWWFolder;

extern std::string szAppVersion;
extern int iAppRevision;
extern std::string szAppHash;
extern std::string szAppDate;
extern std::string szPyVersion;

extern bool bDoCachePages;

namespace http
{
	namespace server
	{
		struct _tHardwareListInt
		{
			std::string Name;
			int HardwareTypeVal;
			std::string HardwareType;
			bool Enabled;
			std::string Mode1; // Used to flag DimmerType as relative for some old LimitLessLight type bulbs
			std::string Mode2; // Used to flag DimmerType as relative for some old LimitLessLight type bulbs
		};

		CWebServer::CWebServer()
		{
			m_pWebEm = nullptr;
			m_bDoStop = false;
			m_failcount = 0;
#ifdef WITH_OPENZWAVE
			m_ZW_Hwidx = -1;
#endif
		}

		CWebServer::~CWebServer()
		{
			// RK, we call StopServer() instead of just deleting m_pWebEm. The Do_Work thread might still be accessing that object
			StopServer();
		}

		void CWebServer::Do_Work()
		{
			bool exception_thrown = false;
			while (!m_bDoStop)
			{
				exception_thrown = false;
				try
				{
					if (m_pWebEm)
					{
						m_pWebEm->Run();
					}
				}
				catch (std::exception& e)
				{
					_log.Log(LOG_ERROR, "WebServer(%s) exception occurred : '%s'", m_server_alias.c_str(), e.what());
					exception_thrown = true;
				}
				catch (...)
				{
					_log.Log(LOG_ERROR, "WebServer(%s) unknown exception occurred", m_server_alias.c_str());
					exception_thrown = true;
				}
				if (exception_thrown)
				{
					_log.Log(LOG_STATUS, "WebServer(%s) restart server in 5 seconds", m_server_alias.c_str());
					sleep_milliseconds(5000); // prevents from an exception flood
					continue;
				}
				break;
			}
			_log.Log(LOG_STATUS, "WebServer(%s) stopped", m_server_alias.c_str());
		}

		std::vector<std::string> CWebServer::ParseCorsOrigins(const std::string& sOrigins)
		{
			std::vector<std::string> result;
			std::vector<std::string> strarray;
			StringSplit(sOrigins, ";", strarray);
			for (auto& str : strarray)
			{
				stdstring_trim(str);
				while (!str.empty() && str.back() == '/')
					str.pop_back();
				if (!str.empty())
					result.push_back(str);
			}
			return result;
		}

		static std::string GetDatabaseFolder();

		bool CWebServer::StartServer(server_settings& settings, const std::string& serverpath, const bool bIgnoreUsernamePassword)
		{
			if (!settings.is_enabled())
				return true;

			// Which forwarded-client-address header (if any) we are allowed to trust.
			// Only the configured family is ever read, so naming the wrong one silently
			// loses the real client address; naming none means the peer address is used
			// as-is, which is what a deployment without a reverse proxy wants.
			// Defaults to X-Forwarded-For, the value this was hardcoded to before it
			// became configurable.
			int iProxyHeaderFamily = static_cast<int>(ProxyHeaderFamily::XForwardedFor);
			m_sql.GetPreferencesVar("WebProxyHeaderFamily", iProxyHeaderFamily);
			if ((iProxyHeaderFamily < static_cast<int>(ProxyHeaderFamily::None)) || (iProxyHeaderFamily > static_cast<int>(ProxyHeaderFamily::XRealIP)))
			{
				_log.Log(LOG_ERROR, "WebServer: Invalid proxy header family setting (%d), falling back to X-Forwarded-For", iProxyHeaderFamily);
				iProxyHeaderFamily = static_cast<int>(ProxyHeaderFamily::XForwardedFor);
			}
			settings.trusted_proxy_header_family = static_cast<ProxyHeaderFamily>(iProxyHeaderFamily);
			m_iProxyHeaderFamily = iProxyHeaderFamily;

			// Large uploads (database restore) go to disk, next to the database: /tmp
			// is held in memory on many systems
			settings.body_spill_directory = GetDatabaseFolder() + "uploads";

			m_server_alias = (settings.is_secure() == true) ? "SSL" : "HTTP";

			std::string sRealm = (settings.is_secure() == true) ? "https://" : "http://";

			if (!settings.vhostname.empty())
				sRealm += settings.vhostname;
			else if (settings.listening_address != "::")
				sRealm += settings.listening_address;
			else
			{
				std::string sValue;
				std::string szInstanceName = "domoticz.local";
				if (m_sql.GetPreferencesVar("Title", sValue))
				{
					if (!sValue.empty())
					{
						stdlower(sValue);
						szInstanceName = sValue + ".local";
					}
				}

				sRealm += szInstanceName;
			}
			if (settings.listening_port != "80" || settings.listening_port != "443")
				sRealm += ":" + settings.listening_port;
			sRealm += "/";

			ReloadCustomSwitchIcons();

			int tries = 0;
			bool exception = false;

			_log.Debug(DEBUG_WEBSERVER, "CWebServer::StartServer() : settings : %s", settings.to_string().c_str());
			_log.Debug(DEBUG_AUTH, "CWebServer::StartServer() : IAM settings : %s", m_iamsettings.to_string().c_str());
			do
			{
				try
				{
					exception = false;
					auto logger = std::make_shared<WebServerLoggerAdapter>();
				settings.on_heartbeat = [](const std::string& name) {
					m_mainworker.HeartbeatUpdate(name);
				};
				settings.on_heartbeat_remove = [](const std::string& name) {
					m_mainworker.HeartbeatRemove(name);
				};
				m_pWebEm = new http::server::cWebem(settings, serverpath, logger);
				}
				catch (std::exception& e)
				{
					exception = true;
					switch (tries)
					{
					case 0:
						_log.Log(LOG_STATUS, "WebServer(%s) startup failed on address %s with port: %s: %s, trying ::", m_server_alias.c_str(),
							settings.listening_address.c_str(), settings.listening_port.c_str(), e.what());
						settings.listening_address = "::";
						break;
					case 1:
						_log.Log(LOG_STATUS, "WebServer(%s) startup failed on address %s with port: %s: %s, trying 0.0.0.0", m_server_alias.c_str(),
							settings.listening_address.c_str(), settings.listening_port.c_str(), e.what());
						settings.listening_address = "0.0.0.0";
						break;
					case 2:
						_log.Log(LOG_ERROR, "WebServer(%s) startup failed on address %s with port: %s: %s", m_server_alias.c_str(), settings.listening_address.c_str(),
							settings.listening_port.c_str(), e.what());
						if (atoi(settings.listening_port.c_str()) < 1024)
							_log.Log(LOG_ERROR, "WebServer(%s) check privileges for opening ports below 1024", m_server_alias.c_str());
						else
							_log.Log(LOG_ERROR, "WebServer(%s) check if no other application is using port: %s", m_server_alias.c_str(),
								settings.listening_port.c_str());
						return false;
					}
					tries++;
				}
			} while (exception);

			_log.Log(LOG_STATUS, "WebServer(%s) started on address: %s with port %s", m_server_alias.c_str(), settings.listening_address.c_str(), settings.listening_port.c_str());

			m_pWebEm->RegisterWebsocketEndpoint(
				"/",
				[](http::server::cWebem* webem,
				   std::function<void(const std::string&)> writer,
				   std::function<void(const std::string&)> /*binary_writer*/,
				   const http::server::WebEmSession& session) {
					return std::make_shared<CDomoticzWebsocketHandler>(webem, std::move(writer), session);
				},
				"domoticz"
			);

			m_pWebEm->RegisterSseEndpoint(
				"/mcp",
				[](std::function<void(const std::string&)> writer,
				   const http::server::WebEmSession& session,
				   const std::string& context)
				   -> std::shared_ptr<http::server::ISseHandler>
				{
					return std::make_shared<CMcpSseHandler>(writer, session, context);
				});

			g_McpPush.Start();

			m_pWebEm->SetDigistRealm(sRealm);
			// Maintain backward compatibility: libwebem defaults to "SID" but Domoticz
			// uses "DMZSID" to preserve existing session cookies from before the libwebem extraction
			m_pWebEm->SetSessionCookieName("DMZSID");
			m_pWebEm->SetSessionStore(this);

			// What the user uploaded is in the user data folder, and what is not there is in the web root
			m_pWebEm->AddDocumentOverlay("/images/", CustomImageFolder());
			m_pWebEm->AddDocumentOverlay("/assets/", WebAssetFolder());
			m_pWebEm->AddDocumentOverlay("/templates/", CustomPageFolder());

			m_bIgnoreUsernamePassword = bIgnoreUsernamePassword;
			ReloadSecuritySettings();

			// register callbacks
			if (m_iamsettings.is_enabled())
			{
				m_pWebEm->RegisterPageCode(
					m_iamsettings.auth_url.c_str(), [this](auto&& session, auto&& req, auto&& rep) { GetOauth2AuthCode(session, req, rep); }, true);
				m_pWebEm->RegisterPageCode(
					m_iamsettings.token_url.c_str(), [this](auto&& session, auto&& req, auto&& rep) { PostOauth2AccessToken(session, req, rep); }, true);
				m_pWebEm->RegisterPageCode(
					m_iamsettings.discovery_url.c_str(), [this](auto&& session, auto&& req, auto&& rep) { GetOpenIDConfiguration(session, req, rep); }, true);
			}

			m_pWebEm->RegisterPageCode("/mcp", [this](auto&& session, auto&& req, auto&& rep) { PostMcp(session, req, rep); }, false);
			m_pWebEm->RegisterOptionsCode("/mcp", [this](auto&& session, auto&& req, auto&& rep) { OptionsMcp(session, req, rep); });

			m_pWebEm->RegisterPageCode("/json.htm", [this](auto&& session, auto&& req, auto&& rep) { GetJSonPage(session, req, rep); });
			m_pWebEm->RegisterPageCode("/alexa.htm", [this](auto&& session, auto&& req, auto&& rep) { GetAlexaPage(session, req, rep); });
			// These 'Pages' should probably be 'moved' to become Command codes handled by the 'json.htm API', so we get all API calls through one entry point
			// And why .php or .cgi while all these commands are NOT handled by a PHP or CGI processor but by Domoticz ?? Legacy? Rename these?
			m_pWebEm->RegisterPageCode("/backupdatabase.php", [this](auto&& session, auto&& req, auto&& rep) { GetDatabaseBackup(session, req, rep); });
			m_pWebEm->RegisterPageCode("/camsnapshot.jpg", [this](auto&& session, auto&& req, auto&& rep) { GetCameraSnapshot(session, req, rep); });
			m_pWebEm->RegisterPageCode("/raspberry.cgi", [this](auto&& session, auto&& req, auto&& rep) { GetInternalCameraSnapshot(session, req, rep); });
			m_pWebEm->RegisterPageCode("/uvccapture.cgi", [this](auto&& session, auto&& req, auto&& rep) { GetInternalCameraSnapshot(session, req, rep); });
			// Maybe handle these differently? (Or remove)
			m_pWebEm->RegisterPageCode("/images/floorplans/plan", [this](auto&& session, auto&& req, auto&& rep) { GetFloorplanImage(session, req, rep); });
			m_pWebEm->RegisterPageCode("/service-worker.js", [this](auto&& session, auto&& req, auto&& rep) { GetServiceWorker(session, req, rep); }, true);

			// End of 'Pages' to be moved...

			m_pWebEm->RegisterActionCode("setrfxcommode", [this](auto&& session, auto&& req, auto&& redirect_uri) { SetRFXCOMMode(session, req, redirect_uri); });
			m_pWebEm->RegisterActionCode("setrego6xxtype", [this](auto&& session, auto&& req, auto&& redirect_uri) { SetRego6XXType(session, req, redirect_uri); });
			m_pWebEm->RegisterActionCode("sets0metertype", [this](auto&& session, auto&& req, auto&& redirect_uri) { SetS0MeterType(session, req, redirect_uri); });
			m_pWebEm->RegisterActionCode("setlimitlesstype", [this](auto&& session, auto&& req, auto&& redirect_uri) { SetLimitlessType(session, req, redirect_uri); });

			m_pWebEm->RegisterActionCode("uploadfloorplanimage", [this](auto&& session, auto&& req, auto&& redirect_uri) { UploadFloorplanImage(session, req, redirect_uri); });

			m_pWebEm->RegisterActionCode("setopenthermsettings", [this](auto&& session, auto&& req, auto&& redirect_uri) { SetOpenThermSettings(session, req, redirect_uri); });

			m_pWebEm->RegisterActionCode("reloadpiface", [this](auto&& session, auto&& req, auto&& redirect_uri) { ReloadPiFace(session, req, redirect_uri); });
			m_pWebEm->RegisterActionCode("restoredatabase", [this](auto&& session, auto&& req, auto&& redirect_uri) { RestoreDatabase(session, req, redirect_uri); });
			m_pWebEm->AllowFileUpload("restoredatabase");
			m_pWebEm->RegisterActionCode("sbfspotimportolddata", [this](auto&& session, auto&& req, auto&& redirect_uri) { SBFSpotImportOldData(session, req, redirect_uri); });

			// Passkey/WebAuthn commands (bypass authentication - needed during login)
			RegisterCommandCode("passkeylogin-begin", [this](auto&& session, auto&& req, auto&& root) { Cmd_PasskeyLoginBegin(session, req, root); }, URIGHTS_VIEWER, true);
			RegisterCommandCode("passkeylogin-complete", [this](auto&& session, auto&& req, auto&& root) { Cmd_PasskeyLoginComplete(session, req, root); }, URIGHTS_VIEWER, true);
			RegisterCommandCode("haspasskeys", [this](auto&& session, auto&& req, auto&& root) { Cmd_HasPasskeys(session, req, root); }, URIGHTS_VIEWER, true);

			// Passkey/WebAuthn commands (require authentication)
			RegisterCommandCode("registerpasskey-begin", [this](auto&& session, auto&& req, auto&& root) { Cmd_RegisterPasskeyBegin(session, req, root); });
			RegisterCommandCode("registerpasskey-complete", [this](auto&& session, auto&& req, auto&& root) { Cmd_RegisterPasskeyComplete(session, req, root); });
			RegisterCommandCode("getmypasskeys", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetMyPasskeys(session, req, root); });
			RegisterCommandCode("deletepasskey", [this](auto&& session, auto&& req, auto&& root) { Cmd_DeletePasskey(session, req, root); });

			// Commands that do NOT require authentication
			RegisterCommandCode("gettimertypes", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetTimerTypes(session, req, root); }, URIGHTS_VIEWER, true);
			RegisterCommandCode("getlanguages", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetLanguages(session, req, root); }, URIGHTS_VIEWER, true);
			RegisterCommandCode("getswitchtypes", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetSwitchTypes(session, req, root); }, URIGHTS_VIEWER, true);
			RegisterCommandCode("getmetertypes", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetMeterTypes(session, req, root); }, URIGHTS_VIEWER, true);
			RegisterCommandCode("getthemes", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetThemes(session, req, root); }, URIGHTS_VIEWER, true);
			RegisterCommandCode("gettitle", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetTitle(session, req, root); }, URIGHTS_VIEWER, true);
			RegisterCommandCode("fetchurl", [this](auto&& session, auto&& req, auto&& root) { Cmd_FetchUrl(session, req, root); });
			RegisterCommandCode("logincheck", [this](auto&& session, auto&& req, auto&& root) { Cmd_LoginCheck(session, req, root); }, URIGHTS_VIEWER, true);

			RegisterCommandCode("getversion", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetVersion(session, req, root); }, URIGHTS_VIEWER, true);
			RegisterCommandCode("getauth", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetAuth(session, req, root); }, URIGHTS_VIEWER, true);
			RegisterCommandCode("getuptime", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetUptime(session, req, root); }, URIGHTS_VIEWER, true);
			RegisterCommandCode("getconfig", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetConfig(session, req, root); }, URIGHTS_VIEWER, true);
			RegisterCommandCode("getsetuprequired", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetSetupRequired(session, req, root); }, URIGHTS_VIEWER, true);
			RegisterCommandCode("setupwizardcreateadmin", [this](auto&& session, auto&& req, auto&& root) { Cmd_SetupWizardCreateAdmin(session, req, root); }, URIGHTS_VIEWER, true);

			// Commands that require authentication
			RegisterCommandCode("sendopenthermcommand", [this](auto&& session, auto&& req, auto&& root) { Cmd_SendOpenThermCommand(session, req, root); }, URIGHTS_ADMIN);

			RegisterCommandCode("storesettings", [this](auto&& session, auto&& req, auto&& root) { Cmd_PostSettings(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("getlog", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetLog(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("clearlog", [this](auto&& session, auto&& req, auto&& root) { Cmd_ClearLog(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("gethardwaretypes", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetHardwareTypes(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("addhardware", [this](auto&& session, auto&& req, auto&& root) { Cmd_AddHardware(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("updatehardware", [this](auto&& session, auto&& req, auto&& root) { Cmd_UpdateHardware(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("deletehardware", [this](auto&& session, auto&& req, auto&& root) { Cmd_DeleteHardware(session, req, root); }, URIGHTS_ADMIN);

			RegisterCommandCode("addcamera", [this](auto&& session, auto&& req, auto&& root) { Cmd_AddCamera(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("updatecamera", [this](auto&& session, auto&& req, auto&& root) { Cmd_UpdateCamera(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("deletecamera", [this](auto&& session, auto&& req, auto&& root) { Cmd_DeleteCamera(session, req, root); }, URIGHTS_ADMIN);

			RegisterCommandCode("getapplications", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetApplications(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("addapplication", [this](auto&& session, auto&& req, auto&& root) { Cmd_AddApplication(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("updateapplication", [this](auto&& session, auto&& req, auto&& root) { Cmd_UpdateApplication(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("deleteapplication", [this](auto&& session, auto&& req, auto&& root) { Cmd_DeleteApplication(session, req, root); }, URIGHTS_ADMIN);

			RegisterCommandCode("getaccesstokens", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetAccessTokens(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("createaccesstoken", [this](auto&& session, auto&& req, auto&& root) { Cmd_CreateAccessToken(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("deleteaccesstoken", [this](auto&& session, auto&& req, auto&& root) { Cmd_DeleteAccessToken(session, req, root); }, URIGHTS_ADMIN);

			RegisterCommandCode("wolgetnodes", [this](auto&& session, auto&& req, auto&& root) { Cmd_WOLGetNodes(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("woladdnode", [this](auto&& session, auto&& req, auto&& root) { Cmd_WOLAddNode(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("wolupdatenode", [this](auto&& session, auto&& req, auto&& root) { Cmd_WOLUpdateNode(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("wolremovenode", [this](auto&& session, auto&& req, auto&& root) { Cmd_WOLRemoveNode(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("wolclearnodes", [this](auto&& session, auto&& req, auto&& root) { Cmd_WOLClearNodes(session, req, root); }, URIGHTS_ADMIN);

			RegisterCommandCode("mysensorsgetnodes", [this](auto&& session, auto&& req, auto&& root) { Cmd_MySensorsGetNodes(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("mysensorsgetchilds", [this](auto&& session, auto&& req, auto&& root) { Cmd_MySensorsGetChilds(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("mysensorsupdatenode", [this](auto&& session, auto&& req, auto&& root) { Cmd_MySensorsUpdateNode(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("mysensorsremovenode", [this](auto&& session, auto&& req, auto&& root) { Cmd_MySensorsRemoveNode(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("mysensorsremovechild", [this](auto&& session, auto&& req, auto&& root) { Cmd_MySensorsRemoveChild(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("mysensorsupdatechild", [this](auto&& session, auto&& req, auto&& root) { Cmd_MySensorsUpdateChild(session, req, root); }, URIGHTS_ADMIN);

			RegisterCommandCode("pingersetmode", [this](auto&& session, auto&& req, auto&& root) { Cmd_PingerSetMode(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("pingergetnodes", [this](auto&& session, auto&& req, auto&& root) { Cmd_PingerGetNodes(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("pingeraddnode", [this](auto&& session, auto&& req, auto&& root) { Cmd_PingerAddNode(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("pingerupdatenode", [this](auto&& session, auto&& req, auto&& root) { Cmd_PingerUpdateNode(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("pingerremovenode", [this](auto&& session, auto&& req, auto&& root) { Cmd_PingerRemoveNode(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("pingerclearnodes", [this](auto&& session, auto&& req, auto&& root) { Cmd_PingerClearNodes(session, req, root); }, URIGHTS_ADMIN);

			RegisterCommandCode("kodisetmode", [this](auto&& session, auto&& req, auto&& root) { Cmd_KodiSetMode(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("kodigetnodes", [this](auto&& session, auto&& req, auto&& root) { Cmd_KodiGetNodes(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("kodiaddnode", [this](auto&& session, auto&& req, auto&& root) { Cmd_KodiAddNode(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("kodiupdatenode", [this](auto&& session, auto&& req, auto&& root) { Cmd_KodiUpdateNode(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("kodiremovenode", [this](auto&& session, auto&& req, auto&& root) { Cmd_KodiRemoveNode(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("kodiclearnodes", [this](auto&& session, auto&& req, auto&& root) { Cmd_KodiClearNodes(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("kodimediacommand", [this](auto&& session, auto&& req, auto&& root) { Cmd_KodiMediaCommand(session, req, root); }, URIGHTS_SWITCHER);

			RegisterCommandCode("panasonicsetmode", [this](auto&& session, auto&& req, auto&& root) { Cmd_PanasonicSetMode(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("panasonicgetnodes", [this](auto&& session, auto&& req, auto&& root) { Cmd_PanasonicGetNodes(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("panasonicaddnode", [this](auto&& session, auto&& req, auto&& root) { Cmd_PanasonicAddNode(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("panasonicupdatenode", [this](auto&& session, auto&& req, auto&& root) { Cmd_PanasonicUpdateNode(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("panasonicremovenode", [this](auto&& session, auto&& req, auto&& root) { Cmd_PanasonicRemoveNode(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("panasonicclearnodes", [this](auto&& session, auto&& req, auto&& root) { Cmd_PanasonicClearNodes(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("panasonicmediacommand", [this](auto&& session, auto&& req, auto&& root) { Cmd_PanasonicMediaCommand(session, req, root); }, URIGHTS_SWITCHER);

			RegisterCommandCode("getmatternodes", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetMatterNodes(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("getmatternetworkgraph", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetMatterNetworkGraph(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("mattercommissionnode", [this](auto&& session, auto&& req, auto&& root) { Cmd_MatterCommissionNode(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("getmattercommissionstatus", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetMatterCommissionStatus(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("matterexcludenode", [this](auto&& session, auto&& req, auto&& root) { Cmd_MatterExcludeNode(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("deletematternode", [this](auto&& session, auto&& req, auto&& root) { Cmd_DeleteMatterNode(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("requestmatternodeinfo", [this](auto&& session, auto&& req, auto&& root) { Cmd_RequestMatterNodeInfo(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("mattergetserverinfo",      [this](auto&& session, auto&& req, auto&& root) { Cmd_MatterGetServerInfo(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("mattersetwificredentials", [this](auto&& session, auto&& req, auto&& root) { Cmd_MatterSetWifiCredentials(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("mattersetthreaddataset",   [this](auto&& session, auto&& req, auto&& root) { Cmd_MatterSetThreadDataset(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("mattersetfabriclabel",     [this](auto&& session, auto&& req, auto&& root) { Cmd_MatterSetFabricLabel(session, req, root); }, URIGHTS_ADMIN);

			RegisterCommandCode("heossetmode", [this](auto&& session, auto&& req, auto&& root) { Cmd_HEOSSetMode(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("heosmediacommand", [this](auto&& session, auto&& req, auto&& root) { Cmd_HEOSMediaCommand(session, req, root); }, URIGHTS_SWITCHER);

			RegisterCommandCode("onkyoeiscpcommand", [this](auto&& session, auto&& req, auto&& root) { Cmd_OnkyoEiscpCommand(session, req, root); }, URIGHTS_ADMIN);

			RegisterCommandCode("bleboxsetmode", [this](auto&& session, auto&& req, auto&& root) { Cmd_BleBoxSetMode(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("bleboxgetnodes", [this](auto&& session, auto&& req, auto&& root) { Cmd_BleBoxGetNodes(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("bleboxaddnode", [this](auto&& session, auto&& req, auto&& root) { Cmd_BleBoxAddNode(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("bleboxremovenode", [this](auto&& session, auto&& req, auto&& root) { Cmd_BleBoxRemoveNode(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("bleboxclearnodes", [this](auto&& session, auto&& req, auto&& root) { Cmd_BleBoxClearNodes(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("bleboxautosearchingnodes", [this](auto&& session, auto&& req, auto&& root) { Cmd_BleBoxAutoSearchingNodes(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("bleboxupdatefirmware", [this](auto&& session, auto&& req, auto&& root) { Cmd_BleBoxUpdateFirmware(session, req, root); }, URIGHTS_ADMIN);

			RegisterCommandCode("shellygetnodes", [this](auto&& session, auto&& req, auto&& root) { Cmd_ShellyGetNodes(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("shellyaddnode", [this](auto&& session, auto&& req, auto&& root) { Cmd_ShellyAddNode(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("shellyremovenode", [this](auto&& session, auto&& req, auto&& root) { Cmd_ShellyRemoveNode(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("shellyrenamenode", [this](auto&& session, auto&& req, auto&& root) { Cmd_ShellyRenameNode(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("shellyclearnodes", [this](auto&& session, auto&& req, auto&& root) { Cmd_ShellyClearNodes(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("shellyscan", [this](auto&& session, auto&& req, auto&& root) { Cmd_ShellyScan(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("shellyscanstatus", [this](auto&& session, auto&& req, auto&& root) { Cmd_ShellyScanStatus(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("shellyscancancel", [this](auto&& session, auto&& req, auto&& root) { Cmd_ShellyScanCancel(session, req, root); }, URIGHTS_ADMIN);

			RegisterCommandCode("lmssetmode", [this](auto&& session, auto&& req, auto&& root) { Cmd_LMSSetMode(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("lmsgetnodes", [this](auto&& session, auto&& req, auto&& root) { Cmd_LMSGetNodes(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("lmsgetplaylists", [this](auto&& session, auto&& req, auto&& root) { Cmd_LMSGetPlaylists(session, req, root); }, URIGHTS_SWITCHER);
			RegisterCommandCode("lmsmediacommand", [this](auto&& session, auto&& req, auto&& root) { Cmd_LMSMediaCommand(session, req, root); }, URIGHTS_SWITCHER);
			RegisterCommandCode("lmsdeleteunuseddevices", [this](auto&& session, auto&& req, auto&& root) { Cmd_LMSDeleteUnusedDevices(session, req, root); }, URIGHTS_ADMIN);

			RegisterCommandCode("savefibarolinkconfig", [this](auto&& session, auto&& req, auto&& root) { Cmd_SaveFibaroLinkConfig(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("getfibarolinkconfig", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetFibaroLinkConfig(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("getfibarolinks", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetFibaroLinks(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("savefibarolink", [this](auto&& session, auto&& req, auto&& root) { Cmd_SaveFibaroLink(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("deletefibarolink", [this](auto&& session, auto&& req, auto&& root) { Cmd_DeleteFibaroLink(session, req, root); }, URIGHTS_ADMIN);

			RegisterCommandCode("saveinfluxlinkconfig", [this](auto&& session, auto&& req, auto&& root) { Cmd_SaveInfluxLinkConfig(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("getinfluxlinkconfig", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetInfluxLinkConfig(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("getinfluxlinks", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetInfluxLinks(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("saveinfluxlink", [this](auto&& session, auto&& req, auto&& root) { Cmd_SaveInfluxLink(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("deleteinfluxlink", [this](auto&& session, auto&& req, auto&& root) { Cmd_DeleteInfluxLink(session, req, root); }, URIGHTS_ADMIN);

			RegisterCommandCode("savehttplinkconfig", [this](auto&& session, auto&& req, auto&& root) { Cmd_SaveHttpLinkConfig(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("gethttplinkconfig", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetHttpLinkConfig(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("gethttplinks", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetHttpLinks(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("savehttplink", [this](auto&& session, auto&& req, auto&& root) { Cmd_SaveHttpLink(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("deletehttplink", [this](auto&& session, auto&& req, auto&& root) { Cmd_DeleteHttpLink(session, req, root); }, URIGHTS_ADMIN);

			RegisterCommandCode("savegooglepubsublinkconfig", [this](auto&& session, auto&& req, auto&& root) { Cmd_SaveGooglePubSubLinkConfig(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("getgooglepubsublinkconfig", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetGooglePubSubLinkConfig(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("getgooglepubsublinks", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetGooglePubSubLinks(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("savegooglepubsublink", [this](auto&& session, auto&& req, auto&& root) { Cmd_SaveGooglePubSubLink(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("deletegooglepubsublink", [this](auto&& session, auto&& req, auto&& root) { Cmd_DeleteGooglePubSubLink(session, req, root); }, URIGHTS_ADMIN);

			RegisterCommandCode("savemqttlinkconfig", [this](auto&& session, auto&& req, auto&& root) { Cmd_SaveMQTTLinkConfig(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("getmqttlinkconfig", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetMQTTLinkConfig(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("getmqttlinks", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetMQTTLinks(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("savemqttlink", [this](auto&& session, auto&& req, auto&& root) { Cmd_SaveMQTTLink(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("deletemqttlink", [this](auto&& session, auto&& req, auto&& root) { Cmd_DeleteMQTTLink(session, req, root); }, URIGHTS_ADMIN);

			RegisterCommandCode("getdevicevalueoptions", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetDeviceValueOptions(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("getdevicevalueoptionwording", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetDeviceValueOptionWording(session, req, root); }, URIGHTS_ADMIN);

			RegisterCommandCode("adduservariable", [this](auto&& session, auto&& req, auto&& root) { Cmd_AddUserVariable(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("updateuservariable", [this](auto&& session, auto&& req, auto&& root) { Cmd_UpdateUserVariable(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("deleteuservariable", [this](auto&& session, auto&& req, auto&& root) { Cmd_DeleteUserVariable(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("getuservariables", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetUserVariables(session, req, root); });
			RegisterCommandCode("getuservariable", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetUserVariable(session, req, root); });

			RegisterCommandCode("allownewhardware", [this](auto&& session, auto&& req, auto&& root) { Cmd_AllowNewHardware(session, req, root); }, URIGHTS_ADMIN);

			RegisterCommandCode("addplan", [this](auto&& session, auto&& req, auto&& root) { Cmd_AddPlan(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("updateplan", [this](auto&& session, auto&& req, auto&& root) { Cmd_UpdatePlan(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("deleteplan", [this](auto&& session, auto&& req, auto&& root) { Cmd_DeletePlan(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("getunusedplandevices", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetUnusedPlanDevices(session, req, root); });
			RegisterCommandCode("addplanactivedevice", [this](auto&& session, auto&& req, auto&& root) { Cmd_AddPlanActiveDevice(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("getplandevices", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetPlanDevices(session, req, root); });
			RegisterCommandCode("deleteplandevice", [this](auto&& session, auto&& req, auto&& root) { Cmd_DeletePlanDevice(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("setplandevicecoords", [this](auto&& session, auto&& req, auto&& root) { Cmd_SetPlanDeviceCoords(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("deleteallplandevices", [this](auto&& session, auto&& req, auto&& root) { Cmd_DeleteAllPlanDevices(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("changeplanorder", [this](auto&& session, auto&& req, auto&& root) { Cmd_ChangePlanOrder(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("changeplanfullorder", [this](auto&& session, auto&& req, auto&& root) { Cmd_ChangePlanFullOrder(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("changeplandeviceorder", [this](auto&& session, auto&& req, auto&& root) { Cmd_ChangePlanDeviceOrder(session, req, root); }, URIGHTS_ADMIN);

			RegisterCommandCode("gettimerplans", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetTimerPlans(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("addtimerplan", [this](auto&& session, auto&& req, auto&& root) { Cmd_AddTimerPlan(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("updatetimerplan", [this](auto&& session, auto&& req, auto&& root) { Cmd_UpdateTimerPlan(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("deletetimerplan", [this](auto&& session, auto&& req, auto&& root) { Cmd_DeleteTimerPlan(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("duplicatetimerplan", [this](auto&& session, auto&& req, auto&& root) { Cmd_DuplicateTimerPlan(session, req, root); }, URIGHTS_ADMIN);

			RegisterCommandCode("getactualhistory", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetActualHistory(session, req, root); });
			RegisterCommandCode("getnewhistory", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetNewHistory(session, req, root); });

			RegisterCommandCode("getmyprofile", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetMyProfile(session, req, root); });
			RegisterCommandCode("updatemyprofile", [this](auto&& session, auto&& req, auto&& root) { Cmd_UpdateMyProfile(session, req, root); });

			RegisterCommandCode("getforecastconfig", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetForecastConfig(session, req, root); });
			RegisterCommandCode("sendnotification", [this](auto&& session, auto&& req, auto&& root) { Cmd_SendNotification(session, req, root); }, URIGHTS_SWITCHER);
			RegisterCommandCode("emailcamerasnapshot", [this](auto&& session, auto&& req, auto&& root) { Cmd_EmailCameraSnapshot(session, req, root); }, URIGHTS_SWITCHER);
			RegisterCommandCode("udevice", [this](auto&& session, auto&& req, auto&& root) { Cmd_UpdateDevice(session, req, root); }, URIGHTS_SWITCHER);
			RegisterCommandCode("udevices", [this](auto&& session, auto&& req, auto&& root) { Cmd_UpdateDevices(session, req, root); }, URIGHTS_SWITCHER);
			RegisterCommandCode("thermostatstate", [this](auto&& session, auto&& req, auto&& root) { Cmd_SetThermostatState(session, req, root); });
			RegisterCommandCode("system_shutdown", [this](auto&& session, auto&& req, auto&& root) { Cmd_SystemShutdown(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("system_reboot", [this](auto&& session, auto&& req, auto&& root) { Cmd_SystemReboot(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("execute_script", [this](auto&& session, auto&& req, auto&& root) { Cmd_ExcecuteScript(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("getcosts", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetCosts(session, req, root); });
			RegisterCommandCode("checkforupdate", [this](auto&& session, auto&& req, auto&& root) { Cmd_CheckForUpdate(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("update_application", [this](auto&& session, auto&& req, auto&& root) { Cmd_ApplicationUpdate(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("getupdatelog", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetUpdateLog(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("deletedatapoint", [this](auto&& session, auto&& req, auto&& root) { Cmd_DeleteDataPoint(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("deletedaterange", [this](auto&& session, auto&& req, auto&& root) { Cmd_DeleteDateRange(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("customevent", [this](auto&& session, auto&& req, auto&& root) { Cmd_CustomEvent(session, req, root); }, URIGHTS_SWITCHER);

			RegisterCommandCode("setactivetimerplan", [this](auto&& session, auto&& req, auto&& root) { Cmd_SetActiveTimerPlan(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("addtimer", [this](auto&& session, auto&& req, auto&& root) { Cmd_AddTimer(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("updatetimer", [this](auto&& session, auto&& req, auto&& root) { Cmd_UpdateTimer(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("deletetimer", [this](auto&& session, auto&& req, auto&& root) { Cmd_DeleteTimer(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("enabletimer", [this](auto&& session, auto&& req, auto&& root) { Cmd_EnableTimer(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("disabletimer", [this](auto&& session, auto&& req, auto&& root) { Cmd_DisableTimer(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("cleartimers", [this](auto&& session, auto&& req, auto&& root) { Cmd_ClearTimers(session, req, root); }, URIGHTS_ADMIN);

			RegisterCommandCode("addscenetimer", [this](auto&& session, auto&& req, auto&& root) { Cmd_AddSceneTimer(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("updatescenetimer", [this](auto&& session, auto&& req, auto&& root) { Cmd_UpdateSceneTimer(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("deletescenetimer", [this](auto&& session, auto&& req, auto&& root) { Cmd_DeleteSceneTimer(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("enablescenetimer", [this](auto&& session, auto&& req, auto&& root) { Cmd_EnableSceneTimer(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("disablescenetimer", [this](auto&& session, auto&& req, auto&& root) { Cmd_DisableSceneTimer(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("clearscenetimers", [this](auto&& session, auto&& req, auto&& root) { Cmd_ClearSceneTimers(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("getsceneactivations", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetSceneActivations(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("addscenecode", [this](auto&& session, auto&& req, auto&& root) { Cmd_AddSceneCode(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("removescenecode", [this](auto&& session, auto&& req, auto&& root) { Cmd_RemoveSceneCode(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("clearscenecodes", [this](auto&& session, auto&& req, auto&& root) { Cmd_ClearSceneCodes(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("renamescene", [this](auto&& session, auto&& req, auto&& root) { Cmd_RenameScene(session, req, root); }, URIGHTS_ADMIN);

			RegisterCommandCode("setsetpoint", [this](auto&& session, auto&& req, auto&& root) { Cmd_SetSetpoint(session, req, root); });
			RegisterCommandCode("addsetpointtimer", [this](auto&& session, auto&& req, auto&& root) { Cmd_AddSetpointTimer(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("updatesetpointtimer", [this](auto&& session, auto&& req, auto&& root) { Cmd_UpdateSetpointTimer(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("deletesetpointtimer", [this](auto&& session, auto&& req, auto&& root) { Cmd_DeleteSetpointTimer(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("enablesetpointtimer", [this](auto&& session, auto&& req, auto&& root) { Cmd_EnableSetpointTimer(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("disablesetpointtimer", [this](auto&& session, auto&& req, auto&& root) { Cmd_DisableSetpointTimer(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("clearsetpointtimers", [this](auto&& session, auto&& req, auto&& root) { Cmd_ClearSetpointTimers(session, req, root); }, URIGHTS_ADMIN);

			RegisterCommandCode("serial_devices", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetSerialDevices(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("devices_list", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetDevicesList(session, req, root); });
			RegisterCommandCode("devices_list_onoff", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetDevicesListOnOff(session, req, root); });

			RegisterCommandCode("registerhue", [this](auto&& session, auto&& req, auto&& root) { Cmd_PhilipsHueRegister(session, req, root); }, URIGHTS_ADMIN);

			RegisterCommandCode("getcustomiconset", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetCustomIconSet(session, req, root); });
			RegisterCommandCode("uploadcustomicon", [this](auto&& session, auto&& req, auto&& root) { Cmd_UploadCustomIcon(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("deletecustomicon", [this](auto&& session, auto&& req, auto&& root) { Cmd_DeleteCustomIcon(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("updatecustomicon", [this](auto&& session, auto&& req, auto&& root) { Cmd_UpdateCustomIcon(session, req, root); }, URIGHTS_ADMIN);

			RegisterCommandCode("uploadwebasset", [this](auto&& session, auto&& req, auto&& root) { Cmd_UploadWebAsset(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("getwebassets", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetWebAssets(session, req, root); });
			RegisterCommandCode("getwebassetjob", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetWebAssetJob(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("deletewebasset", [this](auto&& session, auto&& req, auto&& root) { Cmd_DeleteWebAsset(session, req, root); }, URIGHTS_ADMIN);

			RegisterCommandCode("renamedevice", [this](auto&& session, auto&& req, auto&& root) { Cmd_RenameDevice(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("setdevused", [this](auto&& session, auto&& req, auto&& root) { Cmd_SetDeviceUsed(session, req, root); }, URIGHTS_ADMIN);

			RegisterCommandCode("addlogmessage", [this](auto&& session, auto&& req, auto&& root) { Cmd_AddLogMessage(session, req, root); }, URIGHTS_SWITCHER);
			RegisterCommandCode("clearshortlog", [this](auto&& session, auto&& req, auto&& root) { Cmd_ClearShortLog(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("pruneunusedsensorlogs", [this](auto&& session, auto&& req, auto&& root) { Cmd_PruneUnusedSensorLogs(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("vacuumdatabase", [this](auto&& session, auto&& req, auto&& root) { Cmd_VacuumDatabase(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("getdbstats", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetDbStats(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("fixkwhcounterspikes", [this](auto&& session, auto&& req, auto&& root) { Cmd_FixKwhCounterSpikes(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("spreadcounterspike", [this](auto&& session, auto&& req, auto&& root) { Cmd_SpreadCounterSpike(session, req, root); }, URIGHTS_ADMIN);

			RegisterCommandCode("addmobiledevice", [this](auto&& session, auto&& req, auto&& root) { Cmd_AddMobileDevice(session, req, root); });
			RegisterCommandCode("updatemobiledevice", [this](auto&& session, auto&& req, auto&& root) { Cmd_UpdateMobileDevice(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("deletemobiledevice", [this](auto&& session, auto&& req, auto&& root) { Cmd_DeleteMobileDevice(session, req, root); }, URIGHTS_ADMIN);

			RegisterCommandCode("addyeelight", [this](auto&& session, auto&& req, auto&& root) { Cmd_AddYeeLight(session, req, root); }, URIGHTS_ADMIN);

			RegisterCommandCode("addArilux", [this](auto&& session, auto&& req, auto&& root) { Cmd_AddArilux(session, req, root); }, URIGHTS_ADMIN);

			RegisterCommandCode("tellstickApplySettings", [this](auto&& session, auto&& req, auto&& root) { Cmd_TellstickApplySettings(session, req, root); }, URIGHTS_ADMIN);

			// Migrated RTypes to regular commands
			RegisterCommandCode("getusers", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetUsers(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("getsettings", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetSettings(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("themesettings_get", [this](auto&& session, auto&& req, auto&& root) { Cmd_ThemeSettingsGet(session, req, root); });
			RegisterCommandCode("themesettings_set", [this](auto&& session, auto&& req, auto&& root) { Cmd_ThemeSettingsSet(session, req, root); });
			RegisterCommandCode("themesettings_setdefault", [this](auto&& session, auto&& req, auto&& root) { Cmd_ThemeSettingsSetDefault(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("getdevices", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetDevices(session, req, root); });
			RegisterCommandCode("gethardware", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetHardware(session, req, root); });
			RegisterCommandCode("events", [this](auto&& session, auto&& req, auto&& root) { Cmd_Events(session, req, root); }, URIGHTS_ADMIN);

			RegisterCommandCode("getnotifications", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetNotifications(session, req, root); });
			RegisterCommandCode("addnotification", [this](auto&& session, auto&& req, auto&& root) { Cmd_AddNotification(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("updatenotification", [this](auto&& session, auto&& req, auto&& root) { Cmd_UpdateNotification(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("deletenotification", [this](auto&& session, auto&& req, auto&& root) { Cmd_DeleteNotification(session, req, root); }, URIGHTS_ADMIN);

			RegisterCommandCode("createvirtualsensor", [this](auto&& session, auto&& req, auto&& root) { Cmd_CreateMappedSensor(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("createdevice", [this](auto&& session, auto&& req, auto&& root) { Cmd_CreateDevice(session, req, root); }, URIGHTS_ADMIN);

			RegisterCommandCode("getscenelog", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetSceneLog(session, req, root); });
			RegisterCommandCode("getscenes", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetScenes(session, req, root); });
			RegisterCommandCode("addscene", [this](auto&& session, auto&& req, auto&& root) { Cmd_AddScene(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("deletescene", [this](auto&& session, auto&& req, auto&& root) { Cmd_DeleteScene(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("updatescene", [this](auto&& session, auto&& req, auto&& root) { Cmd_UpdateScene(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("getmobiles", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetMobiles(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("getcameras", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetCameras(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("getcameras_user", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetCamerasUser(session, req, root); });
			RegisterCommandCode("getschedules", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetSchedules(session, req, root); });
			RegisterCommandCode("gettimers", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetTimers(session, req, root); });
			RegisterCommandCode("getscenetimers", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetSceneTimers(session, req, root); });
			RegisterCommandCode("getsetpointtimers", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetSetpointTimers(session, req, root); });
			RegisterCommandCode("getplans", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetPlans(session, req, root); });
			RegisterCommandCode("getfloorplans", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetFloorPlans(session, req, root); });
			RegisterCommandCode("getlightlog", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetLightLog(session, req, root); });
			RegisterCommandCode("gettextlog", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetTextLog(session, req, root); });
			RegisterCommandCode("gettransfers", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetTransfers(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("dotransferdevice", [this](auto&& session, auto&& req, auto&& root) { Cmd_DoTransferDevice(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("createrflinkdevice", [this](auto&& session, auto&& req, auto&& root) { Cmd_CreateRFLinkDevice(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("createevohomesensor", [this](auto&& session, auto&& req, auto&& root) { Cmd_CreateEvohomeSensor(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("bindevohome", [this](auto&& session, auto&& req, auto&& root) { Cmd_BindEvohome(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("custom_light_icons", [this](auto&& session, auto&& req, auto&& root) { Cmd_CustomLightIcons(session, req, root); });
			RegisterCommandCode("deletedevice", [this](auto&& session, auto&& req, auto&& root) { Cmd_DeleteDevice(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("graph", [this](auto&& session, auto&& req, auto&& root) { Cmd_HandleGraph(session, req, root); });
			RegisterCommandCode("rclientslog", [this](auto&& session, auto&& req, auto&& root) { Cmd_RemoteWebClientsLog(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("setused", [this](auto&& session, auto&& req, auto&& root) { Cmd_SetUsed(session, req, root); }, URIGHTS_ADMIN);

			// Migrated ActionCodes to regular commands
			RegisterCommandCode("setccmetertype", [this](auto&& session, auto&& req, auto&& root) { Cmd_SetCurrentCostUSBType(session, req, root); }, URIGHTS_ADMIN);

			//Shared User Devices
			RegisterCommandCode("getshareduserdevices", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetSharedUserDevices(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("setshareduserdevices", [this](auto&& session, auto&& req, auto&& root) { Cmd_SetSharedUserDevices(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("clearshareduserdevices", [this](auto&& session, auto&& req, auto&& root) { Cmd_ClearSharedUserDevices(session, req, root); }, URIGHTS_ADMIN);

			//Shared MQTT Devices
			RegisterCommandCode("getsharedmqttdevices", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetSharedMQTTDevices(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("setsharedmqttdevices", [this](auto&& session, auto&& req, auto&& root) { Cmd_SetSharedMQTTDevices(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("clearsharedmqttdevices", [this](auto&& session, auto&& req, auto&& root) { Cmd_ClearSharedMQTTDevices(session, req, root); }, URIGHTS_ADMIN);

			//MQTT-AD
			RegisterCommandCode("mqttadgetconfig", [this](auto&& session, auto&& req, auto&& root) { Cmd_MQTTAD_GetConfig(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("mqttupdatenumber", [this](auto&& session, auto&& req, auto&& root) { Cmd_MQTTAD_UpdateNumber(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("mqttpublishpayload", [this](auto&& session, auto&& req, auto&& root) { Cmd_MQTTAD_PublishPayload(session, req, root); }, URIGHTS_ADMIN);

#ifdef WITH_OPENZWAVE
			// ZWave
			RegisterCommandCode("updatezwavenode", [this](auto&& session, auto&& req, auto&& root) { Cmd_ZWaveUpdateNode(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("deletezwavenode", [this](auto&& session, auto&& req, auto&& root) { Cmd_ZWaveDeleteNode(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("zwaveinclude", [this](auto&& session, auto&& req, auto&& root) { Cmd_ZWaveInclude(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("zwaveexclude", [this](auto&& session, auto&& req, auto&& root) { Cmd_ZWaveExclude(session, req, root); }, URIGHTS_ADMIN);

			RegisterCommandCode("zwaveisnodeincluded", [this](auto&& session, auto&& req, auto&& root) { Cmd_ZWaveIsNodeIncluded(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("zwaveisnodeexcluded", [this](auto&& session, auto&& req, auto&& root) { Cmd_ZWaveIsNodeExcluded(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("zwaveisnodereplaced", [this](auto&& session, auto&& req, auto&& root) { Cmd_ZWaveIsNodeReplaced(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("zwaveishasnodefaileddone", [this](auto&& session, auto&& req, auto&& root) { Cmd_ZWaveIsHasNodeFailedDone(session, req, root); }, URIGHTS_ADMIN);

			RegisterCommandCode("zwavesoftreset", [this](auto&& session, auto&& req, auto&& root) { Cmd_ZWaveSoftReset(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("zwavehardreset", [this](auto&& session, auto&& req, auto&& root) { Cmd_ZWaveHardReset(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("zwavenetworkheal", [this](auto&& session, auto&& req, auto&& root) { Cmd_ZWaveNetworkHeal(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("zwavenodeheal", [this](auto&& session, auto&& req, auto&& root) { Cmd_ZWaveNodeHeal(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("zwavenetworkinfo", [this](auto&& session, auto&& req, auto&& root) { Cmd_ZWaveNetworkInfo(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("zwaveremovegroupnode", [this](auto&& session, auto&& req, auto&& root) { Cmd_ZWaveRemoveGroupNode(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("zwaveaddgroupnode", [this](auto&& session, auto&& req, auto&& root) { Cmd_ZWaveAddGroupNode(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("zwavegroupinfo", [this](auto&& session, auto&& req, auto&& root) { Cmd_ZWaveGroupInfo(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("zwavecancel", [this](auto&& session, auto&& req, auto&& root) { Cmd_ZWaveCancel(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("applyzwavenodeconfig", [this](auto&& session, auto&& req, auto&& root) { Cmd_ApplyZWaveNodeConfig(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("zwavehasnodefailed", [this](auto&& session, auto&& req, auto&& root) { Cmd_ZWaveHasNodeFailed(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("zwavereplacefailednode", [this](auto&& session, auto&& req, auto&& root) { Cmd_ZWaveReplaceFailedNode(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("requestzwavenodeconfig", [this](auto&& session, auto&& req, auto&& root) { Cmd_ZWaveRequestNodeConfig(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("requestzwavenodeinfo", [this](auto&& session, auto&& req, auto&& root) { Cmd_ZWaveRequestNodeInfo(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("zwavestatecheck", [this](auto&& session, auto&& req, auto&& root) { Cmd_ZWaveStateCheck(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("zwavereceiveconfigurationfromothercontroller",
				[this](auto&& session, auto&& req, auto&& root) { Cmd_ZWaveReceiveConfigurationFromOtherController(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("zwavesendconfigurationtosecondcontroller",
				[this](auto&& session, auto&& req, auto&& root) { Cmd_ZWaveSendConfigurationToSecondaryController(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("zwavetransferprimaryrole", [this](auto&& session, auto&& req, auto&& root) { Cmd_ZWaveTransferPrimaryRole(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("zwavestartusercodeenrollmentmode", [this](auto&& session, auto&& req, auto&& root) { Cmd_ZWaveSetUserCodeEnrollmentMode(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("zwavegetusercodes", [this](auto&& session, auto&& req, auto&& root) { Cmd_ZWaveGetNodeUserCodes(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("zwaveremoveusercode", [this](auto&& session, auto&& req, auto&& root) { Cmd_ZWaveRemoveUserCode(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("zwavegetbatterylevels", [this](auto&& session, auto&& req, auto&& root) { Cmd_ZWaveGetBatteryLevels(session, req, root); }, URIGHTS_ADMIN);

			m_pWebEm->RegisterPageCode("/zwavegetconfig.php", [this](auto&& session, auto&& req, auto&& rep) { ZWaveGetConfigFile(session, req, rep); });

			m_pWebEm->RegisterPageCode("/ozwcp/poll.xml", [this](auto&& session, auto&& req, auto&& rep) { ZWaveCPPollXml(session, req, rep); });
			m_pWebEm->RegisterPageCode("/ozwcp/cp.html", [this](auto&& session, auto&& req, auto&& rep) { ZWaveCPIndex(session, req, rep); });
			m_pWebEm->RegisterPageCode("/ozwcp/confparmpost.html", [this](auto&& session, auto&& req, auto&& rep) { ZWaveCPNodeGetConf(session, req, rep); });
			m_pWebEm->RegisterPageCode("/ozwcp/refreshpost.html", [this](auto&& session, auto&& req, auto&& rep) { ZWaveCPNodeGetValues(session, req, rep); });
			m_pWebEm->RegisterPageCode("/ozwcp/valuepost.html", [this](auto&& session, auto&& req, auto&& rep) { ZWaveCPNodeSetValue(session, req, rep); });
			m_pWebEm->RegisterPageCode("/ozwcp/buttonpost.html", [this](auto&& session, auto&& req, auto&& rep) { ZWaveCPNodeSetButton(session, req, rep); });
			m_pWebEm->RegisterPageCode("/ozwcp/admpost.html", [this](auto&& session, auto&& req, auto&& rep) { ZWaveCPAdminCommand(session, req, rep); });
			m_pWebEm->RegisterPageCode("/ozwcp/nodepost.html", [this](auto&& session, auto&& req, auto&& rep) { ZWaveCPNodeChange(session, req, rep); });
			m_pWebEm->RegisterPageCode("/ozwcp/thpost.html", [this](auto&& session, auto&& req, auto&& rep) { ZWaveCPTestHeal(session, req, rep); });
			m_pWebEm->RegisterPageCode("/ozwcp/topopost.html", [this](auto&& session, auto&& req, auto&& rep) { ZWaveCPGetTopo(session, req, rep); });
			m_pWebEm->RegisterPageCode("/ozwcp/statpost.html", [this](auto&& session, auto&& req, auto&& rep) { ZWaveCPGetStats(session, req, rep); });
			m_pWebEm->RegisterPageCode("/ozwcp/grouppost.html", [this](auto&& session, auto&& req, auto&& rep) { ZWaveCPSetGroup(session, req, rep); });
			//
			RegisterCommandCode("getopenzwavenodes", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetOpenZWaveNodes(session, req, root); }, URIGHTS_ADMIN);
#endif

			// EnOcean helpers cmds
			RegisterCommandCode("enoceangetmanufacturers", [this](auto&& session, auto&& req, auto&& root) { Cmd_EnOceanGetManufacturers(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("enoceangetrorgs", [this](auto&& session, auto&& req, auto&& root) { Cmd_EnOceanGetRORGs(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("enoceangetprofiles", [this](auto&& session, auto&& req, auto&& root) { Cmd_EnOceanGetProfiles(session, req, root); }, URIGHTS_ADMIN);

			// EnOcean ESP3 cmds
			RegisterCommandCode("esp3enablelearnmode", [this](auto&& session, auto&& req, auto&& root) { Cmd_EnOceanESP3EnableLearnMode(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("esp3isnodeteachedin", [this](auto&& session, auto&& req, auto&& root) { Cmd_EnOceanESP3IsNodeTeachedIn(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("esp3cancelteachin", [this](auto&& session, auto&& req, auto&& root) { Cmd_EnOceanESP3CancelTeachIn(session, req, root); }, URIGHTS_ADMIN);

			RegisterCommandCode("esp3controllerreset", [this](auto&& session, auto&& req, auto&& root) { Cmd_EnOceanESP3ControllerReset(session, req, root); }, URIGHTS_ADMIN);

			RegisterCommandCode("esp3updatenode", [this](auto&& session, auto&& req, auto&& root) { Cmd_EnOceanESP3UpdateNode(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("esp3deletenode", [this](auto&& session, auto&& req, auto&& root) { Cmd_EnOceanESP3DeleteNode(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("esp3getnodes", [this](auto&& session, auto&& req, auto&& root) { Cmd_EnOceanESP3GetNodes(session, req, root); }, URIGHTS_ADMIN);

			//Dynamic Price
			RegisterCommandCode("getdynamicpricedevices", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetDynamicPriceDevices(session, req, root); }, URIGHTS_ADMIN);

			//EnergyDashboard
			RegisterCommandCode("getenergydashboarddevices", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetEnergyDashboardDevices(session, req, root); });
			RegisterCommandCode("getenergybalance", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetEnergyBalance(session, req, root); });

			//kWh stats
			RegisterCommandCode("getkwhstats", [this](auto&& session, auto&& req, auto&& root) { Cmd_GetkWhStats(session, req, root); });
			RegisterCommandCode("resetkwhstats", [this](auto&& session, auto&& req, auto&& root) { Cmd_ResetkWhStats(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("fixkwhstats", [this](auto&& session, auto&& req, auto&& root) { Cmd_FixkWhStats(session, req, root); }, URIGHTS_ADMIN);
			RegisterCommandCode("fixcounterprices", [this](auto&& session, auto&& req, auto&& root) { Cmd_FixCounterPrices(session, req, root); }, URIGHTS_ADMIN);

			// Dashboard 2.0 layout management
			RegisterCommandCode("getdashboardlayouts",    [this](auto&& session, auto&& req, auto&& root) { Cmd_GetDashboardLayouts(session, req, root); });
			RegisterCommandCode("getdashboardlayout",     [this](auto&& session, auto&& req, auto&& root) { Cmd_GetDashboardLayout(session, req, root); });
			RegisterCommandCode("savedashboardlayout",    [this](auto&& session, auto&& req, auto&& root) { Cmd_SaveDashboardLayout(session, req, root); });
			RegisterCommandCode("deletedashboardlayout",  [this](auto&& session, auto&& req, auto&& root) { Cmd_DeleteDashboardLayout(session, req, root); });
			RegisterCommandCode("copydashboardlayout",    [this](auto&& session, auto&& req, auto&& root) { Cmd_CopyDashboardLayout(session, req, root); });

			//Whitelist
			m_pWebEm->RegisterWhitelistURLString("/images/floorplans/plan");

			_log.Debug(DEBUG_WEBSERVER, "WebServer(%s) started with %d Registered Commands", m_server_alias.c_str(), (int)m_webcommands.size());
			m_pWebEm->DebugRegistrations();

			// Start normal worker thread
			m_bDoStop = false;
			m_thread = std::make_shared<std::thread>([this] { Do_Work(); });
			std::string server_name = "WebServer_" + settings.listening_port;
			SetThreadName(m_thread->native_handle(), server_name.c_str());
			return (m_thread != nullptr);
		}

		void CWebServer::StopServer()
		{
			g_McpPush.Stop();
			WebAssetFetch::Shutdown();
			m_bDoStop = true;
			try
			{
				if (m_pWebEm != nullptr)
				{
					// Tell clients why they are disconnected (1001) instead of a plain
					// TCP close; already asked by CWebServerHelper::StopServers when
					// all servers stop together.
					if (CloseWebsockets(ws_close_code::going_away, "server shutting down") > 0)
						sleep_milliseconds(kWebsocketCloseFlushMs);
					m_pWebEm->Stop();
				}
				if (m_thread)
				{
					m_thread->join();
					m_thread.reset();
				}
				if (m_pWebEm != nullptr)
				{
					delete m_pWebEm;
					m_pWebEm = nullptr;
				}
			}
			catch (...)
			{
			}
		}

		int CWebServer::CloseWebsockets(const uint16_t code, const std::string& reason)
		{
			if (m_pWebEm == nullptr)
				return 0;
			int count = 0;
			m_pWebEm->ForEachHandler([&count, code, &reason](IWebsocketHandler* pHandler) {
				auto pDomoticzHandler = dynamic_cast<CDomoticzWebsocketHandler*>(pHandler);
				if ((pDomoticzHandler != nullptr) && pDomoticzHandler->RequestClose(code, reason))
					count++;
			});
			return count;
		}

		void CWebServer::SetWebCompressionMode(const _eWebCompressionMode gzmode)
		{
			if (m_pWebEm == nullptr)
				return;
			m_pWebEm->SetWebCompressionMode(gzmode);
		}

		void CWebServer::SetAllowPlainBasicAuth(const bool allow)
		{
			if (m_pWebEm == nullptr)
				return;
			m_pWebEm->SetAllowPlainBasicAuth(allow);
		}

		void CWebServer::SetWebTheme(const std::string& themename)
		{
			if (m_pWebEm == nullptr)
				return;
			m_pWebEm->SetWebTheme(themename);
		}

		void CWebServer::SetWebRoot(const std::string& webRoot)
		{
			if (m_pWebEm == nullptr)
				return;
			m_pWebEm->SetWebRoot(webRoot);
		}

		void CWebServer::SetIamSettings(const iamserver::iam_settings& iamsettings)
		{
			m_iamsettings = iamsettings;
		}

		void CWebServer::RegisterCommandCode(const char* idname, const webserver_response_function& ResponseFunction, const _eUserRights minRights, bool bypassAuthentication)
		{
			if (m_webcommands.find(idname) != m_webcommands.end())
			{
				_log.Debug(DEBUG_WEBSERVER, "CWebServer::RegisterCommandCode :%s already registered", idname);
				return;
			}
			m_webcommands.insert(std::pair<std::string, _tWebCommand>(std::string(idname), { ResponseFunction, minRights }));
			if (bypassAuthentication)
			{
				m_pWebEm->RegisterWhitelistCommandsString(idname);
			}
		}

		bool CWebServer::IsIdxForUser(const WebEmSession* pSession, const int Idx)
		{
			if (pSession->rights == 2)
				return true;
			if (pSession->rights == 0)
				return false; // viewer
			// User
			if (Idx < 0)
				return false;
			return IsDeviceVisibleToUser(pSession->username, pSession->rights, static_cast<uint64_t>(Idx));
		}

		bool CWebServer::CheckIdxAccess(WebEmSession& session, const uint64_t Idx)
		{
			if (IsDeviceVisibleToUser(session.username, session.rights, Idx))
				return true;
			session.reply_status = reply::forbidden;
			return false;
		}

		bool CWebServer::CheckIdxAccess(WebEmSession& session, const std::string& Idx)
		{
			if (session.rights == URIGHTS_ADMIN)
				return true;
			// The handler parses the same string afterwards, so accept digits only: a value
			// that parses differently here than there must not slip past the share check.
			if (Idx.empty() || (Idx.size() > 18) || (Idx.find_first_not_of("0123456789") != std::string::npos))
			{
				session.reply_status = reply::forbidden;
				return false;
			}
			return CheckIdxAccess(session, static_cast<uint64_t>(std::strtoull(Idx.c_str(), nullptr, 10)));
		}

		// Resolves the account whose device shares apply to a session user. Reads the database instead of
		// m_users: that cache belongs to one web server, is only reloaded by the server that handled a user
		// or share change, and is not locked against callers on other threads.
		// Returns false when the user is unknown, inactive or an expired/removed access token (fail closed).
		// Access tokens have no device shares, so bAllVisible is set for a valid token (as for GetJSonDevices).
		bool CWebServer::ResolveSharedDevicesUser(const std::string& username, unsigned long& userID, bool& bAllVisible)
		{
			userID = 0;
			bAllVisible = false;
			if (username.empty())
				return false;
			if ((username.size() > 3) && (username.compare(0, 3, "at:") == 0))
			{
				// Only the "at:<digits>" form the token generator writes
				if (username.find_first_not_of("0123456789", 3) != std::string::npos)
					return false;
				char* pEnd = nullptr;
				const unsigned long tokenID = std::strtoul(username.c_str() + 3, &pEnd, 10);
				if ((pEnd == nullptr) || (*pEnd != '\0'))
					return false;
				CSQLHelper::_tAccessToken at;
				if (!m_sql.GetAccessToken(tokenID, at))
					return false;
				if ((at.Expiry != 0) && (at.Expiry < time(nullptr)))
					return false;
				bAllVisible = true;
				return true;
			}
			// Compare decoded names, the same way LoadUsers reads them
			std::vector<std::vector<std::string>> result = m_sql.safe_query("SELECT ID, Username FROM Users WHERE (Active == 1)");
			for (const auto& sd : result)
			{
				if (base64_decode(sd[1]) == username)
				{
					userID = std::strtoul(sd[0].c_str(), nullptr, 10);
					return true;
				}
			}
			return false;
		}

		bool CWebServer::GetUserVisibleDevices(const std::string& username, const _eUserRights rights, std::set<uint64_t>& visibleIdxs)
		{
			visibleIdxs.clear();
			if (rights == URIGHTS_ADMIN)
				return true;
			unsigned long userID = 0;
			bool bAllVisible = false;
			if (!ResolveSharedDevicesUser(username, userID, bAllVisible))
				return false;
			if (bAllVisible)
				return true;

			// Read the shares from the database, not the cached TotSensors (see ResolveSharedDevicesUser)
			std::vector<std::vector<std::string>> result =
				m_sql.safe_query("SELECT DeviceRowID FROM SharedDevices WHERE (SharedUserID == %lu)", userID);
			if (result.empty())
				return true; // nothing shared means every device
			for (const auto& sd : result)
				visibleIdxs.insert(std::strtoull(sd[0].c_str(), nullptr, 10));
			return false;
		}

		bool CWebServer::IsDeviceVisibleToUser(const std::string& username, const _eUserRights rights, const uint64_t idx)
		{
			if (rights == URIGHTS_ADMIN)
				return true;
			unsigned long userID = 0;
			bool bAllVisible = false;
			if (!ResolveSharedDevicesUser(username, userID, bAllVisible))
				return false;
			if (bAllVisible)
				return true;

			// Read the shares from the database, see GetUserVisibleDevices
			std::vector<std::vector<std::string>> result =
				m_sql.safe_query("SELECT COUNT(*), SUM(DeviceRowID == %" PRIu64 ") FROM SharedDevices WHERE (SharedUserID == %lu)", idx, userID);
			if (result.empty() || (std::stoi(result[0][0]) == 0))
				return true; // nothing shared means every device
			return (std::atoi(result[0][1].c_str()) > 0);
		}

		std::set<uint64_t> CWebServer::GetEnergyDashboardDeviceIdxs()
		{
			std::set<uint64_t> idxs;
			std::string szESettings;
			Json::Value jSettings;
			if (!m_sql.GetPreferencesVar("ESettings", szESettings) || !ParseJSon(szESettings, jSettings) || !jSettings.isObject())
				return idxs;

			auto add = [&idxs](const Json::Value& jIdx) {
				if (jIdx.isInt() && (jIdx.asInt() > 0))
					idxs.insert(static_cast<uint64_t>(jIdx.asInt()));
			};
			for (const char* szKey : { "idP1", "idGas", "idWater", "idSolar", "idBatteryWatt", "idBatterySoc", "idBatteryVolt", "idBatteryEnergyIn", "idBatteryEnergyOut",
				"idTextSensor", "idOutsideTempSensor", "idExtra1", "idExtra2", "idExtra3" })
				add(jSettings[szKey]);
			for (const auto& jIdx : jSettings["idAirco"])
				add(jIdx);
			return idxs;
		}

		bool CWebServer::CheckIdxReadAccess(WebEmSession& session, const std::string& Idx)
		{
			if (session.rights == URIGHTS_ADMIN)
				return true;
			// Digits only, so this and the handler's own parsing see the same device
			if (!Idx.empty() && (Idx.size() <= 18) && (Idx.find_first_not_of("0123456789") == std::string::npos)
				&& (GetEnergyDashboardDeviceIdxs().count(std::strtoull(Idx.c_str(), nullptr, 10)) != 0))
				return true;
			return CheckIdxAccess(session, Idx);
		}

		void CWebServer::ReloadSecuritySettings()
		{
			if (m_pWebEm == nullptr)
				return;

			LoadUsers();

			int iProxyHeaderFamily = static_cast<int>(ProxyHeaderFamily::XForwardedFor);
			m_sql.GetPreferencesVar("WebProxyHeaderFamily", iProxyHeaderFamily);
			if (iProxyHeaderFamily != m_iProxyHeaderFamily)
				_log.Log(LOG_STATUS, "WebServer: Proxy header family changed, restart Domoticz to apply it.");

			m_pWebEm->ClearTrustedNetworks();
			std::string TrustedNetworks;
			if (m_sql.GetPreferencesVar("WebLocalNetworks", TrustedNetworks))
			{
				std::vector<std::string> strarray;
				StringSplit(TrustedNetworks, ";", strarray);
				for (const auto& str : strarray)
					m_pWebEm->AddTrustedNetworks(str);
			}

			std::string sAllowedCorsOrigins;
			int nCorsAllowTrusted = 0;
			m_sql.GetPreferencesVar("WebAllowedCORSOrigins", sAllowedCorsOrigins);
			m_sql.GetPreferencesVar("WebCORSAllowTrustedNetworks", nCorsAllowTrusted);
			m_pWebEm->SetCorsPolicy(ParseCorsOrigins(sAllowedCorsOrigins), nCorsAllowTrusted != 0);
			if (sAllowedCorsOrigins.find('*') != std::string::npos)
				_log.Log(LOG_STATUS, "SECURITY RISK! CORS origin '*' is configured: every website can call the API from a browser on a trusted network! Restrict 'Allowed CORS origins' in Settings/Security to specific origins.");

			int nAllowPlainBasicAuth = 0;
			m_sql.GetPreferencesVar("AllowPlainBasicAuth", nAllowPlainBasicAuth);
			m_pWebEm->SetAllowPlainBasicAuth(nAllowPlainBasicAuth != 0);

			if (m_bIgnoreUsernamePassword)
			{
				m_pWebEm->AddTrustedNetworks("0.0.0.0/0");	// IPv4
				m_pWebEm->AddTrustedNetworks("::");	// IPv6
				_log.Log(LOG_ERROR, "SECURITY RISK! Allowing access without username/password as all incoming traffic is considered trusted! Change admin password asap and restart Domoticz!");

				if (m_users.empty())
				{
					AddUser(99999, "tmpadmin", "tmpadmin", "", "", (_eUserRights)URIGHTS_ADMIN, 0x1F);
					_log.Debug(DEBUG_AUTH, "[Start server] Added tmpadmin User as no active Users where found!");
				}
			}
		}

		void CWebServer::LoadUsers()
		{
			ClearUserPasswords();
			// Add Users
			std::vector<std::vector<std::string>> result;
			result = m_sql.safe_query("SELECT ID, Active, Username, Password, MFAsecret, Rights, TabsEnabled, Passkeys FROM Users");
			if (!result.empty())
			{
				for (const auto& sd : result)
				{
					int bIsActive = static_cast<int>(atoi(sd[1].c_str()));
					if (bIsActive)
					{
						unsigned long ID = (unsigned long)atol(sd[0].c_str());

						std::string username = base64_decode(sd[2]);
						std::string password = sd[3];
						std::string mfatoken = sd[4];

						_eUserRights rights = (_eUserRights)atoi(sd[5].c_str());
						int activetabs = atoi(sd[6].c_str());
						std::string passkeys = sd[7];

						AddUser(ID, username, password, mfatoken, passkeys, rights, activetabs);
					}
				}
			}
			// Add 'Applications' as User with special privilege URIGHTS_CLIENTID
			result.clear();
			m_client_redirect_uris.clear();
			result = m_sql.safe_query("SELECT ID, Active, Public, Applicationname, Secret, Pemfile, RefreshExpire, SigningSecret, AcceptLegacyTokensUntil, RedirectUris FROM Applications");
			if (!result.empty())
			{
				for (const auto& sd : result)
				{
					int bIsActive = static_cast<int>(atoi(sd[1].c_str()));
					if (bIsActive)
					{
						unsigned long ID = (unsigned long)m_iamsettings.getUserIdxOffset() + (unsigned long)atol(sd[0].c_str());
						int bPublic = static_cast<int>(atoi(sd[2].c_str()));
						std::string applicationname = sd[3];
						std::string secret = sd[4];
						std::string pemfile = sd[5];
						uint32_t refreshexpire = static_cast<uint32_t>(atol(sd[6].c_str()));
						std::string signingsecret = sd[7];
						time_t accept_legacy_until = static_cast<time_t>(atol(sd[8].c_str()));
						// Use asymmetric signing only when a PEM key file is actually configured
						int useAsymmetric = (bPublic && !pemfile.empty()) ? 1 : 0;
						AddUser(ID, applicationname, secret, "", "", URIGHTS_CLIENTID, useAsymmetric, pemfile, refreshexpire, signingsecret, accept_legacy_until);

						std::vector<std::string> rawuris;
						StringSplit(sd[9], "\n", rawuris);
						std::vector<std::string> redirecturis;
						for (auto& uri : rawuris)
						{
							stdreplace(uri, "\r", "");
							stdstring_trim(uri);
							if (!uri.empty())
								redirecturis.push_back(uri);
						}
						m_client_redirect_uris[applicationname] = redirecturis;
					}
				}
			}

			// Register access tokens as synthetic users so JWT validation resolves "at:<ID>" subjects
			{
				auto tokens = m_sql.GetAccessTokens();
				time_t now = time(nullptr);
				for (const auto& t : tokens)
				{
					if (t.Expiry != 0 && t.Expiry < now)
						continue; // Skip expired tokens
					std::string username = "at:" + std::to_string(t.ID);
					unsigned long syntheticID = 40000UL + t.ID;
					m_pWebEm->AddUserPassword(syntheticID, username, "", "", "",
						static_cast<_eUserRights>(t.Rights), 0, "", "", 0, "", 0);
				}
			}

			m_mainworker.LoadSharedUsers();
		}

		void CWebServer::AddUser(const unsigned long ID, const std::string& username, const std::string& password, const std::string& mfatoken, const std::string& passkeys, const int userrights, const int activetabs, const std::string& pemfile, const uint32_t refreshexpire, const std::string& signingsecret, const time_t accept_legacy_until)
		{
			if (m_pWebEm == nullptr)
				return;
			std::vector<std::vector<std::string>> result = m_sql.safe_query("SELECT COUNT(*) FROM SharedDevices WHERE (SharedUserID == '%d')", ID);
			if (result.empty())
				return;

			// Let's see if we can load the public/private keyfile for this user/client
			std::string privkey = "";
			std::string pubkey = "";
			if (!pemfile.empty())
			{
				std::string sErr = "";
				std::ifstream ifs;

				std::string szTmpFile = szUserDataFolder + pemfile;

				ifs.open(szTmpFile);
				if (ifs.is_open())
				{
					std::string sLine = "";
					int i = 0;
					bool bPriv = false;
					bool bPrivFound = false;
					bool bPub = false;
					bool bPubFound = false;
					while (std::getline(ifs, sLine))
					{
						sLine += '\n';	// Newlines need to be added so the SSL library understands the Public/Private keys
						if (sLine.find("-----BEGIN PUBLIC KEY") != std::string::npos)
						{
							bPub = true;
						}
						if (sLine.find("-----BEGIN PRIVATE KEY") != std::string::npos)
						{
							bPriv = true;
						}
						if (bPriv)
							privkey += sLine;
						if (bPub)
							pubkey += sLine;
						if (sLine.find("-----END PUBLIC KEY") != std::string::npos)
						{
							if (bPub)
								bPubFound = true;
							bPub = false;
						}
						if (sLine.find("-----END PRIVATE KEY") != std::string::npos)
						{
							if (bPriv)
								bPrivFound = true;
							bPriv = false;
						}
						i++;
					}
					_log.Debug(DEBUG_AUTH, "Add User: Found PEMfile (%s) for User (%s) with %d lines. PubKey (%d), PrivKey (%d)", szTmpFile.c_str(), username.c_str(), i, bPubFound, bPrivFound);
					ifs.close();
					if (!bPubFound)
						sErr = "Unable to find a Public key within the PEMfile";
					else if (!bPrivFound)
						_log.Log(LOG_STATUS, "AddUser: Pemfile (%s) only has a Public key, so only verification is possible. Token generation has to be done external.", szTmpFile.c_str());
				}
				else
					sErr = "Unable to find/open file";

				if (!sErr.empty())
				{
					_log.Log(LOG_STATUS, "AddUser: Unable to load and process given PEMfile (%s) (%s)!", szTmpFile.c_str(), sErr.c_str());
					return;
				}
			}

			_tWebUserPassword wtmp;
			wtmp.ID = ID;
			wtmp.Username = username;
			wtmp.Password = password;
			wtmp.Mfatoken = mfatoken;
			wtmp.Passkeys = passkeys;
			wtmp.PrivKey = privkey;
			wtmp.PubKey = pubkey;
			wtmp.userrights = (_eUserRights)userrights;
			wtmp.ActiveTabs = activetabs;
			wtmp.RefreshExpire = refreshexpire;
			wtmp.SigningSecret = signingsecret.empty() ? password : signingsecret;
			wtmp.TotSensors = atoi(result[0][0].c_str());
			m_users.push_back(wtmp);

			_tUserAccessCode utmp;
			utmp.ID = ID;
			utmp.UserName = username;
			utmp.clientID = -1;
			utmp.ExpTime = 0;
			utmp.AuthCode = "";
			utmp.Scope = "";
			utmp.RedirectUri = "";
			m_accesscodes.push_back(utmp);

			m_pWebEm->AddUserPassword(ID, username, password, mfatoken, passkeys, (_eUserRights)userrights, activetabs, privkey, pubkey, refreshexpire, signingsecret, accept_legacy_until);
		}

		void CWebServer::ClearUserPasswords()
		{
			m_users.clear();
			m_accesscodes.clear();
			if (m_pWebEm)
				m_pWebEm->ClearUserPasswords();
		}

		Json::Value CWebServer::ParsePasskeys(const std::string& passkeysJson)
		{
			Json::Value result(Json::arrayValue);
			if (passkeysJson.empty())
				return result;
			if (!ParseJSon(passkeysJson, result) || !result.isArray())
				return Json::Value(Json::arrayValue);
			return result;
		}

		std::string CWebServer::SerializePasskeys(const Json::Value& passkeys)
		{
			return JSonToRawString(passkeys);
		}

		bool CWebServer::AddPasskeyToUser(unsigned long userID, const std::string& credentialID, const std::string& publicKey, const std::string& credentialName, const std::string& deviceInfo)
		{
			int iUser = -1;
			for (size_t i = 0; i < m_users.size(); i++) {
				if (m_users[i].ID == userID) { iUser = (int)i; break; }
			}
			if (iUser == -1) return false;

			Json::Value passkeys = ParsePasskeys(m_users[iUser].Passkeys);
			Json::Value newPasskey;
			newPasskey["id"] = credentialID;
			newPasskey["key"] = publicKey;
			newPasskey["cnt"] = 0;
			newPasskey["name"] = credentialName;
			if (!deviceInfo.empty())
				newPasskey["device"] = deviceInfo;

			time_t now = mytime(nullptr);
			struct tm ltime;
			localtime_r(&now, &ltime);
			char szTmp[50];
			strftime(szTmp, sizeof(szTmp), "%Y-%m-%dT%H:%M:%S", &ltime);
			newPasskey["created"] = std::string(szTmp);

			passkeys.append(newPasskey);
			return SaveUserPasskeys(userID, SerializePasskeys(passkeys));
		}

		bool CWebServer::RemovePasskeyFromUser(unsigned long userID, const std::string& credentialID)
		{
			int iUser = -1;
			for (size_t i = 0; i < m_users.size(); i++) {
				if (m_users[i].ID == userID) { iUser = (int)i; break; }
			}
			if (iUser == -1) return false;

			Json::Value passkeys = ParsePasskeys(m_users[iUser].Passkeys);
			Json::Value newPasskeys(Json::arrayValue);
			for (Json::ArrayIndex i = 0; i < passkeys.size(); i++) {
				if (passkeys[i]["id"].asString() != credentialID)
					newPasskeys.append(passkeys[i]);
			}
			return SaveUserPasskeys(userID, SerializePasskeys(newPasskeys));
		}

		int CWebServer::FindUserByPasskeyCredentialID(const std::string& credentialID)
		{
			for (size_t i = 0; i < m_users.size(); i++) {
				if (m_users[i].Passkeys.empty()) continue;
				Json::Value passkeys = ParsePasskeys(m_users[i].Passkeys);
				for (Json::ArrayIndex j = 0; j < passkeys.size(); j++) {
					if (passkeys[j]["id"].asString() == credentialID)
						return (int)i;
				}
			}
			return -1;
		}

		bool CWebServer::UpdatePasskeySignCount(unsigned long userID, const std::string& credentialID, uint32_t newSignCount)
		{
			int iUser = -1;
			for (size_t i = 0; i < m_users.size(); i++) {
				if (m_users[i].ID == userID) { iUser = (int)i; break; }
			}
			if (iUser == -1) return false;

			Json::Value passkeys = ParsePasskeys(m_users[iUser].Passkeys);
			for (Json::ArrayIndex i = 0; i < passkeys.size(); i++) {
				if (passkeys[i]["id"].asString() == credentialID) {
					passkeys[i]["cnt"] = newSignCount;
					return SaveUserPasskeys(userID, SerializePasskeys(passkeys));
				}
			}
			return false;
		}

		bool CWebServer::HasAnyPasskeys()
		{
			for (const auto& user : m_users) {
				if (user.Passkeys.empty()) continue;
				Json::Value passkeys = ParsePasskeys(user.Passkeys);
				if (passkeys.size() > 0) return true;
			}
			return false;
		}

		bool CWebServer::SaveUserPasskeys(unsigned long userID, const std::string& passkeysJson)
		{
			m_sql.safe_query("UPDATE Users SET Passkeys='%q' WHERE (ID==%lu)", passkeysJson.c_str(), userID);
			LoadUsers();
			return true;
		}

		int CWebServer::FindClient(const char* szClientName)
		{
			int iClient = 0;
			for (const auto& user : m_users)
			{
				if ((user.Username == szClientName) && (user.userrights == URIGHTS_CLIENTID))
					return iClient;
				iClient++;
			}
			return -1;
		}

		int CWebServer::FindUser(const char* szUserName)
		{
			int iUser = 0;
			for (const auto& user : m_users)
			{
				if ((user.Username == szUserName) && (user.userrights != URIGHTS_CLIENTID))
					return iUser;
				iUser++;
			}
			return -1;
		}

		bool CWebServer::FindAdminUser()
		{
			return std::any_of(m_users.begin(), m_users.end(), [](const _tWebUserPassword& user) { return user.userrights == URIGHTS_ADMIN; });
		}

		int CWebServer::CountAdminUsers()
		{
			int iAdmins = 0;
			for (const auto& user : m_users)
			{
				if (user.userrights == URIGHTS_ADMIN)
					iAdmins++;
			}
			return iAdmins;
		}

		void CWebServer::GetJSonDevices(Json::Value& root, const std::string& rused, const std::string& rfilter, const std::string& order, const std::string& rowid, const std::string& planID,
			const std::string& floorID, const bool bDisplayHidden, const bool bDisplayDisabled, const bool bFetchFavorites, const time_t LastUpdate,
			const std::string& username, const std::string& hardwareid)
		{
			std::vector<std::vector<std::string>> result;

			time_t now = mytime(nullptr);
			struct tm tm1;
			localtime_r(&now, &tm1);
			struct tm tLastUpdate;
			localtime_r(&now, &tLastUpdate);

			const time_t iLastUpdate = LastUpdate - 1;

			int SensorTimeOut = 60;
			m_sql.GetPreferencesVar("SensorTimeout", SensorTimeOut);

			// Get All Hardware ID's/Names, need them later
			std::map<int, _tHardwareListInt> _hardwareNames;
			result = m_sql.safe_query("SELECT ID, Name, Enabled, Type, Mode1, Mode2 FROM Hardware");
			if (!result.empty())
			{
				for (const auto& sd : result)
				{
					_tHardwareListInt tlist;
					int ID = atoi(sd[0].c_str());
					tlist.Name = sd[1];
					tlist.Enabled = (atoi(sd[2].c_str()) != 0);
					tlist.HardwareTypeVal = atoi(sd[3].c_str());
#ifndef ENABLE_PYTHON
					tlist.HardwareType = Hardware_Type_Desc(tlist.HardwareTypeVal);
#else
					if (tlist.HardwareTypeVal != HTYPE_PythonPlugin)
					{
						tlist.HardwareType = Hardware_Type_Desc(tlist.HardwareTypeVal);
					}
					else
					{
						tlist.HardwareType = PluginHardwareDesc(ID);
					}
#endif
					tlist.Mode1 = sd[4];
					tlist.Mode2 = sd[5];
					_hardwareNames[ID] = tlist;
				}
			}

			root["ActTime"] = static_cast<int>(now);

			char szTmp[300];

			if (!m_mainworker.m_LastSunriseSet.empty())
			{
				std::vector<std::string> strarray;
				StringSplit(m_mainworker.m_LastSunriseSet, ";", strarray);
				if (strarray.size() == 10)
				{
					// strftime(szTmp, 80, "%b %d %Y %X", &tm1);
					strftime(szTmp, 80, "%Y-%m-%d %X", &tm1);
					root["ServerTime"] = szTmp;
					root["Sunrise"] = strarray[0];
					root["Sunset"] = strarray[1];
					root["SunAtSouth"] = strarray[2];
					root["CivTwilightStart"] = strarray[3];
					root["CivTwilightEnd"] = strarray[4];
					root["NautTwilightStart"] = strarray[5];
					root["NautTwilightEnd"] = strarray[6];
					root["AstrTwilightStart"] = strarray[7];
					root["AstrTwilightEnd"] = strarray[8];
					root["DayLength"] = strarray[9];
				}
			}

			// Reject SQL injection: rowid is used as an integer id list (IN (...)), hardwareid/planID/floorID
			// as a single integer id, and order as a column name. Anything else is not a valid request.
			if ((!rowid.empty() && rowid.find_first_not_of("0123456789,") != std::string::npos)
				|| (!hardwareid.empty() && hardwareid.find_first_not_of("0123456789") != std::string::npos)
				|| (!planID.empty() && planID.find_first_not_of("0123456789") != std::string::npos)
				|| (!floorID.empty() && floorID.find_first_not_of("0123456789") != std::string::npos))
			{
				return;
			}

			std::string szOrderBy;
			std::string szQuery;
			bool isAlpha = true;
			const std::string orderBy = order;
			for (char i : orderBy)
			{
				if (!isalpha(static_cast<unsigned char>(i)))
				{
					isAlpha = false;
				}
			}
			if (order.empty() || (!isAlpha))
			{
				szOrderBy = "A.[Order],A.LastUpdate DESC";
			}
			else
			{
				szOrderBy = "A.[Order],A." + order + " ASC";
			}

			unsigned char tempsign = m_sql.m_tempsign[0];

			bool bHaveUser = false;
			int iUser = -1;
			unsigned int totUserDevices = 0;
			bool bShowScenes = true;
			bHaveUser = (!username.empty());
			if (bHaveUser)
			{
				iUser = FindUser(username.c_str());
				if (iUser != -1)
				{
					
					if (m_users[iUser].TotSensors > 0)
					{
						bool bSkipSelectedDevices = false;
						if (m_users[iUser].userrights == URIGHTS_ADMIN)
						{
							bSkipSelectedDevices = (rused == "all");
						}
						if (!bSkipSelectedDevices)
						{
							result = m_sql.safe_query("SELECT COUNT(*) FROM SharedDevices WHERE (SharedUserID == %lu)", m_users[iUser].ID);
							if (!result.empty())
							{
								totUserDevices = (unsigned int)std::stoi(result[0][0]);
							}
						}
					}
					bShowScenes = (m_users[iUser].ActiveTabs & (1 << 1)) != 0;
				}
			}

			std::set<std::string> _HiddenDevices;
			bool bAllowDeviceToBeHidden = false;

			int ii = 0;
			if (rfilter == "all")
			{
				if ((bShowScenes) && ((rused == "all") || (rused == "true")))
				{
					// add scenes
					if (!rowid.empty())
						result = m_sql.safe_query("SELECT A.ID, A.Name, A.nValue, A.LastUpdate, A.Favorite, A.SceneType,"
							" A.Protected, B.XOffset, B.YOffset, B.PlanID, A.Description"
							" FROM Scenes as A"
							" LEFT OUTER JOIN DeviceToPlansMap as B ON (B.DeviceRowID==a.ID) AND (B.DevSceneType==1)"
							" WHERE (A.ID IN (%q))",
							rowid.c_str());
					else if ((!planID.empty()) && (planID != "0"))
						result = m_sql.safe_query("SELECT A.ID, A.Name, A.nValue, A.LastUpdate, A.Favorite, A.SceneType,"
							" A.Protected, B.XOffset, B.YOffset, B.PlanID, A.Description"
							" FROM Scenes as A, DeviceToPlansMap as B WHERE (B.PlanID=='%q')"
							" AND (B.DeviceRowID==a.ID) AND (B.DevSceneType==1) ORDER BY B.[Order]",
							planID.c_str());
					else if ((!floorID.empty()) && (floorID != "0"))
						result = m_sql.safe_query("SELECT A.ID, A.Name, A.nValue, A.LastUpdate, A.Favorite, A.SceneType,"
							" A.Protected, B.XOffset, B.YOffset, B.PlanID, A.Description"
							" FROM Scenes as A, DeviceToPlansMap as B, Plans as C"
							" WHERE (C.FloorplanID=='%q') AND (C.ID==B.PlanID) AND (B.DeviceRowID==a.ID)"
							" AND (B.DevSceneType==1) ORDER BY B.[Order]",
							floorID.c_str());
					else
					{
						szQuery = ("SELECT A.ID, A.Name, A.nValue, A.LastUpdate, A.Favorite, A.SceneType,"
							" A.Protected, B.XOffset, B.YOffset, B.PlanID, A.Description"
							" FROM Scenes as A"
							" LEFT OUTER JOIN DeviceToPlansMap as B ON (B.DeviceRowID==a.ID) AND (B.DevSceneType==1)"
							" ORDER BY ");
						szQuery += szOrderBy;
						result = m_sql.safe_query(szQuery.c_str(), order.c_str());
					}

					if (!result.empty())
					{
						for (const auto& sd : result)
						{
							unsigned char favorite = atoi(sd[4].c_str());
							// Check if we only want favorite devices
							if ((bFetchFavorites) && (!favorite))
								continue;

							std::string sLastUpdate = sd[3];

							if (iLastUpdate != 0)
							{
								time_t cLastUpdate;
								ParseSQLdatetime(cLastUpdate, tLastUpdate, sLastUpdate, tm1.tm_isdst);
								if (cLastUpdate <= iLastUpdate)
									continue;
							}

							int nValue = atoi(sd[2].c_str());

							unsigned char scenetype = atoi(sd[5].c_str());
							int iProtected = atoi(sd[6].c_str());

							std::string sSceneName = sd[1];
							if (!bDisplayHidden && sSceneName[0] == '$')
							{
								continue;
							}

							if (scenetype == 0)
							{
								root["result"][ii]["Type"] = "Scene";
								root["result"][ii]["TypeImg"] = "scene";
								root["result"][ii]["Image"] = "Push";
							}
							else
							{
								root["result"][ii]["Type"] = "Group";
								root["result"][ii]["TypeImg"] = "group";
							}

							// has this scene/group already been seen, now with different plan?
							// assume results are ordered such that same device is adjacent
							// if the idx and the Type are equal (type to prevent matching against Scene with same idx)
							std::string thisIdx = sd[0];

							if ((ii > 0) && thisIdx == root["result"][ii - 1]["idx"].asString())
							{
								std::string typeOfThisOne = root["result"][ii]["Type"].asString();
								if (typeOfThisOne == root["result"][ii - 1]["Type"].asString())
								{
									root["result"][ii - 1]["PlanIDs"].append(atoi(sd[9].c_str()));
									continue;
								}
							}

							root["result"][ii]["idx"] = sd[0];
							root["result"][ii]["Name"] = sSceneName;
							root["result"][ii]["Description"] = sd[10];
							root["result"][ii]["Favorite"] = favorite;
							root["result"][ii]["Protected"] = (iProtected != 0);
							root["result"][ii]["LastUpdate"] = sLastUpdate;
							root["result"][ii]["PlanID"] = sd[9].c_str();
							Json::Value jsonArray;
							jsonArray.append(atoi(sd[9].c_str()));
							root["result"][ii]["PlanIDs"] = jsonArray;

							if (nValue == 0)
								root["result"][ii]["Status"] = "Off";
							else if (nValue == 1)
								root["result"][ii]["Status"] = "On";
							else
								root["result"][ii]["Status"] = "Mixed";
							root["result"][ii]["Data"] = root["result"][ii]["Status"];
							uint64_t camIDX = m_mainworker.m_cameras.IsDevSceneInCamera(1, sd[0]);
							root["result"][ii]["UsedByCamera"] = (camIDX != 0) ? true : false;
							if (camIDX != 0)
							{
								std::stringstream scidx;
								scidx << camIDX;
								root["result"][ii]["CameraIdx"] = scidx.str();
								root["result"][ii]["CameraAspect"] = m_mainworker.m_cameras.GetCameraAspectRatio(scidx.str());
							}
							root["result"][ii]["XOffset"] = atoi(sd[7].c_str());
							root["result"][ii]["YOffset"] = atoi(sd[8].c_str());
							ii++;
						}
					}
				}
			}

			char szData[320];
			if (totUserDevices == 0)
			{
				// All
				if (!rowid.empty())
				{
					//_log.Log(LOG_STATUS, "Getting device with id: %s", rowid.c_str());
					result = m_sql.safe_query("SELECT A.ID, A.DeviceID, A.Unit, A.Name, A.Used, A.Type, A.SubType,"
						" A.SignalLevel, A.BatteryLevel, A.nValue, A.sValue,"
						" A.LastUpdate, A.Favorite, A.SwitchType, A.HardwareID,"
						" A.AddjValue, A.AddjMulti, A.AddjValue2, A.AddjMulti2,"
						" A.LastLevel, A.CustomImage, A.StrParam1, A.StrParam2,"
						" A.Protected, IFNULL(B.XOffset,0), IFNULL(B.YOffset,0), IFNULL(B.PlanID,0), A.Description,"
						" A.Options, A.Color, A.Icon "
						"FROM DeviceStatus A LEFT OUTER JOIN DeviceToPlansMap as B ON (B.DeviceRowID==a.ID) AND (B.DevSceneType==0) "
						"WHERE (A.ID IN (%q))"
						" ORDER BY A.ID",
						rowid.c_str());
				}
				else if ((!planID.empty()) && (planID != "0"))
					result = m_sql.safe_query("SELECT A.ID, A.DeviceID, A.Unit, A.Name, A.Used,"
						" A.Type, A.SubType, A.SignalLevel, A.BatteryLevel,"
						" A.nValue, A.sValue, A.LastUpdate, A.Favorite,"
						" A.SwitchType, A.HardwareID, A.AddjValue,"
						" A.AddjMulti, A.AddjValue2, A.AddjMulti2,"
						" A.LastLevel, A.CustomImage, A.StrParam1,"
						" A.StrParam2, A.Protected, B.XOffset, B.YOffset,"
						" B.PlanID, A.Description,"
						" A.Options, A.Color, A.Icon "
						"FROM DeviceStatus as A, DeviceToPlansMap as B "
						"WHERE (B.PlanID=='%q') AND (B.DeviceRowID==a.ID)"
						" AND (B.DevSceneType==0) ORDER BY B.[Order]",
						planID.c_str());
				else if ((!floorID.empty()) && (floorID != "0"))
					result = m_sql.safe_query("SELECT A.ID, A.DeviceID, A.Unit, A.Name, A.Used,"
						" A.Type, A.SubType, A.SignalLevel, A.BatteryLevel,"
						" A.nValue, A.sValue, A.LastUpdate, A.Favorite,"
						" A.SwitchType, A.HardwareID, A.AddjValue,"
						" A.AddjMulti, A.AddjValue2, A.AddjMulti2,"
						" A.LastLevel, A.CustomImage, A.StrParam1,"
						" A.StrParam2, A.Protected, B.XOffset, B.YOffset,"
						" B.PlanID, A.Description,"
						" A.Options, A.Color, A.Icon "
						"FROM DeviceStatus as A, DeviceToPlansMap as B,"
						" Plans as C "
						"WHERE (C.FloorplanID=='%q') AND (C.ID==B.PlanID)"
						" AND (B.DeviceRowID==a.ID) AND (B.DevSceneType==0) "
						"ORDER BY B.[Order]",
						floorID.c_str());
				else
				{
					if (!bDisplayHidden)
					{
						// Build a list of Hidden Devices
						result = m_sql.safe_query("SELECT ID FROM Plans WHERE (Name=='$Hidden Devices')");
						if (!result.empty())
						{
							std::string pID = result[0][0];
							result = m_sql.safe_query("SELECT DeviceRowID FROM DeviceToPlansMap WHERE (PlanID=='%q') AND (DevSceneType==0)", pID.c_str());
							if (!result.empty())
							{
								for (const auto& r : result)
								{
									_HiddenDevices.insert(r[0]);
								}
							}
						}
						bAllowDeviceToBeHidden = true;
					}

					if (order.empty() || (!isAlpha))
						szOrderBy = "A.[Order],A.LastUpdate DESC";
					else
					{
						szOrderBy = "A.[Order],A." + order + " ASC";
					}
					//_log.Log(LOG_STATUS, "Getting all devices: order by %s", szOrderBy);
					if (!hardwareid.empty())
					{
						szQuery = ("SELECT A.ID, A.DeviceID, A.Unit, A.Name, A.Used,A.Type, A.SubType,"
							" A.SignalLevel, A.BatteryLevel, A.nValue, A.sValue,"
							" A.LastUpdate, A.Favorite, A.SwitchType, A.HardwareID,"
							" A.AddjValue, A.AddjMulti, A.AddjValue2, A.AddjMulti2,"
							" A.LastLevel, A.CustomImage, A.StrParam1, A.StrParam2,"
							" A.Protected, IFNULL(B.XOffset,0), IFNULL(B.YOffset,0), IFNULL(B.PlanID,0), A.Description,"
							" A.Options, A.Color, A.Icon "
							"FROM DeviceStatus as A LEFT OUTER JOIN DeviceToPlansMap as B "
							"ON (B.DeviceRowID==a.ID) AND (B.DevSceneType==0) "
							"WHERE (A.HardwareID == %q) "
							"ORDER BY ");
						szQuery += szOrderBy;
						result = m_sql.safe_query(szQuery.c_str(), hardwareid.c_str(), order.c_str());
					}
					else
					{
						szQuery = ("SELECT A.ID, A.DeviceID, A.Unit, A.Name, A.Used,A.Type, A.SubType,"
							" A.SignalLevel, A.BatteryLevel, A.nValue, A.sValue,"
							" A.LastUpdate, A.Favorite, A.SwitchType, A.HardwareID,"
							" A.AddjValue, A.AddjMulti, A.AddjValue2, A.AddjMulti2,"
							" A.LastLevel, A.CustomImage, A.StrParam1, A.StrParam2,"
							" A.Protected, IFNULL(B.XOffset,0), IFNULL(B.YOffset,0), IFNULL(B.PlanID,0), A.Description,"
							" A.Options, A.Color, A.Icon "
							"FROM DeviceStatus as A LEFT OUTER JOIN DeviceToPlansMap as B "
							"ON (B.DeviceRowID==a.ID) AND (B.DevSceneType==0) "
							"ORDER BY ");
						szQuery += szOrderBy;
						result = m_sql.safe_query(szQuery.c_str(), order.c_str());
					}
				}
			}
			else
			{
				if (iUser == -1)
				{
					return;
				}
				// Specific devices
				if (!rowid.empty())
				{
					//_log.Log(LOG_STATUS, "Getting device with id: %s for user %lu", rowid.c_str(), m_users[iUser].ID);
					// Devices asked for by idx include those of the Energy Dashboard, so its pages work for every user
					std::string szEnergyIdxs;
					for (const uint64_t idx : GetEnergyDashboardDeviceIdxs())
						szEnergyIdxs += (szEnergyIdxs.empty() ? "" : ",") + std::to_string(idx);
					result = m_sql.safe_query("SELECT A.ID, A.DeviceID, A.Unit, A.Name, A.Used,"
						" A.Type, A.SubType, A.SignalLevel, A.BatteryLevel,"
						" A.nValue, A.sValue, A.LastUpdate, IFNULL(B.Favorite,0),"
						" A.SwitchType, A.HardwareID, A.AddjValue,"
						" A.AddjMulti, A.AddjValue2, A.AddjMulti2,"
						" A.LastLevel, A.CustomImage, A.StrParam1,"
						" A.StrParam2, A.Protected, IFNULL(C.XOffset,0),"
						" IFNULL(C.YOffset,0), IFNULL(C.PlanID,0), A.Description,"
						" A.Options, A.Color, A.Icon "
						"FROM DeviceStatus as A "
						"LEFT OUTER JOIN SharedDevices as B ON (B.DeviceRowID==A.ID) AND (B.SharedUserID==%lu) "
						"LEFT OUTER JOIN DeviceToPlansMap as C ON (C.DeviceRowID==A.ID) AND (C.DevSceneType==0) "
						"WHERE (A.ID IN (%q))"
						" AND ((B.DeviceRowID IS NOT NULL) OR (A.ID IN (%q)))"
						" ORDER BY A.ID",
						m_users[iUser].ID, rowid.c_str(), szEnergyIdxs.c_str());
				}
				else if ((!planID.empty()) && (planID != "0"))
					result = m_sql.safe_query("SELECT A.ID, A.DeviceID, A.Unit, A.Name, A.Used,"
						" A.Type, A.SubType, A.SignalLevel, A.BatteryLevel,"
						" A.nValue, A.sValue, A.LastUpdate, B.Favorite,"
						" A.SwitchType, A.HardwareID, A.AddjValue,"
						" A.AddjMulti, A.AddjValue2, A.AddjMulti2,"
						" A.LastLevel, A.CustomImage, A.StrParam1,"
						" A.StrParam2, A.Protected, C.XOffset,"
						" C.YOffset, C.PlanID, A.Description,"
						" A.Options, A.Color, A.Icon "
						"FROM DeviceStatus as A, SharedDevices as B,"
						" DeviceToPlansMap as C "
						"WHERE (C.PlanID=='%q') AND (C.DeviceRowID==a.ID)"
						" AND (B.DeviceRowID==a.ID) "
						"AND (B.SharedUserID==%lu) ORDER BY C.[Order]",
						planID.c_str(), m_users[iUser].ID);
				else if ((!floorID.empty()) && (floorID != "0"))
					result = m_sql.safe_query("SELECT A.ID, A.DeviceID, A.Unit, A.Name, A.Used,"
						" A.Type, A.SubType, A.SignalLevel, A.BatteryLevel,"
						" A.nValue, A.sValue, A.LastUpdate, B.Favorite,"
						" A.SwitchType, A.HardwareID, A.AddjValue,"
						" A.AddjMulti, A.AddjValue2, A.AddjMulti2,"
						" A.LastLevel, A.CustomImage, A.StrParam1,"
						" A.StrParam2, A.Protected, C.XOffset, C.YOffset,"
						" C.PlanID, A.Description,"
						" A.Options, A.Color, A.Icon "
						"FROM DeviceStatus as A, SharedDevices as B,"
						" DeviceToPlansMap as C, Plans as D "
						"WHERE (D.FloorplanID=='%q') AND (D.ID==C.PlanID)"
						" AND (C.DeviceRowID==a.ID) AND (B.DeviceRowID==a.ID)"
						" AND (B.SharedUserID==%lu) ORDER BY C.[Order]",
						floorID.c_str(), m_users[iUser].ID);
				else
				{
					if (!bDisplayHidden)
					{
						// Build a list of Hidden Devices
						result = m_sql.safe_query("SELECT ID FROM Plans WHERE (Name=='$Hidden Devices')");
						if (!result.empty())
						{
							std::string pID = result[0][0];
							result = m_sql.safe_query("SELECT DeviceRowID FROM DeviceToPlansMap WHERE (PlanID=='%q')  AND (DevSceneType==0)", pID.c_str());
							if (!result.empty())
							{
								for (const auto& r : result)
								{
									_HiddenDevices.insert(r[0]);
								}
							}
						}
						bAllowDeviceToBeHidden = true;
					}

					if (order.empty() || (!isAlpha))
					{
						szOrderBy = "B.[Order],A.LastUpdate DESC";
					}
					else
					{
						szOrderBy = "B.[Order],A." + order + " ASC";
					}
					// _log.Log(LOG_STATUS, "Getting all devices for user %lu", m_users[iUser].ID);
					szQuery = ("SELECT A.ID, A.DeviceID, A.Unit, A.Name, A.Used,"
						" A.Type, A.SubType, A.SignalLevel, A.BatteryLevel,"
						" A.nValue, A.sValue, A.LastUpdate, B.Favorite,"
						" A.SwitchType, A.HardwareID, A.AddjValue,"
						" A.AddjMulti, A.AddjValue2, A.AddjMulti2,"
						" A.LastLevel, A.CustomImage, A.StrParam1,"
						" A.StrParam2, A.Protected, IFNULL(C.XOffset,0),"
						" IFNULL(C.YOffset,0), IFNULL(C.PlanID,0), A.Description,"
						" A.Options, A.Color, A.Icon "
						"FROM DeviceStatus as A, SharedDevices as B "
						"LEFT OUTER JOIN DeviceToPlansMap as C  ON (C.DeviceRowID==A.ID)"
						"WHERE (B.DeviceRowID==A.ID)"
						" AND (B.SharedUserID==%lu) ORDER BY ");
					szQuery += szOrderBy;
					result = m_sql.safe_query(szQuery.c_str(), m_users[iUser].ID, order.c_str());
				}
			}

			if (result.empty())
				return;

			for (const auto& sd : result)
			{
				std::string sDeviceName("");
				uint64_t devIDX = -1;

				try
				{
					unsigned char favorite = atoi(sd[12].c_str());
					bool bIsInPlan = !planID.empty() && (planID != "0");

					// Check if we only want favorite devices
					if (!bIsInPlan)
					{
						if ((bFetchFavorites) && (!favorite))
							continue;
					}

					sDeviceName = sd[3];

					devIDX = std::stoull(sd[0]);

					if (!bDisplayHidden)
					{
						if (_HiddenDevices.find(sd[0]) != _HiddenDevices.end())
							continue;
						if (sDeviceName[0] == '$')
						{
							if (bAllowDeviceToBeHidden)
								continue;
							if (!planID.empty())
								sDeviceName = sDeviceName.substr(1);
						}
					}
					int hardwareID = atoi(sd[14].c_str());
					auto hItt = _hardwareNames.find(hardwareID);
					bool bIsHardwareDisabled = true;
					if (hItt != _hardwareNames.end())
					{
						// ignore sensors where the hardware is disabled
						if ((!bDisplayDisabled) && (!(*hItt).second.Enabled))
							continue;
						bIsHardwareDisabled = !(*hItt).second.Enabled;
					}

					unsigned int dType = atoi(sd[5].c_str());
					unsigned int dSubType = atoi(sd[6].c_str());
					unsigned int used = atoi(sd[4].c_str());
					int nValue = atoi(sd[9].c_str());
					std::string sValue = sd[10];
					std::string sLastUpdate = sd[11];
					if (sLastUpdate.size() > 19)
						sLastUpdate = sLastUpdate.substr(0, 19);

					if (iLastUpdate != 0)
					{
						time_t cLastUpdate;
						ParseSQLdatetime(cLastUpdate, tLastUpdate, sLastUpdate, tm1.tm_isdst);
						if (cLastUpdate <= iLastUpdate)
							continue;
					}

					_eSwitchType switchtype = (_eSwitchType)atoi(sd[13].c_str());
					_eMeterType metertype = (_eMeterType)switchtype;
					double AddjValue = atof(sd[15].c_str());
					double AddjMulti = atof(sd[16].c_str());
					double AddjValue2 = atof(sd[17].c_str());
					double AddjMulti2 = atof(sd[18].c_str());
					int LastLevel = atoi(sd[19].c_str());
					int CustomImage = atoi(sd[20].c_str());
					std::string strParam1 = base64_encode(sd[21]);
					std::string strParam2 = base64_encode(sd[22]);
					int iProtected = atoi(sd[23].c_str());

					std::string Description = sd[27];
					std::string sOptions = sd[28];
					std::string sColor = sd[29];
					std::map<std::string, std::string> options = m_sql.BuildDeviceOptions(sOptions);

					struct tm ntime;
					time_t checktime;
					ParseSQLdatetime(checktime, ntime, sLastUpdate, tm1.tm_isdst);
					bool bHaveTimeout = (now - checktime >= SensorTimeOut * 60);

					if (dType == pTypeTEMP_RAIN)
						continue; // dont want you for now

					if ((rused == "true") && (!used))
						continue;

					if ((rused == "false") && (used))
						continue;
					if ((!rfilter.empty()) && (rfilter != "all"))
					{
						if (rfilter == "light")
						{
							if (!
								(
									IsLightOrSwitch(dType, dSubType)
									|| (dType == pTypeEvohome)
									|| (dType == pTypeEvohomeRelay)
									|| ((dType == pTypeRego6XXValue) && (dSubType == sTypeRego6XXStatus))
									)
								)
								continue;
						}
						else if (rfilter == "temp")
						{
							if (!IsTemp(dType, dSubType))
								continue;
						}
						else if (rfilter == "weather")
						{
							if (!IsWeather(dType, dSubType))
								continue;
						}
						else if (rfilter == "utility")
						{
							if (!IsUtility(dType, dSubType))
								continue;
						}
						else if (rfilter == "wind")
						{
							if ((dType != pTypeWIND))
								continue;
						}
						else if (rfilter == "rain")
						{
							if ((dType != pTypeRAIN))
								continue;
						}
						else if (rfilter == "uv")
						{
							if ((dType != pTypeUV))
								continue;
						}
						else if (rfilter == "baro")
						{
							if ((dType != pTypeTEMP_HUM_BARO) && (dType != pTypeTEMP_BARO))
								continue;
						}
					}

					// has this device already been seen, now with different plan?
					// assume results are ordered such that same device is adjacent
					// if the idx and the Type are equal (type to prevent matching against Scene with same idx)
					std::string thisIdx = sd[0];
					const int devIdx = atoi(thisIdx.c_str());

					if ((ii > 0) && thisIdx == root["result"][ii - 1]["idx"].asString())
					{
						std::string typeOfThisOne = RFX_Type_Desc(dType, 1);
						if (typeOfThisOne == root["result"][ii - 1]["Type"].asString())
						{
							root["result"][ii - 1]["PlanIDs"].append(atoi(sd[26].c_str()));
							continue;
						}
					}

					root["result"][ii]["HardwareID"] = hardwareID;
					if (_hardwareNames.find(hardwareID) == _hardwareNames.end())
					{
						root["result"][ii]["HardwareName"] = "Unknown?";
						root["result"][ii]["HardwareTypeVal"] = 0;
						root["result"][ii]["HardwareType"] = "Unknown?";
					}
					else
					{
						root["result"][ii]["HardwareName"] = _hardwareNames[hardwareID].Name;
						root["result"][ii]["HardwareTypeVal"] = _hardwareNames[hardwareID].HardwareTypeVal;
						root["result"][ii]["HardwareType"] = _hardwareNames[hardwareID].HardwareType;
					}
					root["result"][ii]["HardwareDisabled"] = bIsHardwareDisabled;

					root["result"][ii]["idx"] = sd[0];
					root["result"][ii]["Protected"] = (iProtected != 0);

					CDomoticzHardwareBase* pHardware = m_mainworker.GetHardware(hardwareID);
					if (pHardware != nullptr)
					{
						if (pHardware->HwdType == HTYPE_SolarEdgeAPI)
						{
							int seSensorTimeOut = 60 * 24 * 60;
							bHaveTimeout = (now - checktime >= seSensorTimeOut * 60);
						}
						else if (pHardware->HwdType == HTYPE_Wunderground)
						{
							CWunderground* pWHardware = dynamic_cast<CWunderground*>(pHardware);
							std::string forecast_url = pWHardware->GetForecastURL();
							if (!forecast_url.empty())
							{
								root["result"][ii]["forecast_url"] = base64_encode(forecast_url);
							}
						}
						else if (pHardware->HwdType == HTYPE_DarkSky)
						{
							CDarkSky* pWHardware = dynamic_cast<CDarkSky*>(pHardware);
							std::string forecast_url = pWHardware->GetForecastURL();
							if (!forecast_url.empty())
							{
								root["result"][ii]["forecast_url"] = base64_encode(forecast_url);
							}
						}
						else if (pHardware->HwdType == HTYPE_VisualCrossing)
						{
							CVisualCrossing* pWHardware = dynamic_cast<CVisualCrossing*>(pHardware);
							std::string forecast_url = pWHardware->GetForecastURL();
							if (!forecast_url.empty())
							{
								root["result"][ii]["forecast_url"] = base64_encode(forecast_url);
							}
						}
						else if (pHardware->HwdType == HTYPE_AccuWeather)
						{
							CAccuWeather* pWHardware = dynamic_cast<CAccuWeather*>(pHardware);
							std::string forecast_url = pWHardware->GetForecastURL();
							if (!forecast_url.empty())
							{
								root["result"][ii]["forecast_url"] = base64_encode(forecast_url);
							}
						}
						else if (pHardware->HwdType == HTYPE_OpenWeatherMap)
						{
							COpenWeatherMap* pWHardware = dynamic_cast<COpenWeatherMap*>(pHardware);
							std::string forecast_url = pWHardware->GetForecastURL();
							if (!forecast_url.empty())
							{
								root["result"][ii]["forecast_url"] = base64_encode(forecast_url);
							}
						}
						else if (pHardware->HwdType == HTYPE_BuienRadar)
						{
							CBuienRadar* pWHardware = dynamic_cast<CBuienRadar*>(pHardware);
							std::string forecast_url = pWHardware->GetForecastURL();
							if (!forecast_url.empty())
							{
								root["result"][ii]["forecast_url"] = base64_encode(forecast_url);
							}
						}
						else if (pHardware->HwdType == HTYPE_Meteorologisk)
						{
							CMeteorologisk* pWHardware = dynamic_cast<CMeteorologisk*>(pHardware);
							std::string forecast_url = pWHardware->GetForecastURL();
							if (!forecast_url.empty())
							{
								root["result"][ii]["forecast_url"] = base64_encode(forecast_url);
							}
						}
					}

					if ((pHardware != nullptr) && (pHardware->HwdType == HTYPE_PythonPlugin))
					{
						// Device ID special formatting should not be applied to Python plugins
						root["result"][ii]["ID"] = sd[1];
					}
					else
					{
						if ((dType == pTypeTEMP) || (dType == pTypeTEMP_BARO) || (dType == pTypeTEMP_HUM) || (dType == pTypeTEMP_HUM_BARO) || (dType == pTypeBARO) ||
							(dType == pTypeHUM) || (dType == pTypeWIND) || (dType == pTypeRAIN) || (dType == pTypeUV) || (dType == pTypeCURRENT) ||
							(dType == pTypeCURRENTENERGY) || (dType == pTypeENERGY) || (dType == pTypeRFXMeter) || (dType == pTypeAirQuality) || (dType == pTypeRFXSensor) ||
							(dType == pTypeP1Power) || (dType == pTypeP1Gas))
						{
							root["result"][ii]["ID"] = is_number(sd[1]) ? std_format("%04X", (unsigned int)atoi(sd[1].c_str())) : sd[1];
						}
						else
						{
							root["result"][ii]["ID"] = sd[1];
						}
					}

					root["result"][ii]["Unit"] = atoi(sd[2].c_str());
					root["result"][ii]["Type"] = RFX_Type_Desc(dType, 1);
					root["result"][ii]["SubType"] = RFX_Type_SubType_Desc(dType, dSubType);
					root["result"][ii]["TypeImg"] = RFX_Type_Desc(dType, 2);
					root["result"][ii]["Name"] = sDeviceName;
					root["result"][ii]["Description"] = Description;
					root["result"][ii]["Used"] = used;
					root["result"][ii]["Favorite"] = favorite;

					int iSignalLevel = atoi(sd[7].c_str());
					if (iSignalLevel < 12)
						root["result"][ii]["SignalLevel"] = iSignalLevel;
					else
						root["result"][ii]["SignalLevel"] = "-";
					root["result"][ii]["BatteryLevel"] = atoi(sd[8].c_str());
					root["result"][ii]["LastUpdate"] = sLastUpdate;

					root["result"][ii]["CustomImage"] = CustomImage;

					if (!sd[30].empty())
						root["result"][ii]["Icon"] = sd[30];

					if (CustomImage != 0)
					{
						auto ittIcon = m_custom_light_icons_lookup.find(CustomImage);
						if (ittIcon != m_custom_light_icons_lookup.end())
						{
							root["result"][ii]["CustomImage"] = CustomImage;
							root["result"][ii]["Image"] = m_custom_light_icons[ittIcon->second].RootFile;
						}
						else
						{
							CustomImage = 0;
							root["result"][ii]["CustomImage"] = CustomImage;
						}
					}

					root["result"][ii]["XOffset"] = sd[24].c_str();
					root["result"][ii]["YOffset"] = sd[25].c_str();
					root["result"][ii]["PlanID"] = sd[26].c_str();
					Json::Value jsonArray;
					jsonArray.append(atoi(sd[26].c_str()));
					root["result"][ii]["PlanIDs"] = jsonArray;
					root["result"][ii]["AddjValue"] = AddjValue;
					root["result"][ii]["AddjMulti"] = AddjMulti;
					root["result"][ii]["AddjValue2"] = AddjValue2;
					root["result"][ii]["AddjMulti2"] = AddjMulti2;

					std::stringstream s_data;
					s_data << int(nValue) << ", " << sValue;
					root["result"][ii]["Data"] = s_data.str();

					root["result"][ii]["Color"] = sColor;
					root["result"][ii]["Notifications"] = (m_notifications.HasNotifications(sd[0]) == true) ? "true" : "false";
					root["result"][ii]["ShowNotifications"] = true;

					bool bHasTimers = false;

					if ((IsLightOrSwitch(dType, dSubType)
					     || ((dType == pTypeRego6XXValue) && (dSubType == sTypeRego6XXStatus)))
					    && (dType != pTypeSecurity1)
					    && (dType != pTypeSecurity2)
					    && (dType != pTypeHoneywell_AL)
					    )
					{
						// add light details
						bHasTimers = m_sql.HasTimers(sd[0]);

						bHaveTimeout = false;
#ifdef WITH_OPENZWAVE
						if (pHardware != nullptr)
						{
							if (pHardware->HwdType == HTYPE_OpenZWave)
							{
								COpenZWave* pZWave = dynamic_cast<COpenZWave*>(pHardware);
								unsigned long ID;
								std::stringstream s_strid;
								s_strid << std::hex << sd[1];
								s_strid >> ID;
								int nodeID = (ID & 0x0000FF00) >> 8;
								bHaveTimeout = pZWave->HasNodeFailed(nodeID);
							}
						}
#endif
						root["result"][ii]["HaveTimeout"] = bHaveTimeout;

						std::string lstatus;
						int llevel = 0;
						bool bHaveDimmer = false;
						bool bHaveGroupCmd = false;
						int maxDimLevel = 0;

						GetLightStatus(dType, dSubType, switchtype, nValue, sValue, lstatus, llevel, bHaveDimmer, maxDimLevel, bHaveGroupCmd);

						root["result"][ii]["Status"] = lstatus;
						root["result"][ii]["StrParam1"] = strParam1;
						root["result"][ii]["StrParam2"] = strParam2;

						if (!CustomImage)
							root["result"][ii]["Image"] = "Light";

						if (switchtype == STYPE_Dimmer)
						{
							root["result"][ii]["Level"] = LastLevel;
							int iLevel = ground((float(maxDimLevel) / 100.0F) * LastLevel);
							root["result"][ii]["LevelInt"] = iLevel;
							if ((dType == pTypeColorSwitch) || (dType == pTypeLighting5 && dSubType == sTypeTRC02) ||
								(dType == pTypeLighting5 && dSubType == sTypeTRC02_2) || (dType == pTypeGeneralSwitch && dSubType == sSwitchTypeTRC02) ||
								(dType == pTypeGeneralSwitch && dSubType == sSwitchTypeTRC02_2))
							{
								_tColor color(sColor);
								std::string jsonColor = color.toJSONString();
								root["result"][ii]["Color"] = jsonColor;
								llevel = LastLevel;
								if (lstatus == "Set Level" || lstatus == "Set Color")
								{
									sprintf(szTmp, "Set Level: %d %%", LastLevel);
									root["result"][ii]["Status"] = szTmp;
								}
							}
						}
						else
						{
							root["result"][ii]["Level"] = llevel;
							root["result"][ii]["LevelInt"] = atoi(sValue.c_str());
						}
						root["result"][ii]["HaveDimmer"] = bHaveDimmer;
						std::string DimmerType = "none";
						if (switchtype == STYPE_Dimmer)
						{
							DimmerType = "abs";
							if (_hardwareNames.find(hardwareID) != _hardwareNames.end())
							{
								// Milight V4/V5 bridges do not support absolute dimming for RGB or CW_WW lights
								if (_hardwareNames[hardwareID].HardwareTypeVal == HTYPE_LimitlessLights &&
									atoi(_hardwareNames[hardwareID].Mode2.c_str()) != CLimitLess::LBTYPE_V6 &&
									(atoi(_hardwareNames[hardwareID].Mode1.c_str()) == sTypeColor_RGB ||
										atoi(_hardwareNames[hardwareID].Mode1.c_str()) == sTypeColor_White ||
										atoi(_hardwareNames[hardwareID].Mode1.c_str()) == sTypeColor_CW_WW))
								{
									DimmerType = "rel";
								}
							}
						}
						root["result"][ii]["DimmerType"] = DimmerType;
						root["result"][ii]["MaxDimLevel"] = maxDimLevel;
						root["result"][ii]["HaveGroupCmd"] = bHaveGroupCmd;
						root["result"][ii]["SwitchType"] = Switch_Type_Desc(switchtype);
						root["result"][ii]["SwitchTypeVal"] = switchtype;
						uint64_t camIDX = m_mainworker.m_cameras.IsDevSceneInCamera(0, sd[0]);
						root["result"][ii]["UsedByCamera"] = (camIDX != 0) ? true : false;
						if (camIDX != 0)
						{
							std::stringstream scidx;
							scidx << camIDX;
							root["result"][ii]["CameraIdx"] = scidx.str();
							root["result"][ii]["CameraAspect"] = m_mainworker.m_cameras.GetCameraAspectRatio(scidx.str());
						}

						bool bIsSubDevice = false;
						std::vector<std::vector<std::string>> resultSD;
						resultSD = m_sql.safe_query("SELECT ID FROM LightSubDevices WHERE (DeviceRowID=='%q')", sd[0].c_str());
						bIsSubDevice = (!resultSD.empty());

						root["result"][ii]["IsSubDevice"] = bIsSubDevice;

						std::string openStatus = "Open";
						std::string closedStatus = "Closed";
						if (switchtype == STYPE_Doorbell)
						{
							root["result"][ii]["TypeImg"] = "doorbell";
							root["result"][ii]["Status"] = ""; //"Pressed";
						}
						else if (switchtype == STYPE_DoorContact)
						{
							if (!CustomImage)
								root["result"][ii]["Image"] = "Door";
							root["result"][ii]["TypeImg"] = "door";
							bool bIsOn = IsLightSwitchOn(lstatus);
							root["result"][ii]["InternalState"] = (bIsOn == true) ? "Open" : "Closed";
							if (bIsOn)
							{
								lstatus = "Open";
							}
							else
							{
								lstatus = "Closed";
							}
							root["result"][ii]["Status"] = lstatus;
						}
						else if (switchtype == STYPE_DoorLock)
						{
							if (!CustomImage)
								root["result"][ii]["Image"] = "Door";
							root["result"][ii]["TypeImg"] = "door";
							bool bIsOn = IsLightSwitchOn(lstatus);
							root["result"][ii]["InternalState"] = (bIsOn == true) ? "Locked" : "Unlocked";
							if (bIsOn)
							{
								lstatus = "Locked";
							}
							else
							{
								lstatus = "Unlocked";
							}
							root["result"][ii]["Status"] = lstatus;
						}
						else if (switchtype == STYPE_DoorLockInverted)
						{
							if (!CustomImage)
								root["result"][ii]["Image"] = "Door";
							root["result"][ii]["TypeImg"] = "door";
							bool bIsOn = IsLightSwitchOn(lstatus);
							root["result"][ii]["InternalState"] = (bIsOn == true) ? "Unlocked" : "Locked";
							if (bIsOn)
							{
								lstatus = "Unlocked";
							}
							else
							{
								lstatus = "Locked";
							}
							root["result"][ii]["Status"] = lstatus;
						}
						else if (switchtype == STYPE_PushOn)
						{
							if (!CustomImage)
								root["result"][ii]["Image"] = "Push";
							root["result"][ii]["TypeImg"] = "push";
							root["result"][ii]["Status"] = "";
							root["result"][ii]["InternalState"] = (IsLightSwitchOn(lstatus) == true) ? "On" : "Off";
						}
						else if (switchtype == STYPE_PushOff)
						{
							if (!CustomImage)
								root["result"][ii]["Image"] = "Push";
							root["result"][ii]["TypeImg"] = "push";
							root["result"][ii]["Status"] = "";
							root["result"][ii]["TypeImg"] = "pushoff";
						}
						else if (switchtype == STYPE_X10Siren)
							root["result"][ii]["TypeImg"] = "siren";
						else if (switchtype == STYPE_SMOKEDETECTOR)
						{
							root["result"][ii]["TypeImg"] = "smoke";
							root["result"][ii]["SwitchTypeVal"] = STYPE_SMOKEDETECTOR;
							root["result"][ii]["SwitchType"] = Switch_Type_Desc(STYPE_SMOKEDETECTOR);
						}
						else if (switchtype == STYPE_Contact)
						{
							if (!CustomImage)
								root["result"][ii]["Image"] = "Contact";
							root["result"][ii]["TypeImg"] = "contact";
							bool bIsOn = IsLightSwitchOn(lstatus);
							if (bIsOn)
							{
								lstatus = "Open";
							}
							else
							{
								lstatus = "Closed";
							}
							root["result"][ii]["Status"] = lstatus;
						}
						else if (switchtype == STYPE_Media)
						{
							if ((pHardware != nullptr) && (pHardware->HwdType == HTYPE_LogitechMediaServer))
								root["result"][ii]["TypeImg"] = "LogitechMediaServer";
							else
								root["result"][ii]["TypeImg"] = "Media";
							root["result"][ii]["Status"] = Media_Player_States((_eMediaStatus)nValue);
							lstatus = sValue;
						}
						else if (
							(switchtype == STYPE_Blinds)
							|| (switchtype == STYPE_BlindsWithStop)
							|| (switchtype == STYPE_BlindsPercentage)
							|| (switchtype == STYPE_BlindsPercentageWithStop)
							|| (switchtype == STYPE_VenetianBlindsUS)
							|| (switchtype == STYPE_VenetianBlindsEU)
							)
						{
							root["result"][ii]["Image"] = "blinds";
							root["result"][ii]["TypeImg"] = "blinds";

							if (lstatus == "Close inline relay")
							{
								lstatus = "Close";
							}
							else if (lstatus == "Open inline relay")
							{
								lstatus = "Open";
							}
							else if (lstatus == "Stop inline relay")
							{
								lstatus = "Stop";
							}

							bool bReverseState = false;
							bool bReversePosition = false;

							auto itt = options.find("ReverseState");
							if (itt != options.end())
								bReverseState = (itt->second == "true");
							itt = options.find("ReversePosition");
							if (itt != options.end())
								bReversePosition = (itt->second == "true");

							if (bReversePosition)
							{
								LastLevel = 100 - LastLevel;
								if (lstatus.find("Set Level") == 0)
									lstatus = std_format("Set Level: %d %%", LastLevel);
							}

							if (bReverseState)
							{
								if (lstatus == "Open")
									lstatus = "Close";
								else if (lstatus == "Close")
									lstatus = "Open";
							}


							if (lstatus == "Close")
							{
								lstatus = closedStatus;
							}
							else if (lstatus == "Open")
							{
								lstatus = openStatus;
							}
							else if (lstatus == "Stop")
							{
								lstatus = "Stopped";
							}
							root["result"][ii]["Status"] = lstatus;

							root["result"][ii]["Level"] = LastLevel;
							int iLevel = ground((float(maxDimLevel) / 100.0F) * LastLevel);
							root["result"][ii]["LevelInt"] = iLevel;

							root["result"][ii]["ReverseState"] = bReverseState;
							root["result"][ii]["ReversePosition"] = bReversePosition;
						}
						else if (switchtype == STYPE_Dimmer)
						{
							root["result"][ii]["TypeImg"] = "Dimmer";
						}
						else if (switchtype == STYPE_Motion)
						{
							root["result"][ii]["TypeImg"] = "motion";
						}
						else if (switchtype == STYPE_Selector)
						{
							std::string selectorStyle = options["SelectorStyle"];
							std::string levelOffHidden = options["LevelOffHidden"];
							std::string levelNames = options["LevelNames"];
							std::string levelActions = options["LevelActions"];
							if (selectorStyle.empty())
							{
								selectorStyle = "0"; // default is 'button set'
							}
							if (levelOffHidden.empty())
							{
								levelOffHidden = "false"; // default is 'not hidden'
							}
							if (levelNames.empty())
							{
								levelNames = "Off"; // default is Off only
							}
							root["result"][ii]["TypeImg"] = "Light";
							root["result"][ii]["SelectorStyle"] = atoi(selectorStyle.c_str());
							root["result"][ii]["LevelOffHidden"] = (levelOffHidden == "true");
							root["result"][ii]["LevelNames"] = base64_encode(levelNames);
							root["result"][ii]["LevelActions"] = base64_encode(levelActions);

							std::vector<std::string> strarray;
							StringSplit(levelNames, "|", strarray);
							const size_t isLevel = llevel / 10;
							if (isLevel < strarray.size())
							{
								lstatus = strarray.at(isLevel);
							}
							else
							{
								lstatus = "Invalid?";
							}
						}
						if ((switchtype == STYPE_Contact) || (switchtype == STYPE_DoorContact))
							root["result"][ii]["ShowStatusText"] = (options.count("ShowStatusText") && options.at("ShowStatusText") == "0") ? "0" : "1";
						root["result"][ii]["Data"] = lstatus;
					}
					else if (dType == pTypeSecurity1)
					{
						std::string lstatus;
						int llevel = 0;
						bool bHaveDimmer = false;
						bool bHaveGroupCmd = false;
						int maxDimLevel = 0;

						GetLightStatus(dType, dSubType, switchtype, nValue, sValue, lstatus, llevel, bHaveDimmer, maxDimLevel, bHaveGroupCmd);

						root["result"][ii]["Status"] = lstatus;
						root["result"][ii]["HaveDimmer"] = bHaveDimmer;
						root["result"][ii]["MaxDimLevel"] = maxDimLevel;
						root["result"][ii]["HaveGroupCmd"] = bHaveGroupCmd;
						root["result"][ii]["SwitchType"] = "Security";
						root["result"][ii]["SwitchTypeVal"] = switchtype; // was 0?;
						root["result"][ii]["TypeImg"] = "security";
						root["result"][ii]["StrParam1"] = strParam1;
						root["result"][ii]["StrParam2"] = strParam2;
						root["result"][ii]["Protected"] = (iProtected != 0);

						if ((dSubType == sTypeKD101) || (dSubType == sTypeSA30) || (dSubType == sTypeRM174RF) || (switchtype == STYPE_SMOKEDETECTOR))
						{
							root["result"][ii]["SwitchTypeVal"] = STYPE_SMOKEDETECTOR;
							root["result"][ii]["TypeImg"] = "smoke";
							root["result"][ii]["SwitchType"] = Switch_Type_Desc(STYPE_SMOKEDETECTOR);
						}
						root["result"][ii]["Data"] = lstatus;
						root["result"][ii]["HaveTimeout"] = false;
					}
					else if (dType == pTypeSecurity2)
					{
						std::string lstatus;
						int llevel = 0;
						bool bHaveDimmer = false;
						bool bHaveGroupCmd = false;
						int maxDimLevel = 0;

						GetLightStatus(dType, dSubType, switchtype, nValue, sValue, lstatus, llevel, bHaveDimmer, maxDimLevel, bHaveGroupCmd);

						root["result"][ii]["Status"] = lstatus;
						root["result"][ii]["HaveDimmer"] = bHaveDimmer;
						root["result"][ii]["MaxDimLevel"] = maxDimLevel;
						root["result"][ii]["HaveGroupCmd"] = bHaveGroupCmd;
						root["result"][ii]["SwitchType"] = "Security";
						root["result"][ii]["SwitchTypeVal"] = switchtype; // was 0?;
						root["result"][ii]["TypeImg"] = "security";
						root["result"][ii]["StrParam1"] = strParam1;
						root["result"][ii]["StrParam2"] = strParam2;
						root["result"][ii]["Protected"] = (iProtected != 0);
						root["result"][ii]["Data"] = lstatus;
						root["result"][ii]["HaveTimeout"] = false;
					}
					else if (dType == pTypeEvohome || dType == pTypeEvohomeRelay)
					{
						std::string lstatus;
						int llevel = 0;
						bool bHaveDimmer = false;
						bool bHaveGroupCmd = false;
						int maxDimLevel = 0;

						GetLightStatus(dType, dSubType, switchtype, nValue, sValue, lstatus, llevel, bHaveDimmer, maxDimLevel, bHaveGroupCmd);

						root["result"][ii]["Status"] = lstatus;
						root["result"][ii]["HaveDimmer"] = bHaveDimmer;
						root["result"][ii]["MaxDimLevel"] = maxDimLevel;
						root["result"][ii]["HaveGroupCmd"] = bHaveGroupCmd;
						root["result"][ii]["SwitchType"] = "evohome";
						root["result"][ii]["SwitchTypeVal"] = switchtype; // was 0?;
						root["result"][ii]["TypeImg"] = "override_mini";
						root["result"][ii]["StrParam1"] = strParam1;
						root["result"][ii]["StrParam2"] = strParam2;
						root["result"][ii]["Protected"] = (iProtected != 0);

						root["result"][ii]["Data"] = lstatus;
						root["result"][ii]["HaveTimeout"] = false;

						if (dType == pTypeEvohomeRelay)
						{
							root["result"][ii]["SwitchType"] = "TPI";
							root["result"][ii]["Level"] = llevel;
							root["result"][ii]["LevelInt"] = atoi(sValue.c_str());
							if (root["result"][ii]["Unit"].asInt() > 100)
								root["result"][ii]["Protected"] = true;

							sprintf(szData, "%s: %d", lstatus.c_str(), atoi(sValue.c_str()));
							root["result"][ii]["Data"] = szData;
						}
					}
					else if ((dType == pTypeEvohomeZone) || (dType == pTypeEvohomeWater))
					{
						root["result"][ii]["HaveTimeout"] = bHaveTimeout;
						root["result"][ii]["TypeImg"] = "override_mini";

						std::vector<std::string> strarray;
						StringSplit(sValue, ";", strarray);
						if (strarray.size() >= 3)
						{
							int i = 0;
							double tempCelcius = atof(strarray[i++].c_str());
							double temp = ConvertTemperature(tempCelcius, tempsign);
							double tempSetPoint;
							root["result"][ii]["Temp"] = temp;
							if (dType == pTypeEvohomeWater && (strarray[i] == "Off" || strarray[i] == "On"))
							{
								root["result"][ii]["State"] = strarray[i++];
							}
							else
							{
								tempCelcius = atof(strarray[i++].c_str());
								tempSetPoint = ConvertTemperature(tempCelcius, tempsign);
								root["result"][ii]["SetPoint"] = tempSetPoint;
							}

							std::string strstatus = strarray[i++];
							root["result"][ii]["Status"] = strstatus;

							if ((dType == pTypeEvohomeZone || dType == pTypeEvohomeWater) && strarray.size() >= 4)
							{
								root["result"][ii]["Until"] = strarray[i++];
							}
							if (dType == pTypeEvohomeZone)
							{
								if (tempCelcius == 325.1)
									sprintf(szTmp, "Off");
								else
									sprintf(szTmp, "%.1f %c", tempSetPoint, tempsign);
								if (strarray.size() >= 4)
									sprintf(szData, "%.1f %c, (%s), %s until %s", temp, tempsign, szTmp, strstatus.c_str(), strarray[3].c_str());
								else
									sprintf(szData, "%.1f %c, (%s), %s", temp, tempsign, szTmp, strstatus.c_str());
							}
							else if (strarray.size() >= 4)
								sprintf(szData, "%.1f %c, %s, %s until %s", temp, tempsign, strarray[1].c_str(), strstatus.c_str(), strarray[3].c_str());
							else
								sprintf(szData, "%.1f %c, %s, %s", temp, tempsign, strarray[1].c_str(), strstatus.c_str());
							root["result"][ii]["Data"] = szData;
							root["result"][ii]["HaveTimeout"] = bHaveTimeout;
						}
					}
					else if (dType == pTypeThermostat6)
					{
						bHasTimers = m_sql.HasTimers(sd[0]);
						root["result"][ii]["HaveTimeout"] = bHaveTimeout;
						root["result"][ii]["TypeImg"] = "override_mini";

						std::string value_step = options["ValueStep"];
						std::string value_min = options["ValueMin"];
						std::string value_max = options["ValueMax"];
						std::string value_unit = options["ValueUnit"];

						double valuestep = (!value_step.empty()) ? atof(value_step.c_str()) : 0.5;
						double valuemin = (!value_min.empty()) ? atof(value_min.c_str()) : -200.0;
						double valuemax = (!value_max.empty()) ? atof(value_max.c_str()) : 200.0;

						if (
							(value_unit.empty())
							|| (value_unit == "°C")
							|| (value_unit == "°F")
							|| (value_unit == "C")
							|| (value_unit == "F")
							)
						{
							if (tempsign == 'C')
								value_unit = "°C";
							else
								value_unit = "°F";
						}

						root["result"][ii]["step"] = valuestep;
						root["result"][ii]["min"] = valuemin;
						root["result"][ii]["max"] = valuemax;
						root["result"][ii]["vunit"] = value_unit;
						root["result"][ii]["HaveSetPoint"] = true;
						root["result"][ii]["HaveTimeout"] = bHaveTimeout;

						std::vector<std::string> strarray;
						StringSplit(sValue, ";", strarray);
						if (strarray.size() >= 2)
						{
							double tempCelcius = atof(strarray[0].c_str());
							double temp = ConvertTemperature(tempCelcius, tempsign);
							double tempSetPointCelcius = atof(strarray[1].c_str());
							double tempSetPoint = ConvertTemperature(tempSetPointCelcius, tempsign);
							root["result"][ii]["Temp"] = temp;
							root["result"][ii]["SetPoint"] = tempSetPoint;

							_tTrendCalculator::_eTendencyType tstate = _tTrendCalculator::_eTendencyType::TENDENCY_UNKNOWN;
							uint64_t tID = ((uint64_t)(hardwareID & 0x7FFFFFFF) << 32) | (devIdx & 0x7FFFFFFF);
							if (m_mainworker.m_trend_calculator.find(tID) != m_mainworker.m_trend_calculator.end())
							{
								tstate = m_mainworker.m_trend_calculator[tID].m_state;
							}
							root["result"][ii]["trend"] = (int)tstate;

							if (dSubType == sTypeThermostat6TempHum && strarray.size() >= 4)
							{
								int humidity = atoi(strarray[2].c_str());
								root["result"][ii]["Humidity"] = humidity;
								root["result"][ii]["HumidityStatus"] = RFX_Humidity_Status_Desc(atoi(strarray[3].c_str()));

								// Calculate dew point
								double dewpoint = ConvertTemperature(CalculateDewPoint(temp, humidity), tempsign);
								root["result"][ii]["DewPoint"] = dewpoint;
								sprintf(szData, "%.1f %c (%.1f %c) / %d%%", temp, tempsign, tempSetPoint, tempsign, humidity);
							}
							else if (dSubType == sTypeThermostat6TempBaro && strarray.size() >= 3)
							{
								// The forecast is optional: udevice stores temp;setpoint;baro
								float barometer = static_cast<float>(atof(strarray[2].c_str()));
								root["result"][ii]["Barometer"] = barometer;
								if (strarray.size() >= 4)
								{
									int forecast = atoi(strarray[3].c_str());
									root["result"][ii]["Forecast"] = forecast;
									root["result"][ii]["ForecastStr"] = RFX_WSForecast_Desc(forecast);
								}
								sprintf(szData, "%.1f %c (%.1f %c), %.1f hPa", temp, tempsign, tempSetPoint, tempsign, barometer);
							}
							else if (dSubType == sTypeThermostat6TempHumBaro && strarray.size() >= 5)
							{
								int humidity = atoi(strarray[2].c_str());
								root["result"][ii]["Humidity"] = humidity;
								root["result"][ii]["HumidityStatus"] = RFX_Humidity_Status_Desc(atoi(strarray[3].c_str()));

								// Calculate dew point
								double dewpoint = ConvertTemperature(CalculateDewPoint(temp, humidity), tempsign);
								root["result"][ii]["DewPoint"] = dewpoint;

								// The forecast is optional: udevice stores temp;setpoint;hum;hum_status;baro
								float barometer = static_cast<float>(atof(strarray[4].c_str()));
								root["result"][ii]["Barometer"] = barometer;
								if (strarray.size() >= 6)
								{
									int forecast = atoi(strarray[5].c_str());
									root["result"][ii]["Forecast"] = forecast;
									root["result"][ii]["ForecastStr"] = RFX_WSForecast_Desc(forecast);
								}
								sprintf(szData, "%.1f %c (%.1f %c), %d%%, %.1f hPa", temp, tempsign, tempSetPoint, tempsign, humidity, barometer);
							}
							else
							{
								sprintf(szData, "%.1f %c (%.1f %c)", temp, tempsign, tempSetPoint, tempsign);
							}
							root["result"][ii]["Data"] = szData;
						}
					}
					else if ((dType == pTypeTEMP) || (dType == pTypeRego6XXTemp))
					{
						double tvalue = ConvertTemperature(atof(sValue.c_str()), tempsign);
						root["result"][ii]["Temp"] = tvalue;
						sprintf(szData, "%.1f %c", tvalue, tempsign);
						root["result"][ii]["Data"] = szData;
						root["result"][ii]["HaveTimeout"] = bHaveTimeout;

						_tTrendCalculator::_eTendencyType tstate = _tTrendCalculator::_eTendencyType::TENDENCY_UNKNOWN;
						uint64_t tID = ((uint64_t)(hardwareID & 0x7FFFFFFF) << 32) | (devIdx & 0x7FFFFFFF);
						if (m_mainworker.m_trend_calculator.find(tID) != m_mainworker.m_trend_calculator.end())
						{
							tstate = m_mainworker.m_trend_calculator[tID].m_state;
						}
						root["result"][ii]["trend"] = (int)tstate;
					}
					else if (dType == pTypeThermostat1)
					{
						std::vector<std::string> strarray;
						StringSplit(sValue, ";", strarray);
						if (strarray.size() == 4)
						{
							double tvalue = ConvertTemperature(atof(strarray[0].c_str()), tempsign);
							root["result"][ii]["Temp"] = tvalue;
							sprintf(szData, "%.1f %c", tvalue, tempsign);
							root["result"][ii]["Data"] = szData;
							root["result"][ii]["HaveTimeout"] = bHaveTimeout;
						}
					}
					else if ((dType == pTypeRFXSensor) && (dSubType == sTypeRFXSensorTemp))
					{
						double tvalue = ConvertTemperature(atof(sValue.c_str()), tempsign);
						root["result"][ii]["Temp"] = tvalue;
						sprintf(szData, "%.1f %c", tvalue, tempsign);
						root["result"][ii]["Data"] = szData;
						root["result"][ii]["TypeImg"] = "temperature";
						root["result"][ii]["HaveTimeout"] = bHaveTimeout;
						_tTrendCalculator::_eTendencyType tstate = _tTrendCalculator::_eTendencyType::TENDENCY_UNKNOWN;
						uint64_t tID = ((uint64_t)(hardwareID & 0x7FFFFFFF) << 32) | (devIdx & 0x7FFFFFFF);
						if (m_mainworker.m_trend_calculator.find(tID) != m_mainworker.m_trend_calculator.end())
						{
							tstate = m_mainworker.m_trend_calculator[tID].m_state;
						}
						root["result"][ii]["trend"] = (int)tstate;
					}
					else if (dType == pTypeHUM)
					{
						root["result"][ii]["Humidity"] = nValue;
						root["result"][ii]["HumidityStatus"] = RFX_Humidity_Status_Desc(atoi(sValue.c_str()));
						sprintf(szData, "Humidity %d %%", nValue);
						root["result"][ii]["Data"] = szData;
						root["result"][ii]["HaveTimeout"] = bHaveTimeout;
					}
					else if (dType == pTypeTEMP_HUM)
					{
						std::vector<std::string> strarray;
						StringSplit(sValue, ";", strarray);
						if (strarray.size() == 3)
						{
							double tempCelcius = atof(strarray[0].c_str());
							double temp = ConvertTemperature(tempCelcius, tempsign);
							double humidity = atoi(strarray[1].c_str());

							root["result"][ii]["Temp"] = temp;
							root["result"][ii]["Humidity"] = humidity;
							root["result"][ii]["HumidityStatus"] = RFX_Humidity_Status_Desc(atoi(strarray[2].c_str()));
							sprintf(szData, "%.1f %c, %d %%", temp, tempsign, atoi(strarray[1].c_str()));
							root["result"][ii]["Data"] = szData;
							root["result"][ii]["HaveTimeout"] = bHaveTimeout;

							// Calculate dew point

							sprintf(szTmp, "%.2f", ConvertTemperature(CalculateDewPoint(tempCelcius, ground(humidity)), tempsign));
							root["result"][ii]["DewPoint"] = szTmp;

							_tTrendCalculator::_eTendencyType tstate = _tTrendCalculator::_eTendencyType::TENDENCY_UNKNOWN;
							uint64_t tID = ((uint64_t)(hardwareID & 0x7FFFFFFF) << 32) | (devIdx & 0x7FFFFFFF);
							if (m_mainworker.m_trend_calculator.find(tID) != m_mainworker.m_trend_calculator.end())
							{
								tstate = m_mainworker.m_trend_calculator[tID].m_state;
							}
							root["result"][ii]["trend"] = (int)tstate;
						}
					}
					else if (dType == pTypeTEMP_HUM_BARO)
					{
						std::vector<std::string> strarray;
						StringSplit(sValue, ";", strarray);
						if (strarray.size() == 5)
						{
							double tempCelcius = atof(strarray[0].c_str());
							double temp = ConvertTemperature(tempCelcius, tempsign);
							double humidity = atof(strarray[1].c_str());

							root["result"][ii]["Temp"] = temp;
							root["result"][ii]["Humidity"] = humidity;
							root["result"][ii]["HumidityStatus"] = RFX_Humidity_Status_Desc(atoi(strarray[2].c_str()));
							root["result"][ii]["Forecast"] = atoi(strarray[4].c_str());

							sprintf(szTmp, "%.2f", ConvertTemperature(CalculateDewPoint(tempCelcius, ground(humidity)), tempsign));
							root["result"][ii]["DewPoint"] = szTmp;

							if (dSubType == sTypeTHBFloat)
							{
								root["result"][ii]["Barometer"] = atof(strarray[3].c_str());
								root["result"][ii]["ForecastStr"] = RFX_WSForecast_Desc(atoi(strarray[4].c_str()));
							}
							else
							{
								root["result"][ii]["Barometer"] = atoi(strarray[3].c_str());
								root["result"][ii]["ForecastStr"] = RFX_Forecast_Desc(atoi(strarray[4].c_str()));
							}
							if (dSubType == sTypeTHBFloat)
							{
								sprintf(szData, "%.1f %c, %d %%, %.1f hPa", temp, tempsign, atoi(strarray[1].c_str()), atof(strarray[3].c_str()));
							}
							else
							{
								sprintf(szData, "%.1f %c, %d %%, %d hPa", temp, tempsign, atoi(strarray[1].c_str()), atoi(strarray[3].c_str()));
							}
							root["result"][ii]["Data"] = szData;
							root["result"][ii]["HaveTimeout"] = bHaveTimeout;

							_tTrendCalculator::_eTendencyType tstate = _tTrendCalculator::_eTendencyType::TENDENCY_UNKNOWN;
							uint64_t tID = ((uint64_t)(hardwareID & 0x7FFFFFFF) << 32) | (devIdx & 0x7FFFFFFF);
							if (m_mainworker.m_trend_calculator.find(tID) != m_mainworker.m_trend_calculator.end())
							{
								tstate = m_mainworker.m_trend_calculator[tID].m_state;
							}
							root["result"][ii]["trend"] = (int)tstate;
						}
					}
					else if (dType == pTypeTEMP_BARO)
					{
						std::vector<std::string> strarray;
						StringSplit(sValue, ";", strarray);
						if (strarray.size() >= 3)
						{
							double tvalue = ConvertTemperature(atof(strarray[0].c_str()), tempsign);
							root["result"][ii]["Temp"] = tvalue;
							int forecast = atoi(strarray[2].c_str());
							root["result"][ii]["Forecast"] = forecast;
							root["result"][ii]["ForecastStr"] = BMP_Forecast_Desc(forecast);
							root["result"][ii]["Barometer"] = atof(strarray[1].c_str());

							sprintf(szData, "%.1f %c, %.1f hPa", tvalue, tempsign, atof(strarray[1].c_str()));
							root["result"][ii]["Data"] = szData;
							root["result"][ii]["HaveTimeout"] = bHaveTimeout;

							_tTrendCalculator::_eTendencyType tstate = _tTrendCalculator::_eTendencyType::TENDENCY_UNKNOWN;
							uint64_t tID = ((uint64_t)(hardwareID & 0x7FFFFFFF) << 32) | (devIdx & 0x7FFFFFFF);
							if (m_mainworker.m_trend_calculator.find(tID) != m_mainworker.m_trend_calculator.end())
							{
								tstate = m_mainworker.m_trend_calculator[tID].m_state;
							}
							root["result"][ii]["trend"] = (int)tstate;
						}
					}
					else if (dType == pTypeUV)
					{
						std::vector<std::string> strarray;
						StringSplit(sValue, ";", strarray);
						if (strarray.size() == 2)
						{
							float UVI = static_cast<float>(atof(strarray[0].c_str()));
							root["result"][ii]["UVI"] = strarray[0];
							if (dSubType == sTypeUV3)
							{
								double tvalue = ConvertTemperature(atof(strarray[1].c_str()), tempsign);

								root["result"][ii]["Temp"] = tvalue;
								sprintf(szData, "%.1f UVI, %.1f&deg; %c", UVI, tvalue, tempsign);

								_tTrendCalculator::_eTendencyType tstate = _tTrendCalculator::_eTendencyType::TENDENCY_UNKNOWN;
								uint64_t tID = ((uint64_t)(hardwareID & 0x7FFFFFFF) << 32) | (devIdx & 0x7FFFFFFF);
								if (m_mainworker.m_trend_calculator.find(tID) != m_mainworker.m_trend_calculator.end())
								{
									tstate = m_mainworker.m_trend_calculator[tID].m_state;
								}
								root["result"][ii]["trend"] = (int)tstate;
							}
							else
							{
								sprintf(szData, "%.1f UVI", UVI);
							}
							root["result"][ii]["Data"] = szData;
							root["result"][ii]["HaveTimeout"] = bHaveTimeout;
						}
					}
					else if (dType == pTypeWIND)
					{
						std::vector<std::string> strarray;
						StringSplit(sValue, ";", strarray);
						if (strarray.size() == 6)
						{
							root["result"][ii]["Direction"] = atof(strarray[0].c_str());
							root["result"][ii]["DirectionStr"] = strarray[1];

							if (dSubType != sTypeWIND5)
							{
								int intSpeed = atoi(strarray[2].c_str());
								if (m_sql.m_windunit != WINDUNIT_Beaufort)
								{
									sprintf(szTmp, "%.1f", float(intSpeed) * m_sql.m_windscale);
								}
								else
								{
									float windms = float(intSpeed) * 0.1F;
									sprintf(szTmp, "%d", MStoBeaufort(windms));
								}
								root["result"][ii]["Speed"] = szTmp;
							}

							// if (dSubType!=sTypeWIND6) //problem in RFXCOM firmware? gust=speed?
							{
								int intGust = atoi(strarray[3].c_str());
								if (m_sql.m_windunit != WINDUNIT_Beaufort)
								{
									sprintf(szTmp, "%.1f", float(intGust) * m_sql.m_windscale);
								}
								else
								{
									float gustms = float(intGust) * 0.1F;
									sprintf(szTmp, "%d", MStoBeaufort(gustms));
								}
								root["result"][ii]["Gust"] = szTmp;
							}
							if ((dSubType == sTypeWIND4) || (dSubType == sTypeWINDNoTemp))
							{
								if (dSubType == sTypeWIND4)
								{
									double tvalue = ConvertTemperature(atof(strarray[4].c_str()), tempsign);
									root["result"][ii]["Temp"] = tvalue;
								}
								double tvalue = ConvertTemperature(atof(strarray[5].c_str()), tempsign);
								root["result"][ii]["Chill"] = tvalue;

								_tTrendCalculator::_eTendencyType tstate = _tTrendCalculator::_eTendencyType::TENDENCY_UNKNOWN;
								uint64_t tID = ((uint64_t)(hardwareID & 0x7FFFFFFF) << 32) | (devIdx & 0x7FFFFFFF);
								if (m_mainworker.m_trend_calculator.find(tID) != m_mainworker.m_trend_calculator.end())
								{
									tstate = m_mainworker.m_trend_calculator[tID].m_state;
								}
								root["result"][ii]["trend"] = (int)tstate;
							}
							root["result"][ii]["Data"] = sValue;
							root["result"][ii]["HaveTimeout"] = bHaveTimeout;
						}
					}
					else if (dType == pTypeRAIN)
					{
						std::vector<std::string> strarray;
						StringSplit(sValue, ";", strarray);
						if (strarray.size() == 2)
						{
							// get lowest value of today, and max rate
							time_t now = mytime(nullptr);
							struct tm ltime;
							localtime_r(&now, &ltime);
							char szDate[40];
							sprintf(szDate, "%04d-%02d-%02d", ltime.tm_year + 1900, ltime.tm_mon + 1, ltime.tm_mday);

							std::vector<std::vector<std::string>> result2;

							if (dSubType == sTypeRAINWU || dSubType == sTypeRAINByRate)
							{
								result2 = m_sql.safe_query("SELECT Total, Rate FROM Rain WHERE (DeviceRowID='%q' AND Date>='%q') ORDER BY ROWID DESC LIMIT 1",
									sd[0].c_str(), szDate);
							}
							else
							{
								result2 = m_sql.safe_query("SELECT MIN(Total), MAX(Total) FROM Rain WHERE (DeviceRowID='%q' AND Date>='%q')", sd[0].c_str(), szDate);
							}

							if (!result2.empty())
							{
								double total_real = 0;
								float rate = 0;
								std::vector<std::string> sd2 = result2[0];

								if (dSubType == sTypeRAINWU || dSubType == sTypeRAINByRate)
								{
									total_real = atof(sd2[0].c_str());
								}
								else
								{
									double total_min = atof(sd2[0].c_str());
									double total_max = atof(strarray[1].c_str());
									total_real = std::max(0.0, total_max - total_min);
								}

								total_real *= AddjMulti;
								if (dSubType == sTypeRAINByRate)
								{
									rate = static_cast<float>(atof(sd2[1].c_str()) / 10000.0F);
								}
								else
								{
									rate = (static_cast<float>(atof(strarray[0].c_str())) / 100.0F) * float(AddjMulti);
								}

								sprintf(szTmp, "%.1f", total_real);
								root["result"][ii]["Rain"] = szTmp;
								sprintf(szTmp, "%g", rate);
								root["result"][ii]["RainRate"] = szTmp;
								root["result"][ii]["Data"] = sValue;
								root["result"][ii]["HaveTimeout"] = bHaveTimeout;
							}
							else
							{
								root["result"][ii]["Rain"] = "0";
								root["result"][ii]["RainRate"] = "0";
								root["result"][ii]["Data"] = "0";
								root["result"][ii]["HaveTimeout"] = bHaveTimeout;
							}
						}
					}
					else if (dType == pTypeRFXMeter)
					{
						std::string ValueQuantity = options["ValueQuantity"];
						std::string ValueUnits = options["ValueUnits"];
						float divider = m_sql.GetCounterDivider(int(metertype), int(dType), float(AddjValue2));

						if (ValueQuantity.empty())
						{
							ValueQuantity = "Custom";
						}

						// get value of today
						time_t now = mytime(nullptr);
						struct tm ltime;
						localtime_r(&now, &ltime);
						char szDate[40];
						sprintf(szDate, "%04d-%02d-%02d", ltime.tm_year + 1900, ltime.tm_mon + 1, ltime.tm_mday);

						std::vector<std::vector<std::string>> result2;
						strcpy(szTmp, "0");
						result2 = m_sql.safe_query("SELECT Value FROM Meter WHERE (DeviceRowID='%q' AND Date>='%q') ORDER BY Date LIMIT 1", sd[0].c_str(), szDate);
						if (!result2.empty())
						{
							// A malformed stored value or sValue must not drop the whole device from the list (it could
							// then only be recovered through the API); log it and show 0 for today instead. Validate with
							// the same conversion the computation uses, so a value is_number() accepts but std::stoll
							// rejects (for example " ", "-", "." or an out-of-range number) does not throw and drop it.
							bool bValidToday = !result2[0][0].empty() && is_number(result2[0][0]) && is_number(sValue);
							if (bValidToday)
							{
								try
								{
									(void)std::stoll(result2[0][0]);
									(void)std::stoll(sValue);
								}
								catch (const std::exception&)
								{
									bValidToday = false;
								}
							}
							if (!bValidToday)
							{
								_log.Log(LOG_ERROR, "Invalid Number sValue: '%s' for device idx: '%s'", sValue.c_str(), sd[0].c_str());
								result2.clear();
							}
						}
						if (!result2.empty())
						{
							std::vector<std::string> sd2 = result2[0];
							int64_t total_first = std::stoll(sd2[0]);
							int64_t total_last = std::stoll(sValue);
							int64_t total_real = total_last - total_first;

							sprintf(szTmp, "%" PRId64, total_real);

							double musage = 0.0F;
							switch (metertype)
							{
							case MTYPE_ENERGY:
							case MTYPE_ENERGY_GENERATED:
								musage = double(total_real) / divider;
								sprintf(szTmp, "%.3f kWh", musage);
								break;
							case MTYPE_GAS:
								musage = double(total_real) / divider;
								sprintf(szTmp, "%.3f m3", musage);
								break;
							case MTYPE_WATER:
								musage = double(total_real) / (divider / 1000.0F);
								sprintf(szTmp, "%d Liter", ground(musage));
								break;
							case MTYPE_COUNTER:
								musage = double(total_real) / divider;
								sprintf(szTmp, "%.10g", musage);
								if (!ValueUnits.empty())
								{
									strcat(szTmp, " ");
									strcat(szTmp, ValueUnits.c_str());
								}
								break;
							default:
								strcpy(szTmp, "?");
								break;
							}
						}
						else
						{
							switch (metertype)
							{
							case MTYPE_ENERGY:
							case MTYPE_ENERGY_GENERATED:
								sprintf(szTmp, "%.3f kWh", 0.0F);
								break;
							case MTYPE_GAS:
								sprintf(szTmp, "%.3f m3", 0.0F);
								break;
							case MTYPE_WATER:
								sprintf(szTmp, "0 Liter");
								break;
							default:
								strcpy(szTmp, "0");
								break;
							}
						}
						root["result"][ii]["CounterToday"] = szTmp;

						root["result"][ii]["SwitchTypeVal"] = metertype;
						root["result"][ii]["HaveTimeout"] = bHaveTimeout;
						root["result"][ii]["ValueQuantity"] = ValueQuantity;
						root["result"][ii]["ValueUnits"] = ValueUnits;
						root["result"][ii]["Divider"] = divider;

						double meteroffset = AddjValue;

						double dvalue = static_cast<double>(atof(sValue.c_str()));

						switch (metertype)
						{
						case MTYPE_ENERGY:
						case MTYPE_ENERGY_GENERATED:
							sprintf(szTmp, "%.3f kWh", meteroffset + (dvalue / divider));
							root["result"][ii]["Data"] = szTmp;
							root["result"][ii]["Counter"] = szTmp;
							break;
						case MTYPE_GAS:
							sprintf(szTmp, "%.3f m3", meteroffset + (dvalue / divider));
							root["result"][ii]["Data"] = szTmp;
							root["result"][ii]["Counter"] = szTmp;
							break;
						case MTYPE_WATER:
							sprintf(szTmp, "%.3f m3", meteroffset + (dvalue / divider));
							root["result"][ii]["Data"] = szTmp;
							root["result"][ii]["Counter"] = szTmp;
							break;
						case MTYPE_COUNTER:
							sprintf(szTmp, "%.10g", meteroffset + (dvalue / divider));
							if (!ValueUnits.empty())
							{
								strcat(szTmp, " ");
								strcat(szTmp, ValueUnits.c_str());
							}
							root["result"][ii]["Data"] = szTmp;
							root["result"][ii]["Counter"] = szTmp;
							break;
						default:
							root["result"][ii]["Data"] = "?";
							root["result"][ii]["Counter"] = "?";
							break;
						}
					}
					else if (dType == pTypeYouLess)
					{
						std::string ValueQuantity = options["ValueQuantity"];
						std::string ValueUnits = options["ValueUnits"];
						if (ValueQuantity.empty())
						{
							ValueQuantity = "Custom";
						}

						double musage = 0;
						double divider = m_sql.GetCounterDivider(int(metertype), int(dType), float(AddjValue2));

						// get value of today
						time_t now = mytime(nullptr);
						struct tm ltime;
						localtime_r(&now, &ltime);
						char szDate[40];
						sprintf(szDate, "%04d-%02d-%02d", ltime.tm_year + 1900, ltime.tm_mon + 1, ltime.tm_mday);

						std::vector<std::vector<std::string>> result2;
						strcpy(szTmp, "0");
						result2 = m_sql.safe_query("SELECT MIN(Value), MAX(Value) FROM Meter WHERE (DeviceRowID='%q' AND Date>='%q')", sd[0].c_str(), szDate);
						if (!result2.empty())
						{
							std::vector<std::string> sd2 = result2[0];

							uint64_t total_min = std::stoull(sd2[0]);
							uint64_t total_max = std::stoull(sd2[1]);
							uint64_t total_real = total_max - total_min;

							sprintf(szTmp, "%" PRIu64, total_real);

							musage = 0;
							switch (metertype)
							{
							case MTYPE_ENERGY:
							case MTYPE_ENERGY_GENERATED:
								musage = double(total_real) / divider;
								sprintf(szTmp, "%.3f kWh", musage);
								break;
							case MTYPE_GAS:
								musage = double(total_real) / divider;
								sprintf(szTmp, "%.3f m3", musage);
								break;
							case MTYPE_WATER:
								musage = double(total_real) / divider * 1000.0;
								sprintf(szTmp, "%d Liter", ground(musage));
								break;
							case MTYPE_COUNTER:
								sprintf(szTmp, "%.10g", double(total_real) / divider);
								if (!ValueUnits.empty())
								{
									strcat(szTmp, " ");
									strcat(szTmp, ValueUnits.c_str());
								}
								break;
							default:
								strcpy(szTmp, "0");
								break;
							}
						}
						else
						{
							switch (metertype)
							{
							case MTYPE_ENERGY:
							case MTYPE_ENERGY_GENERATED:
								sprintf(szTmp, "%.3f kWh", 0.0F);
								break;
							case MTYPE_GAS:
								sprintf(szTmp, "%.3f m3", 0.0F);
								break;
							case MTYPE_WATER:
								sprintf(szTmp, "0 Liter");
								break;
							default:
								strcpy(szTmp, "0");
								break;
							}
						}
						root["result"][ii]["CounterToday"] = szTmp;

						std::vector<std::string> splitresults;
						StringSplit(sValue, ";", splitresults);
						if (splitresults.size() < 2)
							continue;

						uint64_t total_actual = std::stoull(splitresults[0]);
						musage = 0;
						switch (metertype)
						{
						case MTYPE_ENERGY:
						case MTYPE_ENERGY_GENERATED:
							musage = double(total_actual) / divider;
							sprintf(szTmp, "%.03f", musage);
							break;
						case MTYPE_GAS:
							musage = double(total_actual) / divider;
							sprintf(szTmp, "%.03f", musage);
							break;
						case MTYPE_WATER:
							musage = double(total_actual) / divider * 1000.0;
							sprintf(szTmp, "%d", ground(musage));
							break;
						case MTYPE_COUNTER:
							sprintf(szTmp, "%.10g", double(total_actual) / divider);
							break;
						default:
							strcpy(szTmp, "0");
							break;
						}
						root["result"][ii]["Counter"] = szTmp;

						root["result"][ii]["SwitchTypeVal"] = metertype;

						uint64_t acounter = std::stoull(sValue);
						musage = 0;
						switch (metertype)
						{
						case MTYPE_ENERGY:
						case MTYPE_ENERGY_GENERATED:
							musage = double(acounter) / divider;
							sprintf(szTmp, "%.3f kWh %s Watt", musage, splitresults[1].c_str());
							break;
						case MTYPE_GAS:
							musage = double(acounter) / divider;
							sprintf(szTmp, "%.3f m3", musage);
							break;
						case MTYPE_WATER:
							musage = double(acounter) / divider * 1000.0;
							sprintf(szTmp, "%d Liter", ground(musage));
							break;
						case MTYPE_COUNTER:
							sprintf(szTmp, "%.10g", double(acounter) / divider);
							if (!ValueUnits.empty())
							{
								strcat(szTmp, " ");
								strcat(szTmp, ValueUnits.c_str());
							}
							break;
						default:
							strcpy(szTmp, "0");
							break;
						}
						root["result"][ii]["Data"] = szTmp;
						root["result"][ii]["ValueQuantity"] = ValueQuantity;
						root["result"][ii]["ValueUnits"] = ValueUnits;
						root["result"][ii]["Divider"] = divider;

						switch (metertype)
						{
						case MTYPE_ENERGY:
						case MTYPE_ENERGY_GENERATED:
							sprintf(szTmp, "%s Watt", splitresults[1].c_str());
							break;
						case MTYPE_GAS:
							sprintf(szTmp, "%s m3", splitresults[1].c_str());
							break;
						case MTYPE_WATER:
							sprintf(szTmp, "%s Liter", splitresults[1].c_str());
							break;
						case MTYPE_COUNTER:
							sprintf(szTmp, "%s", splitresults[1].c_str());
							break;
						default:
							strcpy(szTmp, "0");
							break;
						}

						root["result"][ii]["Usage"] = szTmp;
						root["result"][ii]["HaveTimeout"] = bHaveTimeout;
					}
					else if (dType == pTypeP1Power)
					{
						std::vector<std::string> splitresults;
						StringSplit(sValue, ";", splitresults);
						if (splitresults.size() != 6)
						{
							root["result"][ii]["SwitchTypeVal"] = MTYPE_ENERGY;
							root["result"][ii]["Counter"] = "0";
							root["result"][ii]["CounterDeliv"] = "0";
							root["result"][ii]["Usage"] = "Invalid";
							root["result"][ii]["UsageDeliv"] = "Invalid";
							root["result"][ii]["Data"] = "Invalid!: " + sValue;
							root["result"][ii]["HaveTimeout"] = true;
							root["result"][ii]["CounterToday"] = "Invalid";
							root["result"][ii]["CounterDelivToday"] = "Invalid";
						}
						else
						{
							float EnergyDivider = 1000.0F;
							int tValue;
							if (m_sql.GetPreferencesVar("MeterDividerEnergy", tValue))
							{
								EnergyDivider = float(tValue);
							}

							int64_t powerusage1 = std::stoll(splitresults[0]);
							int64_t powerusage2 = std::stoll(splitresults[1]);
							int64_t powerdeliv1 = std::stoll(splitresults[2]);
							int64_t powerdeliv2 = std::stoll(splitresults[3]);
							int64_t usagecurrent = std::stoll(splitresults[4]);
							int64_t delivcurrent = std::stoll(splitresults[5]);

							powerdeliv1 = (powerdeliv1 < 10) ? 0 : powerdeliv1;
							powerdeliv2 = (powerdeliv2 < 10) ? 0 : powerdeliv2;

							int64_t powerusage = powerusage1 + powerusage2;
							int64_t powerdeliv = powerdeliv1 + powerdeliv2;
							if (powerdeliv < 2)
								powerdeliv = 0;

							double musage = 0;

							root["result"][ii]["SwitchTypeVal"] = MTYPE_ENERGY;
							musage = double(powerusage) / EnergyDivider;
							sprintf(szTmp, "%.03f", musage);
							root["result"][ii]["Counter"] = szTmp;
							musage = double(powerdeliv) / EnergyDivider;
							sprintf(szTmp, "%.03f", musage);
							root["result"][ii]["CounterDeliv"] = szTmp;

							if (bHaveTimeout)
							{
								usagecurrent = 0;
								delivcurrent = 0;
							}
							sprintf(szTmp, "%" PRId64 " Watt", usagecurrent);
							root["result"][ii]["Usage"] = szTmp;
							sprintf(szTmp, "%" PRId64 " Watt", delivcurrent);
							root["result"][ii]["UsageDeliv"] = szTmp;
							root["result"][ii]["Data"] = sValue;
							root["result"][ii]["HaveTimeout"] = bHaveTimeout;

							// get value of today
							time_t now = mytime(nullptr);
							struct tm ltime;
							localtime_r(&now, &ltime);
							char szDate[40];
							sprintf(szDate, "%04d-%02d-%02d", ltime.tm_year + 1900, ltime.tm_mon + 1, ltime.tm_mday);
							char szDateEndofToday[40];
							strcpy(szDateEndofToday, szDate);
							strcat(szDateEndofToday, " 23:59:59");

							std::vector<std::vector<std::string>> result2;
							strcpy(szTmp, "0");
							result2 = m_sql.safe_query("SELECT MIN(Value1), MIN(Value2), MIN(Value5), MIN(Value6) FROM MultiMeter WHERE (DeviceRowID='%q' AND Date>='%q')",
								sd[0].c_str(), szDate);
							if (!result2.empty())
							{
								std::vector<std::string> sd2 = result2[0];

								int64_t total_min_usage_1 = std::stoll(sd2[0]);
								int64_t total_min_deliv_1 = std::stoll(sd2[1]);
								int64_t total_min_usage_2 = std::stoll(sd2[2]);
								int64_t total_min_deliv_2 = std::stoll(sd2[3]);
								int64_t total_real_usage, total_real_deliv;

								total_min_deliv_1 = (total_min_deliv_1 < 10) ? 0 : total_min_deliv_1;
								total_min_deliv_2 = (total_min_deliv_2 < 10) ? 0 : total_min_deliv_2;

								total_real_usage = powerusage - (total_min_usage_1 + total_min_usage_2);
								total_real_deliv = powerdeliv - (total_min_deliv_1 + total_min_deliv_2);

								if (total_real_deliv < 2)
									total_real_deliv = 0;

								musage = double(total_real_usage) / EnergyDivider;
								sprintf(szTmp, "%.3f kWh", musage);
								root["result"][ii]["CounterToday"] = szTmp;
								musage = double(total_real_deliv) / EnergyDivider;
								sprintf(szTmp, "%.3f kWh", musage);
								root["result"][ii]["CounterDelivToday"] = szTmp;
							}
							else
							{
								sprintf(szTmp, "%.3f kWh", 0.0F);
								root["result"][ii]["CounterToday"] = szTmp;
								root["result"][ii]["CounterDelivToday"] = szTmp;
							}
						}
					}
					else if (dType == pTypeP1Gas)
					{
						root["result"][ii]["SwitchTypeVal"] = MTYPE_GAS;

						// get lowest value of today
						time_t now = mytime(nullptr);
						struct tm ltime;
						localtime_r(&now, &ltime);
						char szDate[40];
						sprintf(szDate, "%04d-%02d-%02d", ltime.tm_year + 1900, ltime.tm_mon + 1, ltime.tm_mday);

						std::vector<std::vector<std::string>> result2;

						float divider = m_sql.GetCounterDivider(int(metertype), int(dType), float(AddjValue2));

						strcpy(szTmp, "0");
						result2 = m_sql.safe_query("SELECT MIN(Value) FROM Meter WHERE (DeviceRowID='%q' AND Date>='%q')", sd[0].c_str(), szDate);
						if (!result2.empty())
						{
							std::vector<std::string> sd2 = result2[0];

							uint64_t total_min_gas = std::stoull(sd2[0]);
							uint64_t gasactual;
							try
							{
								gasactual = std::stoull(sValue);
							}
							catch (std::invalid_argument e)
							{
								_log.Log(LOG_ERROR, "Gas - invalid value: '%s'", sValue.c_str());
								continue;
							}
							uint64_t total_real_gas = gasactual - total_min_gas;

							double musage = double(gasactual) / divider;
							sprintf(szTmp, "%.03f", musage);
							root["result"][ii]["Counter"] = szTmp;
							musage = double(total_real_gas) / divider;
							sprintf(szTmp, "%.03f m3", musage);
							root["result"][ii]["CounterToday"] = szTmp;
							root["result"][ii]["HaveTimeout"] = bHaveTimeout;
							sprintf(szTmp, "%.03f", atof(sValue.c_str()) / divider);
							root["result"][ii]["Data"] = szTmp;
							root["result"][ii]["vunit"] = "m3";
						}
						else
						{
							sprintf(szTmp, "%.03f", atof(sValue.c_str()) / divider);
							root["result"][ii]["Counter"] = szTmp;
							root["result"][ii]["Data"] = szTmp;
							sprintf(szTmp, "%.03f m3", 0.0F);
							root["result"][ii]["CounterToday"] = szTmp;
							root["result"][ii]["HaveTimeout"] = bHaveTimeout;
							root["result"][ii]["vunit"] = "m3";
						}
					}
					else if (dType == pTypeCURRENT)
					{
						std::vector<std::string> strarray;
						StringSplit(sValue, ";", strarray);
						if (strarray.size() == 3)
						{
							// CM113
							int displaytype = 0;
							int voltage = 230;
							m_sql.GetPreferencesVar("CM113DisplayType", displaytype);
							m_sql.GetPreferencesVar("ElectricVoltage", voltage);

							double val1 = atof(strarray[0].c_str());
							double val2 = atof(strarray[1].c_str());
							double val3 = atof(strarray[2].c_str());

							if (displaytype == 0)
							{
								if ((val2 == 0) && (val3 == 0))
									sprintf(szData, "%.1f A", val1);
								else
									sprintf(szData, "%.1f A, %.1f A, %.1f A", val1, val2, val3);
							}
							else
							{
								if ((val2 == 0) && (val3 == 0))
									sprintf(szData, "%d Watt", int(val1 * voltage));
								else
									sprintf(szData, "%d Watt, %d Watt, %d Watt", int(val1 * voltage), int(val2 * voltage), int(val3 * voltage));
							}
							root["result"][ii]["Data"] = szData;
							root["result"][ii]["displaytype"] = displaytype;
							root["result"][ii]["HaveTimeout"] = bHaveTimeout;
						}
					}
					else if (dType == pTypeCURRENTENERGY)
					{
						std::vector<std::string> strarray;
						StringSplit(sValue, ";", strarray);
						if (strarray.size() == 4)
						{
							// CM180i
							int displaytype = 0;
							int voltage = 230;
							m_sql.GetPreferencesVar("CM113DisplayType", displaytype);
							m_sql.GetPreferencesVar("ElectricVoltage", voltage);

							double total = atof(strarray[3].c_str());
							if (displaytype == 0)
							{
								sprintf(szData, "%.1f A, %.1f A, %.1f A", atof(strarray[0].c_str()), atof(strarray[1].c_str()), atof(strarray[2].c_str()));
							}
							else
							{
								sprintf(szData, "%d Watt, %d Watt, %d Watt", int(atof(strarray[0].c_str()) * voltage), int(atof(strarray[1].c_str()) * voltage),
									int(atof(strarray[2].c_str()) * voltage));
							}
							if (total > 0)
							{
								sprintf(szTmp, ", Total: %.3f kWh", total / 1000.0F);
								strcat(szData, szTmp);
							}
							root["result"][ii]["Data"] = szData;
							root["result"][ii]["displaytype"] = displaytype;
							root["result"][ii]["HaveTimeout"] = bHaveTimeout;
						}
					}
					else if (((dType == pTypeENERGY) || (dType == pTypePOWER)) || ((dType == pTypeGeneral) && (dSubType == sTypeKwh)))
					{
						std::vector<std::string> strarray;
						StringSplit(sValue, ";", strarray);
						if (strarray.size() == 2)
						{
							double total = atof(strarray[1].c_str()) / 1000;

							time_t now = mytime(nullptr);
							struct tm ltime;
							localtime_r(&now, &ltime);
							char szDate[40];
							sprintf(szDate, "%04d-%02d-%02d", ltime.tm_year + 1900, ltime.tm_mon + 1, ltime.tm_mday);

							std::vector<std::vector<std::string>> result2;
							strcpy(szTmp, "0");
							// get the first value of the day instead of the minimum value, because counter can also decrease
							// result2 = m_sql.safe_query("SELECT MIN(Value) FROM Meter WHERE (DeviceRowID='%q' AND Date>='%q')",
							result2 = m_sql.safe_query("SELECT Value FROM Meter WHERE (DeviceRowID='%q' AND Date>='%q') ORDER BY Date LIMIT 1", sd[0].c_str(), szDate);
							if (!result2.empty())
							{
								// The current total above is always Wh -> kWh, and the Meter table holds the same Wh
								// (x100 for ENERGY and POWER), so the start of the day is scaled the same way. The
								// RFXMeter/counter divider of the settings does not apply to these devices.
								const double divider = ((dType == pTypeENERGY) || (dType == pTypePOWER)) ? 100000.0 : 1000.0;

								std::vector<std::string> sd2 = result2[0];
								double minimum = atof(sd2[0].c_str()) / divider;

								sprintf(szData, "%.3f kWh", total);
								root["result"][ii]["Data"] = szData;
								if ((dType == pTypeENERGY) || (dType == pTypePOWER))
								{
									sprintf(szData, "%ld Watt", atol(strarray[0].c_str()));
								}
								else
								{
									sprintf(szData, "%g Watt", atof(strarray[0].c_str()));
								}
								root["result"][ii]["Usage"] = szData;
								root["result"][ii]["HaveTimeout"] = bHaveTimeout;
								sprintf(szTmp, "%.3f kWh", total - minimum);
								root["result"][ii]["CounterToday"] = szTmp;
							}
							else
							{
								sprintf(szData, "%.3f kWh", total);
								root["result"][ii]["Data"] = szData;
								if ((dType == pTypeENERGY) || (dType == pTypePOWER))
								{
									sprintf(szData, "%ld Watt", atol(strarray[0].c_str()));
								}
								else
								{
									sprintf(szData, "%g Watt", atof(strarray[0].c_str()));
								}
								root["result"][ii]["Usage"] = szData;
								root["result"][ii]["HaveTimeout"] = bHaveTimeout;
								sprintf(szTmp, "%d kWh", 0);
								root["result"][ii]["CounterToday"] = szTmp;
							}
						}
						root["result"][ii]["TypeImg"] = "current";
						root["result"][ii]["SwitchTypeVal"] = switchtype;		    // MTYPE_ENERGY
						root["result"][ii]["EnergyMeterMode"] = options["EnergyMeterMode"]; // for alternate Energy Reading
						root["result"][ii]["DisableAnomalyDetection"] = (options["DisableAnomalyDetection"] == "1") ? 1 : 0;
					}
					else if (dType == pTypeAirQuality)
					{
						if (bHaveTimeout)
							nValue = 0;
						sprintf(szTmp, "%d ppm", nValue);
						root["result"][ii]["Data"] = szTmp;
						root["result"][ii]["HaveTimeout"] = bHaveTimeout;
						int airquality = nValue;
						if (airquality < 700)
							root["result"][ii]["Quality"] = "Excellent";
						else if (airquality < 900)
							root["result"][ii]["Quality"] = "Good";
						else if (airquality < 1100)
							root["result"][ii]["Quality"] = "Fair";
						else if (airquality < 1600)
							root["result"][ii]["Quality"] = "Mediocre";
						else
							root["result"][ii]["Quality"] = "Bad";
					}
					else if (dType == pTypeSetpoint)
					{
						if (dSubType == sTypeSetpoint)
						{
							bHasTimers = m_sql.HasTimers(sd[0]);

							std::string value_step = options["ValueStep"];
							std::string value_min = options["ValueMin"];
							std::string value_max = options["ValueMax"];
							std::string value_unit = options["ValueUnit"];

							double valuestep = (!value_step.empty()) ? atof(value_step.c_str()) : 0.5;
							double valuemin = (!value_min.empty()) ? atof(value_min.c_str()) : -200.0;
							double valuemax = (!value_max.empty()) ? atof(value_max.c_str()) : 200.0;

							double value = atof(sValue.c_str());

							if (
								(value_unit.empty())
								|| (value_unit == "°C")
								|| (value_unit == "°F")
								|| (value_unit == "C")
								|| (value_unit == "F")
								)
							{
								if (tempsign == 'C')
									value_unit = "°C";
								else
									value_unit = "°F";

								double tempCelcius = value;
								double temp = ConvertTemperature(tempCelcius, tempsign);

								sprintf(szTmp, "%.1f", temp);
							}
							else
								sprintf(szTmp, "%g", value);

							root["result"][ii]["Data"] = szTmp;
							root["result"][ii]["SetPoint"] = szTmp;
							root["result"][ii]["HaveTimeout"] = false;
							root["result"][ii]["step"] = valuestep;
							root["result"][ii]["min"] = valuemin;
							root["result"][ii]["max"] = valuemax;
							root["result"][ii]["vunit"] = value_unit;
							root["result"][ii]["HaveSetPoint"] = true;
							root["result"][ii]["TypeImg"] = "override_mini";
						}
					}
					else if (dType == pTypeRadiator1)
					{
						if (dSubType == sTypeSmartwares)
						{
							bHasTimers = m_sql.HasTimers(sd[0]);

							double tempCelcius = atof(sValue.c_str());
							double temp = ConvertTemperature(tempCelcius, tempsign);

							sprintf(szTmp, "%.1f", temp);
							root["result"][ii]["Data"] = szTmp;
							root["result"][ii]["SetPoint"] = szTmp;
							root["result"][ii]["HaveTimeout"] = false; // this device does not provide feedback, so no timeout!
							root["result"][ii]["TypeImg"] = "override_mini";
						}
					}
					else if (dType == pTypeGeneral)
					{
						if (dSubType == sTypeVisibility)
						{
							float vis = static_cast<float>(atof(sValue.c_str()));
							if (metertype == 0)
							{
								// km
								sprintf(szTmp, "%.1f km", vis);
							}
							else
							{
								// miles
								sprintf(szTmp, "%.1f mi", vis * 0.6214F);
							}
							root["result"][ii]["Data"] = szTmp;
							root["result"][ii]["Visibility"] = atof(sValue.c_str());
							root["result"][ii]["HaveTimeout"] = bHaveTimeout;
							root["result"][ii]["TypeImg"] = "visibility";
							root["result"][ii]["SwitchTypeVal"] = metertype;
						}
						else if (dSubType == sTypeDistance)
						{
							float vis = static_cast<float>(atof(sValue.c_str()));
							if (metertype == 0)
							{
								// Metric
								sprintf(szTmp, "%.1f cm", vis);
							}
							else
							{
								// Imperial
								sprintf(szTmp, "%.1f in", vis * 0.3937007874015748F);
							}
							root["result"][ii]["Data"] = szTmp;
							root["result"][ii]["HaveTimeout"] = bHaveTimeout;
							root["result"][ii]["TypeImg"] = "visibility";
							root["result"][ii]["SwitchTypeVal"] = metertype;
						}
						else if (dSubType == sTypeSolarRadiation)
						{
							float radiation = static_cast<float>(atof(sValue.c_str()));
							sprintf(szTmp, "%.1f Watt/m2", radiation);
							root["result"][ii]["Data"] = szTmp;
							root["result"][ii]["Radiation"] = atof(sValue.c_str());
							root["result"][ii]["HaveTimeout"] = bHaveTimeout;
							root["result"][ii]["TypeImg"] = "radiation";
							root["result"][ii]["SwitchTypeVal"] = metertype;
						}
						else if (dSubType == sTypeSoilMoisture)
						{
							sprintf(szTmp, "%d cb", nValue);
							root["result"][ii]["Data"] = szTmp;
							root["result"][ii]["Desc"] = Get_Moisture_Desc(nValue);
							root["result"][ii]["TypeImg"] = "moisture";
							root["result"][ii]["HaveTimeout"] = bHaveTimeout;
							root["result"][ii]["SwitchTypeVal"] = metertype;
						}
						else if (dSubType == sTypeLeafWetness)
						{
							sprintf(szTmp, "%d", nValue);
							root["result"][ii]["Data"] = szTmp;
							root["result"][ii]["TypeImg"] = "leaf";
							root["result"][ii]["HaveTimeout"] = bHaveTimeout;
							root["result"][ii]["SwitchTypeVal"] = metertype;
						}
						else if (dSubType == sTypeSystemTemp)
						{
							double tvalue = ConvertTemperature(atof(sValue.c_str()), tempsign);
							root["result"][ii]["Temp"] = tvalue;
							sprintf(szData, "%.1f %c", tvalue, tempsign);
							root["result"][ii]["Data"] = szData;
							root["result"][ii]["HaveTimeout"] = bHaveTimeout;
							if (!CustomImage)
								root["result"][ii]["Image"] = "Computer";
							root["result"][ii]["TypeImg"] = "temperature";
							root["result"][ii]["Type"] = "temperature";
							_tTrendCalculator::_eTendencyType tstate = _tTrendCalculator::_eTendencyType::TENDENCY_UNKNOWN;
							uint64_t tID = ((uint64_t)(hardwareID & 0x7FFFFFFF) << 32) | (devIdx & 0x7FFFFFFF);
							if (m_mainworker.m_trend_calculator.find(tID) != m_mainworker.m_trend_calculator.end())
							{
								tstate = m_mainworker.m_trend_calculator[tID].m_state;
							}
							root["result"][ii]["trend"] = (int)tstate;
						}
						else if (dSubType == sTypePercentage)
						{
							sprintf(szData, "%g%%", atof(sValue.c_str()));
							root["result"][ii]["Data"] = szData;
							root["result"][ii]["HaveTimeout"] = bHaveTimeout;
							root["result"][ii]["TypeImg"] = "hardware";
						}
						else if (dSubType == sTypeWaterflow)
						{
							sprintf(szData, "%g l/min", atof(sValue.c_str()));
							root["result"][ii]["Data"] = szData;
							root["result"][ii]["HaveTimeout"] = bHaveTimeout;
							if (!CustomImage)
								root["result"][ii]["Image"] = "Moisture";
							root["result"][ii]["TypeImg"] = "moisture";
						}
						else if (dSubType == sTypeCustom)
						{
							std::string szAxesLabel;
							int SensorType = 1;
							std::vector<std::string> sResults;
							StringSplit(sOptions, ";", sResults);

							if (sResults.size() == 2)
							{
								SensorType = atoi(sResults[0].c_str());
								szAxesLabel = sResults[1];
							}
							sprintf(szData, "%g %s", atof(sValue.c_str()), szAxesLabel.c_str());
							root["result"][ii]["Data"] = szData;
							root["result"][ii]["SensorType"] = SensorType;
							root["result"][ii]["SensorUnit"] = szAxesLabel;
							root["result"][ii]["HaveTimeout"] = bHaveTimeout;

							if (!CustomImage)
								root["result"][ii]["Image"] = "Custom";
							root["result"][ii]["TypeImg"] = "Custom";
						}
						else if (dSubType == sTypeFan)
						{
							sprintf(szData, "%d RPM", atoi(sValue.c_str()));
							root["result"][ii]["Data"] = szData;
							root["result"][ii]["HaveTimeout"] = bHaveTimeout;
							if (!CustomImage)
								root["result"][ii]["Image"] = "Fan";
							root["result"][ii]["TypeImg"] = "Fan";
						}
						else if (dSubType == sTypeSoundLevel)
						{
							sprintf(szData, "%d dB", atoi(sValue.c_str()));
							root["result"][ii]["Data"] = szData;
							root["result"][ii]["TypeImg"] = "Speaker";
							root["result"][ii]["HaveTimeout"] = bHaveTimeout;
						}
						else if (dSubType == sTypeVoltage)
						{
							sprintf(szData, "%g V", atof(sValue.c_str()));
							root["result"][ii]["Data"] = szData;
							root["result"][ii]["TypeImg"] = "current";
							root["result"][ii]["HaveTimeout"] = bHaveTimeout;
							root["result"][ii]["Voltage"] = atof(sValue.c_str());
						}
						else if (dSubType == sTypeCurrent)
						{
							sprintf(szData, "%g A", atof(sValue.c_str()));
							root["result"][ii]["Data"] = szData;
							root["result"][ii]["TypeImg"] = "current";
							root["result"][ii]["HaveTimeout"] = bHaveTimeout;
							root["result"][ii]["Current"] = atof(sValue.c_str());
						}
						else if (dSubType == sTypeTextStatus)
						{
							root["result"][ii]["Data"] = sValue;
							root["result"][ii]["TypeImg"] = "text";
							root["result"][ii]["HaveTimeout"] = false;
							root["result"][ii]["ShowNotifications"] = false;
							root["result"][ii]["ShowIcon"] = (options.count("ShowIcon") && options.at("ShowIcon") == "0") ? "0" : "1";
						}
						else if (dSubType == sTypeAlert)
						{
							if (nValue > 4)
								nValue = 4;
							sprintf(szData, "Level: %d", nValue);
							root["result"][ii]["Data"] = szData;
							if (!sValue.empty())
								root["result"][ii]["Data"] = sValue;
							else
								root["result"][ii]["Data"] = Get_Alert_Desc(nValue);
							root["result"][ii]["TypeImg"] = "Alert";
							root["result"][ii]["Level"] = nValue;
							root["result"][ii]["HaveTimeout"] = false;
						}
						else if (dSubType == sTypePressure)
						{
							sprintf(szData, "%.1f Bar", atof(sValue.c_str()));
							root["result"][ii]["Data"] = szData;
							root["result"][ii]["TypeImg"] = "gauge";
							root["result"][ii]["HaveTimeout"] = bHaveTimeout;
							root["result"][ii]["Pressure"] = atof(sValue.c_str());
						}
						else if (dSubType == sTypeBaro)
						{
							std::vector<std::string> tstrarray;
							StringSplit(sValue, ";", tstrarray);
							if (tstrarray.empty())
								continue;
							sprintf(szData, "%g hPa", atof(tstrarray[0].c_str()));
							root["result"][ii]["Data"] = szData;
							root["result"][ii]["TypeImg"] = "gauge";
							root["result"][ii]["HaveTimeout"] = bHaveTimeout;
							if (tstrarray.size() > 1)
							{
								root["result"][ii]["Barometer"] = atof(tstrarray[0].c_str());
								int forecast = atoi(tstrarray[1].c_str());
								root["result"][ii]["Forecast"] = forecast;
								root["result"][ii]["ForecastStr"] = BMP_Forecast_Desc(forecast);
							}
						}
#ifdef WITH_OPENZWAVE
						else if (dSubType == sTypeZWaveThermostatMode)
						{
							strcpy(szData, "");
							root["result"][ii]["Mode"] = nValue;
							root["result"][ii]["TypeImg"] = "mode";
							root["result"][ii]["HaveTimeout"] = bHaveTimeout;
							std::string modes;
							// Add supported modes
							if (pHardware)
							{
								if (pHardware->HwdType == HTYPE_OpenZWave)
								{
									COpenZWave* pZWave = dynamic_cast<COpenZWave*>(pHardware);
									unsigned long ID;
									std::stringstream s_strid;
									s_strid << std::hex << sd[1];
									s_strid >> ID;
									std::vector<std::string> vmodes = pZWave->GetSupportedThermostatModes(ID);
									int smode = 0;
									char szTmp[200];
									for (const auto& mode : vmodes)
									{
										// Value supported
										sprintf(szTmp, "%d;%s;", smode, mode.c_str());
										modes += szTmp;
										smode++;
									}

									if (!vmodes.empty())
									{
										if (nValue < (int)vmodes.size())
										{
											sprintf(szData, "%s", vmodes[nValue].c_str());
										}
									}
								}
							}
							root["result"][ii]["Data"] = szData;
							root["result"][ii]["Modes"] = modes;
						}
						else if (dSubType == sTypeZWaveThermostatFanMode)
						{
							sprintf(szData, "%s", ZWave_Thermostat_Fan_Modes[nValue]);
							root["result"][ii]["Data"] = szData;
							root["result"][ii]["Mode"] = nValue;
							root["result"][ii]["TypeImg"] = "mode";
							root["result"][ii]["HaveTimeout"] = bHaveTimeout;
							// Add supported modes (add all for now)
							bool bAddedSupportedModes = false;
							std::string modes;
							// Add supported modes
							if (pHardware)
							{
								if (pHardware->HwdType == HTYPE_OpenZWave)
								{
									COpenZWave* pZWave = dynamic_cast<COpenZWave*>(pHardware);
									unsigned long ID;
									std::stringstream s_strid;
									s_strid << std::hex << sd[1];
									s_strid >> ID;
									modes = pZWave->GetSupportedThermostatFanModes(ID);
									bAddedSupportedModes = !modes.empty();
								}
							}
							if (!bAddedSupportedModes)
							{
								int smode = 0;
								while (ZWave_Thermostat_Fan_Modes[smode] != nullptr)
								{
									sprintf(szTmp, "%d;%s;", smode, ZWave_Thermostat_Fan_Modes[smode]);
									modes += szTmp;
									smode++;
								}
							}
							root["result"][ii]["Modes"] = modes;
						}
						else if (dSubType == sTypeZWaveThermostatOperatingState)
						{
							strcpy(szData, "");
							root["result"][ii]["State"] = nValue;
							root["result"][ii]["TypeImg"] = "Fan";
							root["result"][ii]["HaveTimeout"] = bHaveTimeout;
							if (nValue == 1)
							{
								sprintf(szData, "%s", "Cooling");
							}
							else if (nValue == 2)
							{
								sprintf(szData, "%s", "Heating");
							}
							else
							{
								sprintf(szData, "%s", "Idle");
							}
							root["result"][ii]["Data"] = szData;
						}
						else if (dSubType == sTypeZWaveAlarm)
						{
							sprintf(szData, "Event: 0x%02X (%d)", nValue, nValue);
							root["result"][ii]["Data"] = szData;
							root["result"][ii]["TypeImg"] = "Alert";
							root["result"][ii]["Level"] = nValue;
							root["result"][ii]["HaveTimeout"] = false;
						}
#endif
						else if (dSubType == sTypeCounterIncremental)
						{
							std::string ValueQuantity = options["ValueQuantity"];
							std::string ValueUnits = options["ValueUnits"];
							if (ValueQuantity.empty())
							{
								ValueQuantity = "Custom";
							}

							double divider = m_sql.GetCounterDivider(int(metertype), int(dType), float(AddjValue2));

							// get value of today
							time_t now = mytime(nullptr);
							struct tm ltime;
							localtime_r(&now, &ltime);
							char szDate[40];
							sprintf(szDate, "%04d-%02d-%02d", ltime.tm_year + 1900, ltime.tm_mon + 1, ltime.tm_mday);

							std::vector<std::vector<std::string>> result2;
							strcpy(szTmp, "0.000");
							result2 = m_sql.safe_query("SELECT Value FROM Meter WHERE (DeviceRowID='%q' AND Date>='%q') ORDER BY Date LIMIT 1", sd[0].c_str(), szDate);
							if (!result2.empty())
							{
								// A malformed stored value or sValue must not drop the whole device from the list (it
								// could then only be recovered through the API); log it and show 0 for today instead.
								// Validate with the same conversion the computation uses, so a value is_number()
								// accepts but std::stoll rejects (for example " ", "-", "." or an out-of-range number)
								// does not throw and drop it.
								bool bValidToday = !result2[0][0].empty() && is_number(result2[0][0]) && is_number(sValue);
								if (bValidToday)
								{
									try
									{
										(void)std::stoll(result2[0][0]);
										(void)std::stoll(sValue);
									}
									catch (const std::exception&)
									{
										bValidToday = false;
									}
								}
								if (!bValidToday)
								{
									_log.Log(LOG_ERROR, "Invalid Number sValue: '%s' for device idx: '%s'", sValue.c_str(), sd[0].c_str());
									result2.clear();
								}
							}
							if (!result2.empty())
							{
								std::vector<std::string> sd2 = result2[0];
								int64_t total_first = std::stoll(sd2[0]);
								int64_t total_last = std::stoll(sValue);
								int64_t total_real = total_last - total_first;

								double musage = 0;
								switch (metertype)
								{
								case MTYPE_ENERGY:
								case MTYPE_ENERGY_GENERATED:
									musage = double(total_real) / divider;
									sprintf(szTmp, "%.3f kWh", musage);
									break;
								case MTYPE_GAS:
									musage = double(total_real) / divider;
									sprintf(szTmp, "%.3f m3", musage);
									break;
								case MTYPE_WATER:
									musage = double(total_real) / divider * 1000.0;
									sprintf(szTmp, "%d Liter", ground(musage));
									break;
								case MTYPE_COUNTER:
									sprintf(szTmp, "%.10g", double(total_real) / divider);
									if (!ValueUnits.empty())
									{
										strcat(szTmp, " ");
										strcat(szTmp, ValueUnits.c_str());
									}
									break;
								default:
									strcpy(szTmp, "0");
									break;
								}
							}
							else
							{
								switch (metertype)
								{
								case MTYPE_ENERGY:
								case MTYPE_ENERGY_GENERATED:
									sprintf(szTmp, "%.3f kWh", 0.0F);
									break;
								case MTYPE_GAS:
									sprintf(szTmp, "%.3f m3", 0.0F);
									break;
								case MTYPE_WATER:
									sprintf(szTmp, "0 Liter");
									break;
								default:
									strcpy(szTmp, "0.000");
									break;
								}
							}
							root["result"][ii]["Counter"] = sValue;
							root["result"][ii]["CounterToday"] = szTmp;
							root["result"][ii]["SwitchTypeVal"] = metertype;
							root["result"][ii]["HaveTimeout"] = bHaveTimeout;
							root["result"][ii]["TypeImg"] = "counter";
							root["result"][ii]["ValueQuantity"] = ValueQuantity;
							root["result"][ii]["ValueUnits"] = ValueUnits;
							root["result"][ii]["Divider"] = divider;

							double dvalue = static_cast<double>(atof(sValue.c_str()));
							double meteroffset = AddjValue;

							switch (metertype)
							{
							case MTYPE_ENERGY:
							case MTYPE_ENERGY_GENERATED:
								sprintf(szTmp, "%.3f kWh", meteroffset + (dvalue / divider));
								root["result"][ii]["Data"] = szTmp;
								root["result"][ii]["Counter"] = szTmp;
								break;
							case MTYPE_GAS:
								sprintf(szTmp, "%.3f m3", meteroffset + (dvalue / divider));
								root["result"][ii]["Data"] = szTmp;
								root["result"][ii]["Counter"] = szTmp;
								break;
							case MTYPE_WATER:
								sprintf(szTmp, "%.3f m3", meteroffset + (dvalue / divider));
								root["result"][ii]["Data"] = szTmp;
								root["result"][ii]["Counter"] = szTmp;
								break;
							case MTYPE_COUNTER:
								sprintf(szTmp, "%.10g", meteroffset + (dvalue / divider));
								if (!ValueUnits.empty())
								{
									strcat(szTmp, " ");
									strcat(szTmp, ValueUnits.c_str());
								}
								root["result"][ii]["Data"] = szTmp;
								root["result"][ii]["Counter"] = szTmp;
								break;
							default:
								root["result"][ii]["Data"] = "?";
								root["result"][ii]["Counter"] = "?";
								break;
							}
						}
						else if (dSubType == sTypeManagedCounter)
						{
							std::string ValueQuantity = options["ValueQuantity"];
							std::string ValueUnits = options["ValueUnits"];
							if (ValueQuantity.empty())
							{
								ValueQuantity = "Custom";
							}

							float divider = m_sql.GetCounterDivider(int(metertype), int(dType), float(AddjValue2));

							std::vector<std::string> splitresults;
							StringSplit(sValue, ";", splitresults);
							double dvalue;
							if (splitresults.size() < 2)
							{
								dvalue = static_cast<double>(atof(sValue.c_str()));
							}
							else
							{
								dvalue = static_cast<double>(atof(splitresults[1].c_str()));
								if (dvalue < 0.0)
								{
									dvalue = static_cast<double>(atof(splitresults[0].c_str()));
								}
							}
							root["result"][ii]["SwitchTypeVal"] = metertype;
							root["result"][ii]["HaveTimeout"] = bHaveTimeout;
							root["result"][ii]["TypeImg"] = "counter";
							root["result"][ii]["ValueQuantity"] = ValueQuantity;
							root["result"][ii]["ValueUnits"] = ValueUnits;
							root["result"][ii]["Divider"] = divider;
							root["result"][ii]["ShowNotifications"] = false;
							double meteroffset = AddjValue;

							switch (metertype)
							{
							case MTYPE_ENERGY:
							case MTYPE_ENERGY_GENERATED:
								sprintf(szTmp, "%.3f kWh", meteroffset + (dvalue / divider));
								root["result"][ii]["Data"] = szTmp;
								root["result"][ii]["Counter"] = szTmp;
								break;
							case MTYPE_GAS:
								sprintf(szTmp, "%.3f m3", meteroffset + (dvalue / divider));
								root["result"][ii]["Data"] = szTmp;
								root["result"][ii]["Counter"] = szTmp;
								break;
							case MTYPE_WATER:
								sprintf(szTmp, "%d Liter", ground((meteroffset + (dvalue / divider)) * 1000.0));
								root["result"][ii]["Data"] = szTmp;
								root["result"][ii]["Counter"] = szTmp;
								break;
							case MTYPE_COUNTER:
								sprintf(szTmp, "%.10g", meteroffset + (dvalue / divider));
								if (!ValueUnits.empty())
								{
									strcat(szTmp, " ");
									strcat(szTmp, ValueUnits.c_str());
								}
								root["result"][ii]["Data"] = szTmp;
								root["result"][ii]["Counter"] = szTmp;
								break;
							default:
								root["result"][ii]["Data"] = "?";
								root["result"][ii]["Counter"] = "?";
								break;
							}
						}
					}
					else if (dType == pTypeLux)
					{
						sprintf(szTmp, "%.0f Lux", atof(sValue.c_str()));
						root["result"][ii]["Data"] = szTmp;
						root["result"][ii]["HaveTimeout"] = bHaveTimeout;
					}
					else if (dType == pTypeWEIGHT)
					{
						sprintf(szTmp, "%g %s", m_sql.m_weightscale * atof(sValue.c_str()), m_sql.m_weightsign.c_str());
						root["result"][ii]["Data"] = szTmp;
						root["result"][ii]["HaveTimeout"] = false;
						root["result"][ii]["SwitchTypeVal"] = (m_sql.m_weightsign == "kg") ? 0 : 1;
					}
					else if (dType == pTypeUsage)
					{
						if (dSubType == sTypeElectric)
						{
							sprintf(szData, "%g Watt", atof(sValue.c_str()));
							root["result"][ii]["Data"] = szData;
						}
						else
						{
							root["result"][ii]["Data"] = sValue;
						}
						root["result"][ii]["HaveTimeout"] = bHaveTimeout;
					}
					else if (dType == pTypeRFXSensor)
					{
						switch (dSubType)
						{
						case sTypeRFXSensorAD:
							sprintf(szData, "%d mV", atoi(sValue.c_str()));
							root["result"][ii]["TypeImg"] = "current";
							break;
						case sTypeRFXSensorVolt:
							sprintf(szData, "%d mV", atoi(sValue.c_str()));
							root["result"][ii]["TypeImg"] = "current";
							break;
						}
						root["result"][ii]["Data"] = szData;
						root["result"][ii]["HaveTimeout"] = bHaveTimeout;
					}
					else if (dType == pTypeRego6XXValue)
					{
						switch (dSubType)
						{
						case sTypeRego6XXStatus:
						{
							std::string lstatus = "On";

							if (atoi(sValue.c_str()) == 0)
							{
								lstatus = "Off";
							}
							root["result"][ii]["Status"] = lstatus;
							root["result"][ii]["HaveDimmer"] = false;
							root["result"][ii]["MaxDimLevel"] = 0;
							root["result"][ii]["HaveGroupCmd"] = false;
							root["result"][ii]["SwitchTypeVal"] = STYPE_OnOff;
							root["result"][ii]["SwitchType"] = Switch_Type_Desc(STYPE_OnOff);
							sprintf(szData, "%d", atoi(sValue.c_str()));
							root["result"][ii]["Data"] = szData;
							root["result"][ii]["HaveTimeout"] = bHaveTimeout;
							root["result"][ii]["StrParam1"] = strParam1;
							root["result"][ii]["StrParam2"] = strParam2;
							root["result"][ii]["Protected"] = (iProtected != 0);

							if (!CustomImage)
								root["result"][ii]["Image"] = "Light";
							root["result"][ii]["TypeImg"] = "utility";

							uint64_t camIDX = m_mainworker.m_cameras.IsDevSceneInCamera(0, sd[0]);
							root["result"][ii]["UsedByCamera"] = (camIDX != 0) ? true : false;
							if (camIDX != 0)
							{
								std::stringstream scidx;
								scidx << camIDX;
								root["result"][ii]["CameraIdx"] = scidx.str();
								root["result"][ii]["CameraAspect"] = m_mainworker.m_cameras.GetCameraAspectRatio(scidx.str());
							}

							root["result"][ii]["Level"] = 0;
							root["result"][ii]["LevelInt"] = atoi(sValue.c_str());
						}
						break;
						case sTypeRego6XXCounter:
						{
							// get value of today
							time_t now = mytime(nullptr);
							struct tm ltime;
							localtime_r(&now, &ltime);
							char szDate[40];
							sprintf(szDate, "%04d-%02d-%02d", ltime.tm_year + 1900, ltime.tm_mon + 1, ltime.tm_mday);

							std::vector<std::vector<std::string>> result2;
							strcpy(szTmp, "0");
							result2 = m_sql.safe_query("SELECT MIN(Value), MAX(Value) FROM Meter WHERE (DeviceRowID='%q' AND Date>='%q')", sd[0].c_str(), szDate);
							if (!result2.empty())
							{
								std::vector<std::string> sd2 = result2[0];

								uint64_t total_min = std::stoull(sd2[0]);
								uint64_t total_max = std::stoull(sd2[1]);
								uint64_t total_real = total_max - total_min;

								sprintf(szTmp, "%" PRIu64, total_real);
							}
							root["result"][ii]["SwitchTypeVal"] = MTYPE_COUNTER;
							root["result"][ii]["Counter"] = sValue;
							root["result"][ii]["CounterToday"] = szTmp;
							root["result"][ii]["Data"] = sValue;
							root["result"][ii]["HaveTimeout"] = bHaveTimeout;
						}
						break;
						}
					}
					//Add calculated price if known
					if (m_sql.m_actual_prices.find(devIDX) != m_sql.m_actual_prices.end())
					{
						sprintf(szTmp, "%.4f", m_sql.m_actual_prices[devIDX]);
						root["result"][ii]["price"] = szTmp;
					}

#ifdef ENABLE_PYTHON
					if (pHardware != nullptr)
					{
						if (pHardware->HwdType == HTYPE_PythonPlugin)
						{
							Plugins::CPlugin* pPlugin = (Plugins::CPlugin*)pHardware;
							bHaveTimeout = pPlugin->HasNodeFailed(sd[1].c_str(), atoi(sd[2].c_str()));
							root["result"][ii]["HaveTimeout"] = bHaveTimeout;
						}
					}
#endif
					root["result"][ii]["Timers"] = (bHasTimers == true) ? "true" : "false";
					ii++;
				}
				catch (const std::exception& e)
				{
					_log.Log(LOG_ERROR, "GetJSonDevices: exception occurred: '%s' (%llu/%s)", e.what(), devIDX, sDeviceName.c_str());
					continue;
				}
			}
		}

		void CWebServer::MakeCompareDataSensor(Json::Value& root, const std::string& sgroupby, const std::string& dbasetable, uint64_t deviceidx, const std::string& dfield, const double divider, const bool isCounter)
		{
			std::string queryString;
			queryString.append("SELECT strftime('%Y', Date) as y,");
			if (sgroupby == "month")
				queryString.append("strftime('%m', Date) as m");
			else if (sgroupby == "year")
				queryString.append("'' as m"); //one row per year, the value stays in the third column
			else if (sgroupby == "quarter")
				queryString.append("case when cast(strftime('%m', Date) as integer) between 1 and 3 then 'Q1' when cast(strftime('%m', Date) as integer) between 4 and 6 then 'Q2' when cast(strftime('%m', Date) as integer) between 7 and 9 then 'Q3' else 'Q4' end as Q");

			queryString.append(", ");
			if (!isCounter)
			{
				//probably should add an additional option to select AVG/MIN/MAX
				if (dfield.find("_Min") != std::string::npos)
					queryString.append("MIN(" + dfield + ")");
				else if (dfield.find("_Max") != std::string::npos)
					queryString.append("MAX(" + dfield + ")");
				else
					queryString.append("AVG(" + dfield + ")");
			}
			else
				queryString.append("SUM(" + dfield + ")");
			queryString.append("/" + std::to_string(divider));
			queryString.append(" as s FROM " + dbasetable + " WHERE DeviceRowID == " + std::to_string(deviceidx));
			if (dfield == "Barometer")
				queryString.append(" AND " + dfield + " > 0");
			queryString.append(" GROUP BY strftime('%Y', Date)");
			if (sgroupby == "month")
				queryString.append(", strftime('%m', Date)");
			else if (sgroupby == "quarter")
				queryString.append(", case when cast(strftime('%m', Date) as integer) between 1 and 3 then 'Q1' when cast(strftime('%m', Date) as integer) between 4 and 6 then 'Q2' when cast(strftime('%m', Date) as integer) between 7 and 9 then 'Q3' else 'Q4' end");
			queryString.append(" ORDER BY 1, 2"); //the trend compares with the previous year
			auto result = m_sql.unsafe_query(queryString.c_str());

			int firstYearCounting = 0;
			double yearSumPrevious[12] = { 0 };
			int yearPrevious[12] = { 0 };

			for (const auto& sd : result)
			{
				const int year = atoi(sd[0].c_str());
				const double value = atof(sd[2].c_str());

				const int previousIndex = sgroupby == "year" ? 0 : sgroupby == "quarter" ? sd[1][1] - '0' - 1 : atoi(sd[1].c_str()) - 1;
				const double* sumPrevious = year - 1 != yearPrevious[previousIndex] ? NULL : &yearSumPrevious[previousIndex];
				const char* trend = !sumPrevious ? "" : *sumPrevious < value ? "up" : *sumPrevious > value ? "down" : "equal";
				const int ii = root["result"].size();
				if (firstYearCounting == 0 || year < firstYearCounting)
				{
					firstYearCounting = year;
				}

				root["result"][ii]["y"] = year;
				root["result"][ii]["c"] = (sgroupby == "year") ? sd[0] : sd[1];
				root["result"][ii]["s"] = value;
				root["result"][ii]["t"] = trend;
				yearSumPrevious[previousIndex] = value;
				yearPrevious[previousIndex] = year;
			}
			root["firstYear"] = firstYearCounting;
		}


		/*
		 * Takes root["result"] and groups all items according to sgroupby, summing all values for each category, then creating new items in root["result"]
		 * for each combination year/category.
		 */
		void CWebServer::GroupBy(Json::Value& root, std::string dbasetable, uint64_t idx, std::string sgroupby, bool bUseValuesOrCounter, std::function<std::string(std::string)> counter,
			std::function<std::string(std::string)> value, std::function<std::string(double)> sumToResult)
		{
			/*
			 * This query selects all records (in mc0) that belong to DeviceRowID, each with the record before it (in mc1), and calculates for each record
			 * the "usage" by subtracting the previous counter from its counter.
			 * - It does not take into account records that have a 0-valued counter, to prevent one falling between two categories, which would cause the
			 *   value for one category to be extremely low and the value for the other extremely high.
			 * - When the previous counter is greater than its counter, assumed is that a meter change has taken place; the previous counter is ignored
			 *   and the value of the record is taken as the "usage" (hoping for the best as the value is not always reliable.)
			 * - The reason why not simply the record values are summed, but instead the differences between all the individual counters are summed, is that
			 *   records for some days are not recorded or sometimes disappear, hence values would be missing and that would result in an incomplete total.
			 *   Plus it seems that the value is not always the same as the difference between the counters. Counters are more often reliable.
			 */
			std::string queryString;
			std::vector<std::vector<std::string>> result;
			bool bUseValues = false;

			/* find out if there are any Counter values in the table, if not: use Value instead of Counter */
			{
				queryString = "select count(*) from " + dbasetable + " where DeviceRowID = " + std::to_string(idx) + " and " + counter("") + " != 0 ";
				result = m_sql.safe_query(queryString.c_str(), idx, idx, idx, idx, idx);
				if (atoi(result[0][0].c_str()) == 0)
				{
					bUseValues = true;
				}
			}

			/* get the data */
			queryString = "";
			queryString.append(" select");
			queryString.append("  strftime('%%Y',Date) as Year,");

			if (!bUseValues)
			{
				queryString.append("  sum(Difference) as Sum");
			}
			else
			{
				queryString.append("  sum(" + value("") + ") as Sum");
			}

			if (sgroupby == "quarter")
			{
				queryString.append(",case");
				queryString.append("   when cast(strftime('%%m',Date) as integer) between 1 and 3 then 'Q1'");
				queryString.append("   when cast(strftime('%%m',Date) as integer) between 4 and 6 then 'Q2'");
				queryString.append("   when cast(strftime('%%m',Date) as integer) between 7 and 9 then 'Q3'");
				queryString.append("                                                              else 'Q4'");
				queryString.append("   end as Quarter");
			}
			else if (sgroupby == "month")
			{
				queryString.append(",strftime('%%m',Date) as Month");
			}

			if (!bUseValues)
			{
				queryString.append(" from (");
				queryString.append(" 	select");
				queryString.append("         mc0.DeviceRowID,");
				queryString.append("         date(mc0.Date) as Date,");
				queryString.append("         case");
				queryString.append("            when (" + counter("mc1") + ") <= (" + counter("mc0") + ")");
				queryString.append("                 AND (" + counter("mc0") + ") - (" + counter("mc1") + ") <= (" + value("mc0") + ") * 2 + 2000000");
				queryString.append("            then (" + counter("mc0") + ") - (" + counter("mc1") + ")");
				queryString.append("            else (" + value("mc0") + ")");
				queryString.append("         end as Difference");
				queryString.append(" 	from " + dbasetable + " mc0");
				queryString.append(" 	inner join " + dbasetable + " mc1 on mc1.rowid = (");
				queryString.append("             select mcm.rowid from " + dbasetable + " mcm");
				queryString.append("             where mcm.DeviceRowID = mc0.DeviceRowID and mcm.Date < mc0.Date and (" + counter("mcm") + ") > 0");
				queryString.append("             order by mcm.Date desc, (" + counter("mcm") + ") desc, mcm.rowid desc limit 1");
				queryString.append("         )");
				queryString.append(" 	where");
				queryString.append("         mc0.DeviceRowID = %" PRIu64 "");
				queryString.append("         and (" + counter("mc0") + ") > 0");
				queryString.append("         and mc0.rowid = (select mcm2.rowid from " + dbasetable + " mcm2");
				queryString.append("             where mcm2.DeviceRowID = mc0.DeviceRowID and mcm2.Date = mc0.Date");
				queryString.append("             order by (" + counter("mcm2") + ") desc, mcm2.rowid desc limit 1)");
				queryString.append("         and (select min(Date) from " + dbasetable + " where DeviceRowID = %" PRIu64 " and (" + counter("") + ") > 0) <= mc1.Date");
				queryString.append("         and mc0.Date <= (select max(Date) from " + dbasetable + " where DeviceRowID = %" PRIu64 " and (" + counter("") + ") > 0)");
				queryString.append("    union all");
				queryString.append("    select");
				queryString.append("         DeviceRowID,");
				queryString.append("         date(Date) as Date,");
				queryString.append("         " + value(""));
			}

			queryString.append(" 	from " + dbasetable);
			queryString.append(" 	where");
			queryString.append("         DeviceRowID = %" PRIu64 "");
			if (!bUseValues)
			{
				queryString.append("         and (select min(Date) from " + dbasetable + " where DeviceRowID = %" PRIu64 " and (" + counter("") + ") > 0) = Date");
				queryString.append(" )");
			}
			
			queryString.append(" group by strftime('%%Y',Date)");
			if (sgroupby == "quarter")
			{
				queryString.append(",case");
				queryString.append("   when cast(strftime('%%m',Date) as integer) between 1 and 3 then 'Q1'");
				queryString.append("   when cast(strftime('%%m',Date) as integer) between 4 and 6 then 'Q2'");
				queryString.append("   when cast(strftime('%%m',Date) as integer) between 7 and 9 then 'Q3'");
				queryString.append("                                                              else 'Q4'");
				queryString.append("   end");
			}
			else if (sgroupby == "month")
			{
				queryString.append(",strftime('%%m',Date)");
			}
			result = m_sql.safe_query(queryString.c_str(), idx, idx, idx, idx, idx);
			if (!result.empty())
			{
				int firstYearCounting = 0;
				double yearSumPrevious[12] = { 0 };
				int yearPrevious[12] = { 0 };
				for (const auto& sd : result)
				{
					const int year = atoi(sd[0].c_str());
					const double fsum = atof(sd[1].c_str());

					const int previousIndex = sgroupby == "year" ? 0 : sgroupby == "quarter" ? sd[2][1] - '0' - 1 : atoi(sd[2].c_str()) - 1;
					const double* sumPrevious = year - 1 != yearPrevious[previousIndex] ? NULL : &yearSumPrevious[previousIndex];
					const char* trend = !sumPrevious ? "" : *sumPrevious < fsum ? "up" : *sumPrevious > fsum ? "down" : "equal";
					const int ii = root["result"].size();
					if (firstYearCounting == 0 || year < firstYearCounting)
					{
						firstYearCounting = year;
					}
					root["result"][ii]["y"] = sd[0];
					root["result"][ii]["c"] = sgroupby == "year" ? sd[0] : sd[2];
					root["result"][ii]["s"] = sumToResult(fsum);
					root["result"][ii]["t"] = trend;
					yearSumPrevious[previousIndex] = fsum;
					yearPrevious[previousIndex] = year;
				}
				root["firstYear"] = firstYearCounting;
			}
		}

		/*
		 * Adds todayValue to root["result"], either by adding it to the value of the item with the corresponding category or by adding a new item with the
		 * respective category with todayValue. If root["firstYear"] is missing, the today's year is set in it's place.
		 */
		void CWebServer::AddTodayValueToResult(Json::Value& root, const std::string& sgroupby, const std::string& today, const double todayValue, const std::string& formatString)
		{
			std::string todayYear = today.substr(0, 4);
			std::string todayCategory;
			if (sgroupby == "quarter")
			{
				int todayMonth = atoi(today.substr(5, 2).c_str());
				if (todayMonth < 4)
					todayCategory = "Q1";
				else if (todayMonth < 7)
					todayCategory = "Q2";
				else if (todayMonth < 10)
					todayCategory = "Q3";
				else
					todayCategory = "Q4";
			}
			else if (sgroupby == "month")
			{
				todayCategory = today.substr(5, 2);
			}
			else
			{
				todayCategory = todayYear;
			}
			int todayResultIndex = -1;
			for (int resultIndex = 0; resultIndex < static_cast<int>(root["result"].size()) && todayResultIndex == -1; resultIndex++)
			{
				std::string resultYear = root["result"][resultIndex]["y"].asString();
				std::string resultCategory = root["result"][resultIndex]["c"].asString();
				if (resultYear == todayYear && todayCategory == resultCategory)
				{
					todayResultIndex = resultIndex;
				}
			}
			double resultPlusTodayValue = 0;
			if (todayResultIndex == -1)
			{
				todayResultIndex = root["result"].size();
				resultPlusTodayValue = todayValue;
				root["result"][todayResultIndex]["y"] = todayYear.c_str();
				root["result"][todayResultIndex]["c"] = todayCategory.c_str();
			}
			else
			{
				resultPlusTodayValue = atof(root["result"][todayResultIndex]["s"].asString().c_str()) + todayValue;
			}
			char szTmp[30];
			sprintf(szTmp, formatString.c_str(), resultPlusTodayValue);
			root["result"][todayResultIndex]["s"] = szTmp;

			if (!root.isMember("firstYear")) {
				root["firstYear"] = todayYear.c_str();
			}
		}

		void CWebServer::ReloadCustomSwitchIcons()
		{
			m_custom_light_icons.clear();
			m_custom_light_icons_lookup.clear();
			std::string sLine;

			// First get them from the switch_icons.txt file
			std::ifstream infile;
			std::string switchlightsfile = szWWWFolder + "/switch_icons.txt";
			infile.open(switchlightsfile.c_str());
			if (infile.is_open())
			{
				int index = 0;
				while (!infile.eof())
				{
					getline(infile, sLine);
					if (!sLine.empty())
					{
						std::vector<std::string> results;
						StringSplit(sLine, ";", results);
						if (results.size() >= 3)
						{
							_tCustomIcon cImage;
							cImage.idx = index++;
							cImage.RootFile = results[0];
							cImage.Title = results[1];
							cImage.Description = results[2];
							if (results.size() >= 4)
							{
								cImage.FaClass = results[3];
								stdstring_trimws(cImage.FaClass);
							}
							m_custom_light_icons.push_back(cImage);
							m_custom_light_icons_lookup[cImage.idx] = (int)m_custom_light_icons.size() - 1;
						}
					}
				}
				infile.close();
			}
			// Now get them from the database (idx 100+)
			std::vector<std::vector<std::string>> result;
			result = m_sql.safe_query("SELECT ID,Base,Name,Description FROM CustomImages");
			if (!result.empty())
			{
				for (const auto& sd : result)
				{
					int ID = atoi(sd[0].c_str());

					_tCustomIcon cImage;
					cImage.idx = 100 + ID;
					cImage.RootFile = sd[1];
					cImage.Title = sd[2];
					cImage.Description = sd[3];

					std::string IconFile16 = cImage.RootFile + ".png";
					std::string IconFile48On = cImage.RootFile + "48_On.png";
					std::string IconFile48Off = cImage.RootFile + "48_Off.png";

					std::map<std::string, std::string> _dbImageFiles;
					_dbImageFiles["IconSmall"] = IconFile16;
					_dbImageFiles["IconOn"] = IconFile48On;
					_dbImageFiles["IconOff"] = IconFile48Off;

					// Check if files are on disk, else add them

					bool bError = false;

					for (const auto& db : _dbImageFiles)
					{
						std::string TableField = db.first;
						if (!CustomImageFileExists(db.second))
						{
							// Does not exist, in the user data folder or from before in the web root:
							// extract it from the database to the user data folder
							mkdir_deep(CustomImageFolder().c_str(), 0755);
							std::string IconFile = CustomImageFolder() + "/" + db.second;
							std::vector<std::vector<std::string>> result2;
							result2 = m_sql.safe_queryBlob("SELECT %s FROM CustomImages WHERE ID=%d", TableField.c_str(), ID);
							if (!result2.empty())
							{
								std::ofstream file;
								file.open(IconFile.c_str(), std::ios::out | std::ios::binary);
								if (!file.is_open())
								{
									_log.Log(LOG_ERROR, "Error writing custom image to disk: %s", IconFile.c_str());
									bError = true;
									continue;
								}

								file << result2[0][0];
								file.close();
							}
						}
					}
					if (bError)
					{
						cImage.Title += " (INVALID!!)";
						cImage.Description = "probably invalid characters in Title/Description!";
					}
					m_custom_light_icons.push_back(cImage);
					m_custom_light_icons_lookup[cImage.idx] = (int)m_custom_light_icons.size() - 1;
				}
			}
		}

		// Primary API (v1) entry point
		void CWebServer::GetJSonPage(WebEmSession& session, const request& req, reply& rep)
		{
			Json::Value root;
			root["status"] = "ERR";

			std::string rtype = request::findValue(&req, "type");
			if (rtype == "command")
			{
				// Access token: verify still exists and not expired before dispatching command
				if (session.username.size() > 3 && session.username.substr(0, 3) == "at:")
				{
					unsigned long tokenID = static_cast<unsigned long>(atol(session.username.c_str() + 3));
					CSQLHelper::_tAccessToken at;
					if (!m_sql.GetAccessToken(tokenID, at))
					{
						session.reply_status = reply::forbidden;
						reply::set_content(&rep, root.toStyledString());
						rep.status = static_cast<http::server::reply::status_type>(session.reply_status);
						return;
					}
					time_t now = time(nullptr);
					if (at.Expiry != 0 && at.Expiry < now)
					{
						m_sql.DeleteAccessToken(tokenID);
						LoadUsers();
						session.reply_status = reply::forbidden;
						reply::set_content(&rep, root.toStyledString());
						rep.status = static_cast<http::server::reply::status_type>(session.reply_status);
						return;
					}
					m_sql.safe_query("UPDATE AccessTokens SET LastUpdate=datetime('now','localtime') WHERE ID=%lu", tokenID);
				}
				std::string cparam = request::findValue(&req, "param");
				if (!cparam.empty())
				{
					_log.Debug(DEBUG_WEBSERVER, "CWebServer::GetJSonPage: %s : %s", cparam.c_str(), req.uri.c_str());

					auto pf = m_webcommands.find(cparam);
					if (pf != m_webcommands.end())
					{
						// Enforce the minimum rights the command was registered with. Compare exactly:
						// URIGHTS_NONE and URIGHTS_CLIENTID are numerically above URIGHTS_ADMIN.
						const _eUserRights minRights = pf->second.minRights;
						const bool bAllowed = (minRights == URIGHTS_VIEWER)
							|| (session.rights == URIGHTS_ADMIN)
							|| ((minRights == URIGHTS_SWITCHER) && (session.rights == URIGHTS_SWITCHER));
						if (!bAllowed)
						{
							_log.Debug(DEBUG_WEBSERVER, "CWebServer::GetJSonPage: %s refused for user '%s' with rights %d", cparam.c_str(), session.username.c_str(), (int)session.rights);
							session.reply_status = reply::forbidden;
							reply::set_content(&rep, root.toStyledString());
							rep.status = static_cast<http::server::reply::status_type>(session.reply_status);
							return;
						}
						pf->second.ResponseFunction(session, req, root);
					}
					else
					{	// See if we still have a Param based version not converted to a proper command
						// TODO: remove this once all param based code has been converted to proper commands
						if (!HandleCommandParam(cparam, session, req, root))
						{
							_log.Debug(DEBUG_WEBSERVER, "CWebServer::GetJSonPage(param)(%s) returned an error!", cparam.c_str());
						}
					}
				}
			} //(rtype=="command")
			else
			{
				_log.Debug(DEBUG_WEBSERVER, "CWebServer::GetJSonPage(rtype) :%s :%s", rtype.c_str(), req.uri.c_str());
				rep.status = http::server::reply::not_found;
				return;
			}

			if (root["status"].asString() != "OK" && session.reply_status == http::server::reply::ok)
			{
				session.reply_status = http::server::reply::bad_request;
			}

			reply::set_content(&rep, root.toStyledString());
			rep.status = static_cast<http::server::reply::status_type>(session.reply_status);
		}

		void CWebServer::UploadFloorplanImage(WebEmSession& session, const request& req, std::string& redirect_uri)
		{
			Json::Value root;
			root["title"] = "UploadFloorplanImage";
			root["status"] = "ERR";

			if (session.rights != 2)
			{
				session.reply_status = reply::forbidden;
				return; // Only admin user allowed
			}

			std::string planname = request::findValue(&req, "planname");
			std::string scalefactor = request::findValue(&req, "scalefactor");
			std::string imagefile = request::findValue(&req, "imagefile");

			std::vector<std::vector<std::string>> result;
			m_sql.safe_query("INSERT INTO Floorplans ([Name],[ScaleFactor]) VALUES('%s','%s')", planname.c_str(), scalefactor.c_str());
			result = m_sql.safe_query("SELECT MAX(ID) FROM Floorplans");
			if (!result.empty())
			{
				if (!m_sql.safe_UpdateBlobInTableWithID("Floorplans", "Image", result[0][0], imagefile))
				{
					_log.Log(LOG_ERROR, "SQL: Problem inserting floorplan image into database! ");
				}
				else
					root["status"] = "OK";
			}
			redirect_uri = root.toStyledString();
		}

		void CWebServer::GetServiceWorker(WebEmSession& session, const request& req, reply& rep)
		{
			if (!bDoCachePages)
			{
				// No-cache mode: return a service worker that unregisters itself and clears all caches
				std::string response =
					"self.addEventListener('install', function() { self.skipWaiting(); });\n"
					"self.addEventListener('activate', function(event) {\n"
					"  event.waitUntil(\n"
					"    caches.keys().then(function(keys) {\n"
					"      return Promise.all(keys.map(function(k) { return caches.delete(k); }));\n"
					"    }).then(function() { return self.registration.unregister(); })\n"
					"  );\n"
					"});\n";
				reply::set_content(&rep, response);
				return;
			}

			// Return the service worker file (dynamically generated)
			std::string sLine;
			std::string filename = szWWWFolder + "/service-worker.js";

			std::string response;

			std::ifstream is(filename.c_str());
			if (is)
			{
				while (!is.eof())
				{
					getline(is, sLine);
					if (!sLine.empty())
					{
						if (sLine.find("#BuildHash") != std::string::npos)
						{
							stdreplace(sLine, "#BuildHash", szAppHash);
						}
					}
					response += sLine + '\n';
				}
			}
			reply::set_content(&rep, response);
		}

		void CWebServer::GetFloorplanImage(WebEmSession& session, const request& req, reply& rep)
		{
			std::string idx = request::findValue(&req, "idx");
			if (idx.empty())
			{
				return;
			}
			std::vector<std::vector<std::string>> result;
			result = m_sql.safe_queryBlob("SELECT Image FROM Floorplans WHERE ID=%d", atol(idx.c_str()));
			if (result.empty())
				return;
			reply::set_content(&rep, result[0][0].begin(), result[0][0].end());
			std::string oname = "floorplan";
			if (result[0][0].size() > 10)
			{
				if (result[0][0][0] == 'P')
					oname += ".png";
				else if (result[0][0][0] == -1)
					oname += ".jpg";
				else if (result[0][0][0] == 'B')
					oname += ".bmp";
				else if (result[0][0][0] == 'G')
					oname += ".gif";
				else if ((result[0][0][0] == '<') && (result[0][0][1] == 's') && (result[0][0][2] == 'v') && (result[0][0][3] == 'g'))
					oname += ".svg";
				else if (result[0][0].find("<svg") != std::string::npos) // some SVG's start with <xml
					oname += ".svg";
			}
			reply::add_header_attachment(&rep, oname);
		}

		void CWebServer::GetDatabaseBackup(WebEmSession& session, const request& req, reply& rep)
		{
			if (session.rights != 2)
			{
				session.reply_status = reply::forbidden;
				return; // Only admin user allowed
			}
			time_t now = mytime(nullptr);
			Json::Value backupInfo;

			backupInfo["type"] = "Web";
#ifdef WIN32
			backupInfo["location"] = szUserDataFolder + "backup.db";
#else
			backupInfo["location"] = "/tmp/backup.db";
#endif
			if (m_sql.BackupDatabase(backupInfo["location"].asString()))
			{
				std::string szAttachmentName = "domoticz.db";
				std::string szVar;
				if (m_sql.GetPreferencesVar("Title", szVar))
				{
					stdreplace(szVar, " ", "_");
					stdreplace(szVar, "/", "_");
					stdreplace(szVar, "\\", "_");
					if (!szVar.empty())
					{
						szAttachmentName = szVar + ".db";
					}
				}
				reply::set_download_file(&rep, backupInfo["location"].asString(), szAttachmentName);
				backupInfo["duration"] = difftime(mytime(nullptr), now);
				m_mainworker.m_notificationsystem.Notify(Notification::DZ_BACKUP_DONE, Notification::STATUS_INFO, JSonToRawString(backupInfo));
			}
			else
			{
				_log.Log(LOG_ERROR, "WebServer: Database backup failed!");
				rep = reply::stock_reply(reply::internal_server_error);
			}
		}

		/// The directory of the database, with a trailing separator
		static std::string GetDatabaseFolder()
		{
			const std::string &name = m_sql.GetDatabaseName();
			const size_t pos = name.find_last_of("/\\");
			return (pos == std::string::npos) ? std::string("./") : name.substr(0, pos + 1);
		}

		void CWebServer::RestoreDatabase(WebEmSession& session, const request& req, std::string& redirect_uri)
		{
			if (session.rights != 2)
			{
				session.reply_status = reply::forbidden;
				return; // Only admin user allowed
			}

			// A value that does not start with '/' is sent back as the response body,
			// so the page can tell a failed restore from a successful one.
			const std::string resultOK = R"({"status":"OK","title":"RestoreDatabase"})";
			const std::string resultError = R"({"status":"ERR","title":"RestoreDatabase"})";
			redirect_uri = resultError;

			// Write the uploaded file next to the database, the restore works from disk.
			// A large upload is already on disk, a small one is still in memory.
			const std::string tempPath = GetDatabaseFolder() + "restore.db";
			if (!req.save_upload("dbasefile", tempPath))
			{
				// A truncated file could still pass validation, so never restore it
				_log.Log(LOG_ERROR, "Restore Database: No database file received, or it could not be written (disk full?)");
				std::remove(tempPath.c_str());
				return;
			}

			// Refuse a file that cannot be restored before anything is stopped
			if (!m_sql.IsRestorableDatabase(tempPath))
			{
				std::remove(tempPath.c_str());
				return;
			}

			m_mainworker.StopDomoticzHardware();
			// Pass false to preserve the Python event sub-interpreter.
			// Destroying and recreating it crashes on Python 3.13 due to
			// stale per-thread GIL state left by Py_EndInterpreter.
			m_mainworker.m_eventsystem.StopEventSystem(false);
			m_mainworker.m_notificationsystem.Stop();

			// Hardware and event system are stopped now, so nothing may skip the restart below
			bool bOK = false;
			try
			{
				bOK = m_sql.RestoreDatabaseFromFile(tempPath);
			}
			catch (const std::exception& e)
			{
				_log.Log(LOG_ERROR, "Restore Database: Exception: %s", e.what());
			}
			catch (...)
			{
				_log.Log(LOG_ERROR, "Restore Database: Unknown exception!");
			}

			std::remove(tempPath.c_str());

			// The users, passwords and trusted networks of the restored database
			// apply from now on, not the ones read at startup
			if (bOK)
				m_webservers.ReloadSecuritySettings();

			if (!bOK)
				_log.Log(LOG_ERROR, "Restore Database: Restore failed, restarting hardware with existing database");
			// Pass false to skip setting m_bStartHardware so Do_Work does
			// not race with the explicit startup sequence below.
			m_mainworker.AddAllDomoticzHardware(false);

			// Perform the full startup sequence here rather than relying on
			// the deferred Do_Work / m_bStartHardware path, which would
			// race with the stop above.
			m_mainworker.StartDomoticzHardware();
#ifdef ENABLE_PYTHON
			m_mainworker.m_pluginsystem.AllPluginsStarted();
#endif
			m_mainworker.m_notificationsystem.Start();
			m_mainworker.m_eventsystem.SetEnabled(m_sql.m_bEnableEventSystem);
			m_mainworker.m_eventsystem.StartEventSystem();
			m_mainworker.m_notificationsystem.Notify(Notification::DZ_START, Notification::STATUS_INFO);

			if (bOK)
				redirect_uri = resultOK;
		}

		/**
		 * Retrieve user session from store, without remote host.
		 */
		WebEmStoredSession CWebServer::GetSession(const std::string& sessionId)
		{
			_log.Debug(DEBUG_AUTH, "SessionStore : get...(%s)", sessionId.c_str());
			WebEmStoredSession session;

			if (sessionId.empty())
			{
				_log.Log(LOG_ERROR, "SessionStore : cannot get session without id.");
			}
			else
			{
				std::vector<std::vector<std::string>> result;
				result = m_sql.safe_query("SELECT SessionID, Username, AuthToken, ExpirationDate FROM UserSessions WHERE SessionID = '%q'", sessionId.c_str());
				if (!result.empty())
				{
					session.id = result[0][0];
					session.username = base64_decode(result[0][1]);
					session.auth_token = result[0][2];

					std::string sExpirationDate = result[0][3];
					// time_t now = mytime(NULL);
					struct tm tExpirationDate;
					ParseSQLdatetime(session.expires, tExpirationDate, sExpirationDate);
					// RemoteHost is not used to restore the session
					// LastUpdate is not used to restore the session
				}
				else
				{
					_log.Debug(DEBUG_AUTH, "SessionStore : session not Found! (%s)", sessionId.c_str());
				}
			}

			return session;
		}

		/**
		 * Save user session.
		 */
		void CWebServer::StoreSession(const WebEmStoredSession& session)
		{
			_log.Debug(DEBUG_AUTH, "SessionStore : store...(%s)", session.id.c_str());
			if (session.id.empty())
			{
				_log.Log(LOG_ERROR, "SessionStore : cannot store session without id.");
				return;
			}

			char szExpires[30];
			struct tm ltime;
			localtime_r(&session.expires, &ltime);
			strftime(szExpires, sizeof(szExpires), "%Y-%m-%d %H:%M:%S", &ltime);

			std::string remote_host = (session.remote_host.size() <= 50) ? // IPv4 : 15, IPv6 : (39|45)
				session.remote_host
				: session.remote_host.substr(0, 50);

			WebEmStoredSession storedSession = GetSession(session.id);
			if (storedSession.id.empty())
			{
				m_sql.safe_query("INSERT INTO UserSessions (SessionID, Username, AuthToken, ExpirationDate, RemoteHost) VALUES ('%q', '%q', '%q', '%q', '%q')", session.id.c_str(),
					base64_encode(session.username).c_str(), session.auth_token.c_str(), szExpires, remote_host.c_str());
			}
			else
			{
				m_sql.safe_query("UPDATE UserSessions set AuthToken = '%q', ExpirationDate = '%q', RemoteHost = '%q', LastUpdate = datetime('now', 'localtime') WHERE SessionID = '%q'",
					session.auth_token.c_str(), szExpires, remote_host.c_str(), session.id.c_str());
			}
		}

		void CWebServer::RenewSessionExpiration(const std::string& sessionId, time_t expires)
		{
			if (sessionId.empty())
				return;
			char szExpires[30];
			struct tm ltime;
			localtime_r(&expires, &ltime);
			strftime(szExpires, sizeof(szExpires), "%Y-%m-%d %H:%M:%S", &ltime);
			m_sql.safe_query(
				"UPDATE UserSessions SET ExpirationDate = '%q', LastUpdate = datetime('now', 'localtime') WHERE SessionID = '%q'",
				szExpires, sessionId.c_str());
		}

		/**
		 * Remove user session and expired sessions.
		 */
		void CWebServer::RemoveSession(const std::string& sessionId)
		{
			_log.Debug(DEBUG_AUTH, "SessionStore : remove... (%s)", sessionId.c_str());
			if (sessionId.empty())
			{
				return;
			}
			m_sql.safe_query("DELETE FROM UserSessions WHERE SessionID = '%q'", sessionId.c_str());
		}

		/**
		 * Remove all expired user sessions.
		 */
		void CWebServer::CleanSessions()
		{
			_log.Debug(DEBUG_AUTH, "SessionStore : clean...");
			m_sql.safe_query("DELETE FROM UserSessions WHERE ExpirationDate < datetime('now', 'localtime')");
		}

		/**
		 * Delete all user's session, except the session used to modify the username or password.
		 * username must have been hashed
		 */
		void CWebServer::RemoveUsersSessions(const std::string& username, const WebEmSession& exceptSession)
		{
			_log.Debug(DEBUG_AUTH, "SessionStore : remove all sessions for User... (%s)", exceptSession.id.c_str());
			m_sql.safe_query("DELETE FROM UserSessions WHERE (Username=='%q') and (SessionID!='%q')", username.c_str(), exceptSession.id.c_str());
		}

	} // namespace server
} // namespace http
