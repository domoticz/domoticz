/**
 * SolarEdge API & Web Portal Hardware Driver v2.0
 *
 * Author: GizMoCuz
 *
 * Credits:
 *   - AndrewTapp / solaredgeoptimizers (Home Assistant integration)
 *     Reference implementation for SolarEdge web portal protocol
 *   - Claude (Anthropic) - AI-assisted development
 */

#pragma once

#include "DomoticzHardware.h"
#include "CounterHelper.h"
#include <deque>
#include <map>
#include <string>

namespace Json
{
	class Value;
} // namespace Json

class SolarEdgeAPI : public CDomoticzHardwareBase
{
	struct _tInverterSettings
	{
		std::string name;
		std::string manufacturer;
		std::string model;
		std::string SN;
	};

	struct _tOptimizerInfo
	{
		std::string reporterId; // device identity (serial, falling back to properties.identifier or uuid)
		std::string serialNumber; // full serial as reported by the layout, used to match playback data
		std::string displayName;
		std::string inverterName;
		int stringNodeId = -1;
		int inverterNodeId = -1;
		int nodeId; // unique node ID starting at 300
	};

	struct _tWebNodeInfo
	{
		std::string reporterId; // device identity (serial, falling back to properties.identifier or uuid)
		std::string displayName;
		int nodeId;
	};

public:
	SolarEdgeAPI(int ID, const std::string& APIKey, const std::string& Password, const std::string& Extra, int Mode1, int Mode2);
	~SolarEdgeAPI() override = default;
	bool WriteToHardware(const char* pdata, unsigned char length) override;
	std::string m_szSoftwareVersion;

private:
	bool StartHardware() override;
	bool StopHardware() override;
	void Do_Work();
	bool GetSite();
	void GetBatteryFromInventory();
	void GetInverters();
	void GetInverterTelemetry();
	int getSunRiseSunSetMinutes(bool bGetSunRise);
	bool isDaylightWindow();
	void ResetPowerValues();

	void GetBatteryDetails();
	void GetOverview();
	void GetSiteEnergyTotals();

	// Monitoring API v2 authentication: either a static Fleet Access API key (X-API-Key),
	// or, when no Fleet key is configured, OAuth2 Site Access (Authorization: Bearer ...)
	// for accounts that only have homeowner-level access to their own site.
	bool ApiUsesOAuth() const;
	std::string BuildApiAuthHeader() const;
	bool ApiGet(const std::string& sURL, const std::vector<std::string>& ExtraHeaders, std::string& sResult, std::vector<std::string>& vHeaderData);
	bool ApiRequestsAllowed();
	bool ApiEnsureLoggedIn();
	bool ApiAutoAuthorize();
	bool ApiExchangeAuthCode();
	bool ApiRefreshToken();
	std::string GetApiTokenPrefKey() const;
	bool LoadApiRefreshToken();
	void StoreApiRefreshToken();

	// Web portal OAuth2 (PKCE) authentication
	bool WebEnsureLoggedIn();
	bool WebLogin();
	bool WebRefreshToken();
	bool WebExchangeSession(const std::string& tokenJsonBody);
	std::string GetWebTokenPrefKey() const;
	bool LoadWebRefreshToken();
	void StoreWebRefreshToken();
	bool ParseLoginForm(const std::string& html, std::string& formAction, std::map<std::string, std::string>& fields) const;
	std::string GetCookieValue(const std::string& name) const;

	// Web portal methods
	bool GetLayoutFromAPI(Json::Value& json_output);
	bool GetSiteLayout();
	void WalkLayoutNode(const Json::Value& node, const std::string& inverterName, int inverterNodeId, int stringNodeId, int& inverterIndex, int& stringIndex, int& optimizerNodeBase);
	void GetOptimizerData();

private:
	int m_SiteID;
	std::string m_APIKey;
	std::vector<_tInverterSettings> m_inverters;

	// Monitoring API v2: OAuth2 Site Access (used only when m_APIKey is empty)
	std::string m_ApiClientId;
	std::string m_ApiClientSecret;
	std::string m_ApiAuthCode; // one-time authorization code (or callback URL), consumed on first use
	std::string m_ApiAccessToken;
	std::string m_ApiRefreshToken;
	time_t m_ApiNextRefreshTs = 0;
	time_t m_ApiAuthRetryTs = 0; // no new authorization attempt before this time (after a failure)
	bool m_bApiAuthBlocked = false; // credentials or authorization code rejected; wait for a settings change

	// Monitoring API rate limit
	time_t m_ApiPauseUntil = 0; // set after HTTP 429 Too Many Requests
	std::deque<time_t> m_ApiRecentCalls; // request times within the last minute

	double m_totalActivePower;
	double m_totalEnergy;

	bool m_bPollBattery = true;

	// How often the Monitoring API is polled. The free Monitoring API v2 plan only allows a limited
	// number of credits per month, so this is configurable: a longer interval uses fewer credits.
	int m_PollIntervalSec = 15 * 60;

	std::string m_WebUsername;
	std::string m_WebPassword;
	std::string m_WebSiteID;
	bool m_bPollOptimizers = false;

	std::string m_WebAccessToken;
	std::string m_WebRefreshToken;
	time_t m_WebNextRefreshTs = 0;

	// Web portal state
	std::vector<_tOptimizerInfo> m_optimizers;
	std::vector<_tWebNodeInfo> m_webInverters;
	std::vector<_tWebNodeInfo> m_webStrings;
	std::map<int, CounterHelper> m_counterHelpers;

	bool m_bWasInDaylightWindow = true;
	std::vector<double> m_lastInverterEnergy;

	std::shared_ptr<std::thread> m_thread;
};
