#pragma once

#include <atomic>
#include <string>
#include "RFXNames.h"
#include "../hardware/hardwaretypes.h"
#include "Helper.h"
#include "../httpclient/UrlEncode.h"
#include "../httpclient/HTTPClient.h"

#define timer_resolution_hz 25

struct sqlite3;
struct sqlite3_stmt;

enum _eWindUnit
{
	WINDUNIT_MS = 0,
	WINDUNIT_KMH,
	WINDUNIT_MPH,
	WINDUNIT_Knots,
	WINDUNIT_Beaufort,
};

enum _eTempUnit
{
	TEMPUNIT_C = 0,
	TEMPUNIT_F,
};

enum _eWeightUnit
{
	WEIGHTUNIT_KG,
	WEIGHTUNIT_LB,
};

enum _eUsrVariableType
{
	USERVARTYPE_INTEGER = 0,
	USERVARTYPE_FLOAT,  // 1
	USERVARTYPE_STRING, // 2
	USERVARTYPE_DATE,   // 3 Date in format DD/MM/YYYY
	USERVARTYPE_TIME,   // 4 Time in 24 hr format HH:MM
};

enum _eTaskItemType
{
	TITEM_SWITCHCMD = 0,
	TITEM_EXECUTE_SCRIPT,
	TITEM_EMAIL_CAMERA_SNAPSHOT,
	TITEM_SEND_EMAIL,
	TITEM_SWITCHCMD_EVENT,
	TITEM_SWITCHCMD_SCENE,
	TITEM_GETURL,
	TITEM_EXECUTESHELLCOMMAND,
	TITEM_SEND_EMAIL_TO,
	TITEM_SET_VARIABLE,
	TITEM_SEND_SMS,
	TITEM_SEND_NOTIFICATION,
	TITEM_SET_SETPOINT,
	TITEM_SEND_IFTTT_TRIGGER,
	TITEM_UPDATEDEVICE,
	TITEM_CUSTOM_COMMAND,
	TITEM_CUSTOM_EVENT,
};

struct _tTaskItem
{
	_eTaskItemType _ItemType;
	float _DelayTime = 0.F;
	int _HardwareID = 0;
	int _OrgHardwareID = 0;
	uint64_t _idx = 0;
	std::string _ID;
	unsigned char _unit = 0;
	unsigned char _devType = 0;
	unsigned char _subType = 0;
	unsigned char _signallevel = 0;
	unsigned char _batterylevel = 0;
	int _switchtype = 0;
	int _nValue = 0;
	std::string _sValue;
	std::string _command;
	std::string _sUntil;
	std::string _sUser;
	int _level = 0;
	_tColor _Color;
	std::string _relatedEvent;
	timeval _DelayTimeBegin = { 0 };

	static _tTaskItem UpdateDevice(const float DelayTime, const uint64_t idx, const int nValue, const std::string &sValue, const int Protected, const bool bEventTrigger, const std::string &User)
	{
		_tTaskItem tItem;
		tItem._ItemType = TITEM_UPDATEDEVICE;
		tItem._DelayTime = DelayTime;
		tItem._idx = idx;
		tItem._nValue = nValue;
		tItem._sValue = sValue;
		tItem._HardwareID = Protected;
		tItem._switchtype = bEventTrigger ? 1 : 0;
		tItem._sUser = User;
		if (DelayTime)
			getclock(&tItem._DelayTimeBegin);
		return tItem;
	}

	static _tTaskItem SwitchLight(const float DelayTime, const uint64_t idx, const int HardwareID, const char *ID, const unsigned char unit, const unsigned char devType,
				      const unsigned char subType, const int switchtype, const unsigned char signallevel, const unsigned char batterylevel, const int nValue, const char *sValue,
				      const std::string &User)
	{
		_tTaskItem tItem;
		tItem._ItemType = TITEM_SWITCHCMD;
		tItem._DelayTime = DelayTime;
		tItem._idx = idx;
		tItem._HardwareID = HardwareID;
		tItem._ID = ID;
		tItem._unit = unit;
		tItem._devType = devType;
		tItem._subType = subType;
		tItem._signallevel = signallevel;
		tItem._batterylevel = batterylevel;
		tItem._switchtype = switchtype;
		tItem._nValue = nValue;
		tItem._sValue = sValue;
		tItem._sUser = User;
		if (DelayTime)
			getclock(&tItem._DelayTimeBegin);
		return tItem;
	}
	static _tTaskItem ExecuteScript(const float DelayTime, const std::string &ScriptPath, const std::string &ScriptParams)
	{
		_tTaskItem tItem;
		tItem._ItemType = TITEM_EXECUTE_SCRIPT;
		tItem._DelayTime = DelayTime;
		tItem._ID = ScriptPath;
		tItem._sValue = ScriptParams;
		if (DelayTime)
			getclock(&tItem._DelayTimeBegin);
		return tItem;
	}
	static _tTaskItem EmailCameraSnapshot(const float DelayTime, const std::string &CamIdx, const std::string &Subject)
	{
		_tTaskItem tItem;
		tItem._ItemType = TITEM_EMAIL_CAMERA_SNAPSHOT;
		tItem._DelayTime = DelayTime;
		tItem._ID = CamIdx;
		tItem._sValue = Subject;
		if (DelayTime)
			getclock(&tItem._DelayTimeBegin);
		return tItem;
	}
	static _tTaskItem SendEmail(const float DelayTime, const std::string &Subject, const std::string &Body)
	{
		_tTaskItem tItem;
		tItem._ItemType = TITEM_SEND_EMAIL;
		tItem._DelayTime = DelayTime;
		tItem._ID = Subject;
		tItem._sValue = Body;
		if (DelayTime)
			getclock(&tItem._DelayTimeBegin);
		return tItem;
	}
	static _tTaskItem SendEmailTo(const float DelayTime, const std::string &Subject, const std::string &Body, const std::string &To)
	{
		_tTaskItem tItem;
		tItem._ItemType = TITEM_SEND_EMAIL_TO;
		tItem._DelayTime = DelayTime;
		tItem._ID = Subject;
		tItem._sValue = Body;
		tItem._command = To;
		if (DelayTime)
			getclock(&tItem._DelayTimeBegin);
		return tItem;
	}
	static _tTaskItem SendSMS(const float DelayTime, const std::string &Subject)
	{
		_tTaskItem tItem;
		tItem._ItemType = TITEM_SEND_SMS;
		tItem._DelayTime = DelayTime;
		tItem._ID = Subject;
		if (DelayTime)
			getclock(&tItem._DelayTimeBegin);
		return tItem;
	}
	static _tTaskItem SendIFTTTTrigger(const float DelayTime, const std::string &EventID, const std::string &Value1, const std::string &Value2, const std::string &Value3)
	{
		_tTaskItem tItem;
		tItem._ItemType = TITEM_SEND_IFTTT_TRIGGER;
		tItem._DelayTime = DelayTime;
		tItem._ID = EventID;
		tItem._command = Value1 + "!#" + Value2 + "!#" + Value3;
		if (DelayTime)
			getclock(&tItem._DelayTimeBegin);
		return tItem;
	}
	static _tTaskItem SwitchLightEvent(const float DelayTime, const uint64_t idx, const std::string &Command, const int Level, const _tColor Color, const std::string &eventName,
					   const std::string &User)
	{
		_tTaskItem tItem;
		tItem._ItemType = TITEM_SWITCHCMD_EVENT;
		tItem._DelayTime = DelayTime;
		tItem._idx = idx;
		tItem._command = Command;
		tItem._level = Level;
		tItem._Color = Color;
		tItem._relatedEvent = eventName;
		tItem._sUser = User;
		if (DelayTime)
			getclock(&tItem._DelayTimeBegin);
		return tItem;
	}
	static _tTaskItem SwitchSceneEvent(const float DelayTime, const uint64_t idx, const std::string &Command, const std::string &eventName, const std::string &User)
	{
		_tTaskItem tItem;
		tItem._ItemType = TITEM_SWITCHCMD_SCENE;
		tItem._DelayTime = DelayTime;
		tItem._idx = idx;
		tItem._command = Command;
		tItem._relatedEvent = eventName;
		tItem._sUser = User;
		if (DelayTime)
			getclock(&tItem._DelayTimeBegin);
		return tItem;
	}
	static _tTaskItem GetHTTPPage(const float DelayTime, const std::string &URL, const std::string & /*eventName*/)
	{
		return GetHTTPPage(DelayTime, URL, "", HTTPClient::HTTP_METHOD_GET, "", "");
	}
	static _tTaskItem ExecuteShellCommand(const float DelayTime, const std::string &command, const std::string &trigger, int timeout, const std::string &path)
	{
		_tTaskItem tItem;
		tItem._ItemType = TITEM_EXECUTESHELLCOMMAND;
		tItem._DelayTime = DelayTime;
		tItem._sValue = command;
		tItem._sUser= path;
		tItem._nValue= timeout;
		tItem._ID = trigger;
		if (DelayTime)
			getclock(&tItem._DelayTimeBegin);
		return tItem;
	}
	static _tTaskItem GetHTTPPage(const float DelayTime, const std::string &URL, const std::string &extraHeaders, const HTTPClient::_eHTTPmethod method, const std::string &postData,
				      const std::string &trigger)
	{
		_tTaskItem tItem;
		tItem._ItemType = TITEM_GETURL;
		tItem._DelayTime = DelayTime;
		tItem._sValue = URL;
		tItem._switchtype = method;
		tItem._relatedEvent = extraHeaders;
		tItem._command = postData;
		tItem._ID = trigger;
		if (DelayTime)
			getclock(&tItem._DelayTimeBegin);
		return tItem;
	}
	static _tTaskItem SetVariable(const float DelayTime, const uint64_t idx, const std::string &varvalue, const bool eventtrigger)
	{
		_tTaskItem tItem;
		tItem._ItemType = TITEM_SET_VARIABLE;
		tItem._DelayTime = DelayTime;
		tItem._idx = idx;
		tItem._sValue = varvalue;
		tItem._nValue = (eventtrigger == true) ? 1 : 0;
		if (DelayTime)
			getclock(&tItem._DelayTimeBegin);
		return tItem;
	}
	static _tTaskItem SendNotification(const float DelayTime, const std::string &Subject, const std::string &Body, const std::string &ExtraData, const int Priority, const std::string &Sound,
					   const std::string &SubSystem)
	{
		_tTaskItem tItem;
		tItem._ItemType = TITEM_SEND_NOTIFICATION;
		tItem._DelayTime = DelayTime;
		tItem._idx = Priority;
		tItem._command = Subject + "!#" + Body + "!#" + ExtraData + "!#" + Sound + "!#" + SubSystem;
		if (DelayTime)
			getclock(&tItem._DelayTimeBegin);
		return tItem;
	}
	static _tTaskItem SetSetPoint(const float DelayTime, const uint64_t idx, const std::string &varvalue, const std::string &mode = std::string(), const std::string &until = std::string(), const std::string& User = std::string())
	{
		_tTaskItem tItem;
		tItem._ItemType = TITEM_SET_SETPOINT;
		tItem._DelayTime = DelayTime;
		tItem._idx = idx;
		tItem._sValue = varvalue;
		tItem._command = mode;
		tItem._sUntil = until;
		tItem._sUser = User;

		if (DelayTime)
			getclock(&tItem._DelayTimeBegin);
		return tItem;
	}
	static _tTaskItem CustomCommand(const float DelayTime, const uint64_t idx, const std::string &cmdstr)
	{
		_tTaskItem tItem;
		tItem._ItemType = TITEM_CUSTOM_COMMAND;
		tItem._DelayTime = DelayTime;
		tItem._idx = idx;
		tItem._command = cmdstr;
		if (DelayTime)
			getclock(&tItem._DelayTimeBegin);
		return tItem;
	}
	static _tTaskItem CustomEvent(const float DelayTime, const std::string &namestr, const std::string &parameterstr)
	{
		_tTaskItem tItem;
		tItem._ItemType = TITEM_CUSTOM_EVENT;
		tItem._DelayTime = DelayTime;
		tItem._ID = namestr;
		tItem._sValue = parameterstr;
		if (DelayTime)
			getclock(&tItem._DelayTimeBegin);
		return tItem;
	}
};

class CSQLHelper : public StoppableTask
{
public:
	CSQLHelper();
	~CSQLHelper();

	void SetDatabaseName(const std::string &DBName);
	const std::string &GetDatabaseName() const { return m_dbase_name; }
	void SetJournalMode(const std::string &mode);

	bool OpenDatabase();
	void CloseDatabase();

	bool BackupDatabase(const std::string &OutputFile);
	/// Is this a database this version can restore? Logs why not.
	bool IsRestorableDatabase(const std::string& sourceFilePath);
	bool RestoreDatabaseFromFile(const std::string &sourceFilePath);

	// Validates that a string is a real YYYY-MM-DD calendar date. Public so callers
	// outside CSQLHelper (e.g. the MCP server) can validate date arguments.
	bool CheckDateSQL(const std::string &sDate);

	// Returns DeviceRowID
	uint64_t UpdateValue(int HardwareID, int OrgHardwareID, const char *ID, unsigned char unit, unsigned char devType, unsigned char subType, unsigned char signallevel, unsigned char batterylevel, int nValue,
			     std::string &devname, const bool bUseOnOffAction, const char *User = nullptr);
	uint64_t UpdateValue(int HardwareID, int OrgHardwareID, const char *ID, unsigned char unit, unsigned char devType, unsigned char subType, unsigned char signallevel, unsigned char batterylevel,
			     const char *sValue, std::string &devname, const bool bUseOnOffAction, const char* User = nullptr);
	uint64_t UpdateValue(int HardwareID, int OrgHardwareID, const char *ID, unsigned char unit, unsigned char devType, unsigned char subType, unsigned char signallevel, unsigned char batterylevel, int nValue,
			     const char *sValue, std::string &devname, const bool bUseOnOffAction, const char* User = nullptr);
	uint64_t UpdateValueLighting2GroupCmd(int HardwareID, const char *ID, unsigned char unit, unsigned char devType, unsigned char subType, unsigned char signallevel, unsigned char batterylevel,
					      int nValue, const char *sValue, std::string &devname, const bool bUseOnOffAction, const char* User = nullptr);
	uint64_t UpdateValueHomeConfortGroupCmd(int HardwareID, const char *ID, unsigned char unit, unsigned char devType, unsigned char subType, unsigned char signallevel, unsigned char batterylevel,
						int nValue, const char *sValue, std::string &devname, const bool bUseOnOffAction, const char* User = nullptr);

	bool UpdateLastUpdate(const int64_t idx);
	bool UpdateLastUpdate(const std::string& sidx);

	uint64_t GetDeviceIndex(int HardwareID, int OrgHardwareID, const std::string &ID, unsigned char unit, unsigned char devType, unsigned char subType, std::string &devname);

	uint64_t InsertDevice(const int HardwareID, const int OrgHardwareID, const char *ID, const unsigned char unit, const unsigned char devType, const unsigned char subType, const int switchType, const int nValue, const char *sValue,
			      const std::string &devname, const unsigned char signallevel = 12, const unsigned char batterylevel = 255, const int used = 0);

	bool GetLastValue(int HardwareID, const char *DeviceID, unsigned char unit, unsigned char devType, unsigned char subType, int &nvalue, std::string &sValue, struct tm &LastUpdateTime);

	void Lighting2GroupCmd(const std::string &ID, unsigned char subType, unsigned char GroupCmd);
	void HomeConfortGroupCmd(const std::string &ID, unsigned char subType, unsigned char GroupCmd);
	void GeneralSwitchGroupCmd(const std::string &ID, unsigned char subType, unsigned char GroupCmd);

	void GetAddjustment(int HardwareID, const char *ID, unsigned char unit, unsigned char devType, unsigned char subType, float &AddjValue, float &AddjMulti);
	void GetAddjustment2(int HardwareID, const char *ID, unsigned char unit, unsigned char devType, unsigned char subType, float &AddjValue, float &AddjMulti);

	// Looks up the device's Calibration tab values and returns sValue with them applied (see
	// ApplyDeviceCalibration). For ingest paths that need the calibrated value for something besides the
	// database write (e.g. a notification check) while the database write itself goes through
	// UpdateValueInt with the raw value, so calibration is not applied twice.
	std::string GetCalibratedValue(int HardwareID, const char *ID, unsigned char unit, unsigned char devType, unsigned char subType, const std::string &sValue);

	void GetMeterType(int HardwareID, const char *ID, unsigned char unit, unsigned char devType, unsigned char subType, int &meterType);

	void DeleteDateRange(const char *ID, const std::string &fromDate, const std::string &toDate);
	void DeleteDataPoint(const char *ID, const std::string &Date);

	void UpdateRFXCOMHardwareDetails(int HardwareID, int msg1, int msg2, int msg3, int msg4, int msg5, int msg6);

	void UpdatePreferencesVar(const std::string &Key, const std::string &sValue);
	void UpdatePreferencesVar(const std::string &Key, int nValue);
	void UpdatePreferencesVar(const std::string &Key, int nValue, const std::string &sValue);
	bool GetPreferencesVar(const std::string &Key, int &nValue, std::string &sValue);
	bool GetPreferencesVar(const std::string &Key, int &nValue);
	bool GetPreferencesVar(const std::string &Key, std::string &sValue);

	int GetLastBackupNo(const char *Key, int &nValue);
	void SetLastBackupNo(const char *Key, int nValue);

	bool HasTimers(uint64_t Idx);
	bool HasTimers(const std::string &Idx);
	bool HasSceneTimers(uint64_t Idx);
	bool HasSceneTimers(const std::string &Idx);

	void CheckSceneStatus(uint64_t Idx);
	void CheckSceneStatus(const std::string &Idx);
	void CheckSceneStatusWithDevice(uint64_t DevIdx);
	void CheckSceneStatusWithDevice(const std::string &DevIdx);

	void ScheduleShortlog();
	void CleanupShortLog();
	void ScheduleDay();

	void ClearShortLog();
	int PruneUnusedSensorLogs();
	void VacuumDatabase();
	bool FixKwhCounterSpikes(uint64_t idx, double max_daily_kwh, bool dry_run, std::vector<std::string>& results);
	int SanitizeCalendarData(uint64_t idx);
	bool SpreadCounterSpike(uint64_t idx, const std::string& sdate, std::vector<std::string>& results);
	void OptimizeDatabase(sqlite3 *dbase);
	void DeleteHardware(const std::string &idx);

	void DeleteCamera(const std::string &idx);

	void DeletePlan(const std::string &idx);

	void DeleteEvent(const std::string &idx);

	void DeleteDevices(const std::string &idx);
	void DeleteScenes(const std::string &idx);

	bool DoesSceneByNameExits(const std::string &SceneName);

	void AddTaskItem(const _tTaskItem &tItem, bool cancelItem = false);

	void EventsGetTaskItems(std::vector<_tTaskItem> &currentTasks);

	void SetUnitsAndScale();

	void CheckDeviceTimeout();
	void CheckBatteryLow();

	bool HandleOnOffAction(bool bIsOn, const std::string &OnAction, const std::string &OffAction);

	std::vector<std::vector<std::string>> safe_query(const char *fmt, ...);
	std::vector<std::vector<std::string>> safe_queryBlob(const char *fmt, ...);
	std::vector<std::vector<std::string>> unsafe_query(const std::string& szQuery);

	void safe_exec_no_return(const char *fmt, ...);
	int safe_exec_changes(const char *fmt, ...);
	bool safe_UpdateBlobInTableWithID(const std::string &Table, const std::string &Column, const std::string &sID, const std::string &BlobData);
	bool DoesColumnExistsInTable(const std::string &columnname, const std::string &tablename);

	bool AddUserVariable(const std::string &varname, _eUsrVariableType eVartype, const std::string &varvalue, std::string &errorMessage);
	bool AddUserVariableEx(const std::string& varname, _eUsrVariableType eVartype, const std::string& varvalue, bool eventtrigger, std::string& errorMessage);
	bool UpdateUserVariable(const std::string& idx, const std::string& varname, _eUsrVariableType eVartype, const std::string& varvalue, bool eventtrigger, std::string& errorMessage);
	bool UpdateUserVariable(const std::string& varname, _eUsrVariableType eVartype, const std::string& varvalue, bool eventtrigger, std::string& errorMessage);
	void DeleteUserVariable(const std::string &idx);
	bool GetUserVariable(const std::string &varname, _eUsrVariableType eVartype, std::string &varvalue);
	bool CheckUserVariable(_eUsrVariableType eVartype, const std::string &varvalue, std::string &errorMessage);

	uint64_t CreateDevice(int HardwareID, int SensorType, int SensorSubType, std::string &devname, unsigned long nid, const std::string &soptions, const std::string &userName);

	void UpdateDeviceValue(const char *FieldName, const std::string &Value, const std::string &Idx);
	void UpdateDeviceValue(const char *FieldName, int Value, const std::string &Idx);
	void UpdateDeviceValue(const char *FieldName, float Value, const std::string &Idx);
	void UpdateDeviceName(const std::string &Idx, const std::string &Name);

	bool GetPreferencesVar(const std::string &Key, double &Value);
	void UpdatePreferencesVar(const std::string &Key, double Value);
	void DeletePreferencesVar(const std::string &Key);
	void AllowNewHardwareTimer(int iTotMinutes);

	bool InsertCustomIconFromZip(const std::string &szZip, std::string &ErrorMessage);
	uint64_t InsertCustomIconFromZipFile(const std::string &szZipFile, std::string &ErrorMessage);

	std::map<std::string, std::string> BuildDeviceOptions(const std::string &options, bool decode = true);
	std::map<std::string, std::string> GetDeviceOptions(const std::string &idx);
	std::string FormatDeviceOptions(const std::map<std::string, std::string> &optionsMap);
	bool SetDeviceOptions(uint64_t idx, const std::map<std::string, std::string> &options);

	float GetCounterDivider(int metertype, int dType, float DefaultValue);

	bool CalcMeterPrice(const uint64_t idx, const float divider, const char* szDateStart, const char* szDateEnd, float &price);
	bool GetInternalEnergyTariffs(float& priceT1, float& priceT2, float& priceR1, float& priceR2);
	bool CalcMultiMeterPrice(const uint64_t idx, const float divider, const char* szDateStart, const char* szDateEnd, float& price);
	bool TransferDevice(const std::string& sOldIdx, const std::string&  sNewIdx);

	// Dashboard 2.0 layout persistence
	bool GetDashboardLayouts(int userid, Json::Value& result);
	bool GetDashboardLayout(int userid, const std::string& layoutid, Json::Value& result);
	bool SaveDashboardLayout(int userid, const std::string& layoutid, const std::string& name, bool isDefault, const std::string& layout_json);
	bool DeleteDashboardLayout(int userid, const std::string& layoutid);
	bool CopyDashboardLayout(int userid, const std::string& srcid, const std::string& newid, const std::string& newname);

	// Deletes a user and all rows in tables keyed by that user's ID (SharedDevices, DashboardLayouts,
	// ThemeSettings), so a future user cannot inherit them if the rowid gets reused.
	bool DeleteUser(const std::string& idx);

	// Access Tokens
	struct _tAccessToken {
		unsigned long ID = 0;
		std::string Name;
		int Rights = 0;        // 0=Viewer, 1=Switcher, 2=Admin
		time_t Expiry = 0;     // epoch, 0=never
		std::string TokenHash; // SHA-256 hex of raw JWT
		std::string CreatedAt;
		std::string LastUpdate;
	};

	std::vector<_tAccessToken> GetAccessTokens();
	bool GetAccessToken(unsigned long ID, _tAccessToken& token);
	bool CreateAccessToken(const std::string& name, int rights, time_t expiry, const std::string& tokenHash, unsigned long& outID);
	bool DeleteAccessToken(unsigned long ID);
public:
	std::string m_LastSwitchID; // for learning command
	std::string m_UniqueID;
	uint64_t m_LastSwitchRowID;
	_eWindUnit m_windunit;
	std::string m_windsign;
	float m_windscale;
	_eTempUnit m_tempunit;
	_eWeightUnit m_weightunit;
	std::string m_tempsign;
	std::string m_weightsign;
	std::string m_currencysign;
	float m_tempscale;
	float m_weightscale;
	bool m_bAcceptNewHardware;
	bool m_bAllowWidgetOrdering;
	int m_ActiveTimerPlan;
	bool m_bEnableEventSystem;
	bool m_bEnableEventSystemFullURLLog;
	int m_ShortLogInterval;
	bool m_bShortLogAddOnlyNewValues;
	bool m_bLogUnusedSensors;
	std::atomic<int> m_PriceResolution;
	bool m_bLogEventScriptTrigger;
	bool m_bDisableDzVentsSystem;
	double m_max_kwh_usage;
	std::map<uint64_t, float> m_actual_prices;

private:
	std::mutex m_executeThreadMutex;
	// timed_mutex: query() and safe_UpdateBlobInTableWithID() use try_lock_for(5min) so the
	// single-threaded web server io_context never hangs indefinitely. All other lock sites
	// use a blocking lock_guard, which is intentional (shutdown, admin/bulk operations).
	std::timed_mutex m_sqlQueryMutex;
	sqlite3 *m_dbase;
	std::string m_dbase_name;
	std::string m_journal_mode;
	unsigned char m_sensortimeoutcounter;
	std::map<uint64_t, int> m_timeoutlastsend;
	std::map<uint64_t, int> m_batterylowlastsend;
	bool m_bAcceptHardwareTimerActive;
	float m_iAcceptHardwareTimerCounter;
	bool m_bPreviousAcceptNewHardware;

	std::vector<_tTaskItem> m_background_task_queue;
	std::shared_ptr<std::thread> m_thread;
	std::mutex m_background_task_mutex;
	bool StartThread();
	void StopThread();
	void Do_Work();
	bool CopyFileBinary(const std::string &src, const std::string &dst);
#ifndef WIN32
	void ManageExecuteScriptTimeout(std::string szCommand, int pid, int timeout, bool *stillRunning, bool *timeoutOccurred);
#endif
	void PerformThreadedAction(const _tTaskItem &tItem);
	bool SwitchLightFromTasker(const std::string &idx, const std::string &switchcmd, const std::string &level, const std::string &color, const std::string &User);
	bool SwitchLightFromTasker(uint64_t idx, const std::string &switchcmd, int level, _tColor color, const std::string &User);

	void FixDaylightSavingTableSimple(const std::string &TableName);
	void FixDaylightSaving();

	void RefreshActualPrices();

	// Returns DeviceRowID
	uint64_t UpdateValueInt(const int HardwareID, const int OrgHardwareID, const char *ID, const unsigned char unit, const unsigned char devType, const unsigned char subType, const unsigned char signallevel, const unsigned char batterylevel, const int nValue,
				const char *sValue, std::string &devname, const bool bUseOnOffAction, const char* User = nullptr);

	uint64_t UpdateManagedValueInt(int HardwareID, int OrgHardwareID, const char* ID, unsigned char unit, unsigned char devType, unsigned char subType, unsigned char signallevel, unsigned char batterylevel, int nValue,
		const char* sValue, std::string& devname, bool bUseOnOffAction, const char* User = nullptr);

	// Applies the device Calibration tab (AddjValue/AddjMulti/AddjValue2/AddjMulti2) to sValue for the
	// devType/subType combinations that support it, so every ingest path (RFXCom, MQTT, Python plugins,
	// dzVents, the JSON API, ...) gets the same calibration instead of only the paths that historically
	// applied it by hand. Devices/fields not covered here are returned unchanged.
	std::string ApplyDeviceCalibration(unsigned char devType, unsigned char subType, float AddjValue, float AddjMulti, float AddjValue2, float AddjMulti2, const std::string &sValue) const;

	bool UpdateCalendarMeter(int HardwareID, const char *DeviceID, unsigned char unit, unsigned char devType, unsigned char subType, bool shortLog, bool multiMeter, const char *date,
				 int64_t value1 = 0, int64_t value2 = 0, int64_t value3 = 0, int64_t value4 = 0, int64_t value5 = 0, int64_t value6 = 0, int64_t counter1 = 0,
				 int64_t counter2 = 0, int64_t counter3 = 0, int64_t counter4 = 0);

	void CheckAndUpdateDeviceOrder();
	void CheckAndUpdateSceneDeviceOrder();

	void CleanupLightSceneLog();

	void UpdateTemperatureLog();
	void UpdateRainLog();
	void UpdateWindLog();
	void UpdateUVLog();
	void UpdateMeter();
	void UpdateMultiMeter();
	void UpdatePercentageLog();
	void UpdateFanLog();
	bool CalendarEntryExists(const char *szTable, uint64_t DeviceRowID, const char *szDate);
	void AddCalendarTemperature();
	void AddCalendarUpdateRain();
	void AddCalendarUpdateWind();
	void AddCalendarUpdateUV();
	void AddCalendarUpdateMeter();
	void AddCalendarUpdateMultiMeter();
	void AddCalendarUpdatePercentage();
	void AddCalendarUpdateFan();
	bool CheckDate(const std::string &sDate, int &d, int &m, int &y);
	bool CheckDateTimeSQL(const std::string &sDateTime);
	bool CheckTime(const std::string &sTime);
	void SendUpdateInt(const std::string& Idx);

	void CorrectOffDelaySwitchStates();

	std::vector<std::vector<std::string>> query(const std::string &szQuery);
	std::vector<std::vector<std::string>> queryBlob(const std::string &szQuery);
};

extern CSQLHelper m_sql;
