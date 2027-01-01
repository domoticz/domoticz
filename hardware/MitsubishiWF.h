#pragma once

#include "DomoticzHardware.h"
#include "hardwaretypes.h"
#include "CounterHelper.h"
#include <mutex>

namespace Json
{
	class Value;
} // namespace Json

class MitsubishiWF : public CDomoticzHardwareBase
{
	struct _tAircoStatus
	{
		bool Operation = false;
		double PresetTemp = 0;
		uint8_t OperationMode = 1; //cool
		uint8_t AirFlow = 1; //fan mode
		uint8_t WindDirectionUD = 2; //middle
		uint8_t WindDirectionLR = 3; //center-center
		uint8_t Entrust = 0;
		bool CoolHotJudge = false;
		uint8_t ModelNr = 1;   // raw model number: 0=Sep2021, 1=Global2022, 2=HiEnd2023, 3=ZT2025, 64=FDT2023
		bool Vacant = false;
		uint8_t code = 0;

		std::string szErrorCode;

		bool bHaveOutdoorTemp = false;
		bool bHaveIndoorTemp = false;
		bool bHaveElectric = false;

		double OutdoorTemp = 0.F;
		double IndoorTemp = 0.F;
		double Electric_kWh_Used = 0.0;

		bool IsSelfCleanReset = false;
		bool IsSelfCleanOperation = false;

		double ConsumptionJson = -1.0;  // -1.0 = not present in response
		int LedStat = 0;               // 0=off, 1=on
		int AutoHeating = 0;           // 0=off, 1=on
		bool IsPresetTempAuto = false;
	};

public:
	MitsubishiWF(int ID, const std::string& IPAddress, unsigned short usIPPort = 51443, int PollInterval = 60);
	~MitsubishiWF() override = default;
	bool WriteToHardware(const char* pdata, unsigned char length) override;

	std::string m_szSoftwareVersion; // firmware version shown in the hardware list (firmType wireless/mcu)
private:
	bool StartHardware() override;
	bool StopHardware() override;
	void Do_Work();

	bool Execute_Command(const std::string& sCommand, std::string& sResult);
	bool Execute_CommandLocked(const std::string& sCommand, const Json::Value& contents, std::string& sResult, bool bUseV2); //caller must hold m_commandMutex

	void GetAircoStatus();
	bool GetDeviceInfoLocked(); //caller must hold m_commandMutex
	int AirconResultCode(const std::string& sResult); //result code of a command response; <0 when absent/unparseable
	bool HandleAircoStatus(const std::string& sResult);
	void TranslateAirconStat(const std::string& szStat, _tAircoStatus& aircoStatus);
	void ParseAirconStat(const _tAircoStatus& aircoStatus);

	bool SetPowerActive(const bool bActive);
	bool SetSetpoint(int idx, float temp);

	bool command_to_byte(const _tAircoStatus& aircon_stat, std::string& sResult);
	bool recieve_to_bytes(const _tAircoStatus& aircon_stat, std::string& sResult);
	bool SendAircoStatus(const _tAircoStatus& aircoStatus);

	void ParseModeSwitch(const uint8_t id, const char** vModes, const size_t cbModes, const int currentMode, const bool bButtons, std::string& sName);

	bool SetOperationMode(const int level);
	bool SetFanMode(const int level);
	bool SetSwingUpDownMode(const int level);
	bool SetSwingLeftRightMode(const int level);

	uint64_t UpdateValueInt(const char* ID, unsigned char unit, unsigned char devType, unsigned char subType, unsigned char signallevel, unsigned char batterylevel, int nValue,
		const char* sValue, std::string& devname, bool bUseOnOffAction = true, const std::string& user = "");
private:
	int m_poll_interval = 30;

	enum class eConnectionMethod { Unknown, Http, Https };
	eConnectionMethod m_method = eConnectionMethod::Unknown;

	std::string m_api_version = "1.0";
	std::string m_operator_id = "4529e305-8472-456f-95f5-8cc47dfb3851";
	std::string m_device_id = "1234567890ABCDEF";
	std::string m_airconId;

	// Firmware 010/142 and later only accept setAirconStat in a V2 envelope (apiVer 2.0, operatorId = the
	// unit MAC address, and an extra opemode field). Reads keep using the V1 envelope. m_mac holds the MAC
	// from getDeviceInfo and m_useV2writes remembers which envelope the unit accepted, so we do not have to
	// probe on every command.
	std::string m_mac;
	bool m_useV2writes = false;

	std::string m_szIPAddress;
	uint16_t m_usIPPort;

	std::mutex m_commandMutex; //the WF-RAC module cannot handle concurrent requests (poll thread vs. user commands)

	_tAircoStatus m_AircoStatus;

	CounterHelper m_kWhCounter;

	std::shared_ptr<std::thread> m_thread;
};
