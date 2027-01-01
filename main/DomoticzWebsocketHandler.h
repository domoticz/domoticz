#pragma once

#include <libwebem/IWebsocketHandler.h>
#include <libwebem/session.h>
#include <libwebem/session_store.h>
#include "../push/WebsocketPush.h"
#include "StoppableTask.h"
#include <thread>
#include <atomic>
#include <cstdint>
#include <ctime>
#include <functional>
#include <mutex>
#include <condition_variable>
#include <set>
#include <vector>
#include <memory>
#include <map>
#include <string>

namespace Json
{
	class Value;
} // namespace Json

namespace http
{
	namespace server
	{

		class cWebem;

		class CDomoticzWebsocketHandler : public IWebsocketHandler, public StoppableTask
		{
		public:
			CDomoticzWebsocketHandler(cWebem* pWebem, std::function<void(const std::string& packet_data)> _MyWrite, const WebEmSession& session);
			~CDomoticzWebsocketHandler() override;
			bool Handle(const std::string& packet_data, bool outbound) override;
			void Start() override;
			void Stop() override;
			void OnUpgrade(const WebsocketUpgradeInfo& info) override;
			void GetCloseStatus(uint16_t& code, std::string& reason) override;

			// Close this connection with a status code, from any thread. Returns true
			// for the first close asked for, false when one was already asked for or
			// the connection cannot be closed this way (no upgrade information).
			bool RequestClose(uint16_t code, const std::string& reason);

			// Application close code: the login session of this connection ended
			// (logout, expiry or removal), the client must log in again.
			static constexpr uint16_t kCloseSessionEnded = 4401;
			void OnDeviceChanged(uint64_t DeviceRowIdx);
			void OnSceneChanged(uint64_t SceneRowIdx);
			void SendNotification(const std::string& Subject, const std::string& Text, const std::string& ExtraData, int Priority, const std::string& Sound, bool bFromNotification);
			void SendLogMessage(int iLevel, const std::string& szMessage);
			void SendPluginMessage(const std::string& pluginKey, int hwId, const std::string& jsonPayload);

			bool subscribeTo(const std::string& szTopic);
			bool unsubscribeFrom(const std::string& szTopic);

		protected:
			std::function<void(const std::string& packet_data)> MyWrite;
			WebEmSession m_session;
			cWebem* myWebem;
			CWebSocketPush m_Push;

		private:
			bool HandleRequest(const std::string& szEvent, const Json::Value& value, bool outbound);
			bool HandleSubscribe(const std::string& szEvent, const Json::Value& value, bool outbound);
			bool HandleUnsubscribe(const std::string& szEvent, const Json::Value& value, bool outbound);
			bool HandleUnsubscribeDevices(const Json::Value& value, bool outbound);
			bool HandlePluginCommand(const Json::Value& value, size_t messageSize, bool outbound);
			bool isSubscribed(const std::string& szTopic);
			bool IsUpgradeOriginAllowed(const WebsocketUpgradeInfo& info) const;
			bool IsSessionEnded(bool bCheckStore);
			bool GetValidStoredSession(WebEmStoredSession& stored) const;
			bool CloseAfterReply(uint16_t code, const std::string& reason);
			std::map<std::string, bool> m_subscribed_topics;
			std::map<uint64_t, bool> m_subscribed_devices;
			std::mutex m_subscribe_mutex;
			std::mutex m_subscribed_devices_mutex;
			std::atomic<bool> m_device_updates_active = true;

			void SendDateTime();
			void ProcessDeviceUpdates(const std::vector<uint64_t>& deviceIndices);
			void ProcessSceneUpdate(uint64_t SceneRowIdx);
			void Do_Work();
			std::shared_ptr<std::thread> m_thread;
			std::atomic<bool> m_started = false;
			std::atomic<bool> m_stop_requested = false;
			std::mutex m_pending_mutex;
			std::condition_variable m_pending_cv;
			std::set<uint64_t> m_pending_device_updates;
			std::set<uint64_t> m_pending_scene_updates;

			// Close handling. m_close_fn comes from OnUpgrade and works from any
			// thread; it holds only a weak reference to the connection, so calling it
			// after the connection is gone does nothing. m_close_code/m_close_reason
			// are the status for a close caused by Handle() returning false.
			mutable std::mutex m_close_mutex;
			std::function<void(uint16_t code, const std::string& reason)> m_close_fn;
			uint16_t m_close_code = 0;
			std::string m_close_reason;
			std::atomic<bool> m_close_requested = false;

			// When the session store last confirmed a session that is not in memory,
			// used by the worker thread and the io thread.
			std::atomic<time_t> m_store_verified_at = 0;
		};

	} // namespace server
} // namespace http
