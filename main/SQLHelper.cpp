#include "stdafx.h"
#include "SQLHelper.h"
#include <iostream>	 /* standard I/O functions						 */
#include <string>
#include <cstdlib>
#ifdef WIN32
#include <tchar.h>
#else
#include <sys/wait.h>
#endif
#include <sys/types.h>
#include <iomanip>
#include "RFXtrx.h"
#include "RFXNames.h"
#include "Helper.h"
#include "Logger.h"
#include "mainworker.h"
#include "../main/json_helper.h"
#include <sqlite3.h>
#include "../hardware/hardwaretypes.h"
#include "../hardware/DomoticzTCP.h"
#include "../smtpclient/SMTPClient.h"
#include "../push/InfluxPush.h"
#include "WebServerHelper.h"
#include <libwebem/Base64.h>
#include <libwebem/cWebem.h>
#include "clx_unzip.h"
#include "../notifications/NotificationHelper.h"
#include "IFTTT.h"
#include "KWHStats.h"
#include "ThemeSettings.h"
#ifdef ENABLE_PYTHON
#include "../hardware/plugins/Plugins.h"
#endif

#ifndef WIN32
#include <sys/stat.h>
#include <unistd.h>
#include <sys/types.h>
#include <pwd.h>
#else
#include "../msbuild/WindowsHelper.h"
#endif
#define __STDC_FORMAT_MACROS
#include <inttypes.h>

#define DB_VERSION 184

#define DEFAULT_ADMINUSER "admin"
#define DEFAULT_ADMINPWD "domoticz"

extern http::server::CWebServerHelper m_webservers;
extern std::string szWWWFolder;
extern std::string szAppVersion;

constexpr auto sqlCreateDeviceStatus =
"CREATE TABLE IF NOT EXISTS [DeviceStatus] ("
"[ID] INTEGER PRIMARY KEY, "
"[HardwareID] INTEGER NOT NULL, "
"[OrgHardwareID] INTEGER DEFAULT 0, "
"[DeviceID] VARCHAR(25) NOT NULL, "
"[Unit] INTEGER DEFAULT 0, "
"[Name] VARCHAR(100) DEFAULT Unknown, "
"[Used] INTEGER DEFAULT 0, "
"[Type] INTEGER NOT NULL, "
"[SubType] INTEGER NOT NULL, "
"[SwitchType] INTEGER DEFAULT 0, "
"[Favorite] INTEGER DEFAULT 0, "
"[SignalLevel] INTEGER DEFAULT 0, "
"[BatteryLevel] INTEGER DEFAULT 0, "
"[nValue] INTEGER DEFAULT 0, "
"[sValue] VARCHAR(200) DEFAULT null, "
"[LastUpdate] DATETIME DEFAULT (datetime('now','localtime')),"
"[Order] INTEGER BIGINT(10) default 0, "
"[AddjValue] FLOAT DEFAULT 0, "
"[AddjMulti] FLOAT DEFAULT 1, "
"[AddjValue2] FLOAT DEFAULT 0, "
"[AddjMulti2] FLOAT DEFAULT 1, "
"[StrParam1] VARCHAR(200) DEFAULT '', "
"[StrParam2] VARCHAR(200) DEFAULT '', "
"[LastLevel] INTEGER DEFAULT 0, "
"[Protected] INTEGER DEFAULT 0, "
"[CustomImage] INTEGER DEFAULT 0, "
"[Description] VARCHAR(200) DEFAULT '', "
"[Options] TEXT DEFAULT null, "
"[Color] TEXT DEFAULT NULL, "
// Declared last: the upgrade path appends it with ALTER TABLE, so both schemas match.
"[Icon] TEXT DEFAULT '');";

constexpr auto sqlCreateDeviceStatusTrigger =
"CREATE TRIGGER IF NOT EXISTS devicestatusupdate AFTER INSERT ON DeviceStatus\n"
"BEGIN\n"
"	UPDATE DeviceStatus SET [Order] = (SELECT MAX([Order]) FROM DeviceStatus)+1 WHERE DeviceStatus.ID = NEW.ID;\n"
"END;\n";

constexpr auto sqlCreateLightingLog =
"CREATE TABLE IF NOT EXISTS [LightingLog] ("
"[DeviceRowID] BIGINT(10) NOT NULL, "
"[nValue] INTEGER DEFAULT 0, "
"[sValue] VARCHAR(200), "
"[User] VARCHAR(100) DEFAULT (''), "
"[Date] DATETIME DEFAULT (datetime('now','localtime')));";

constexpr auto sqlCreateSceneLog =
"CREATE TABLE IF NOT EXISTS [SceneLog] ("
"[SceneRowID] BIGINT(10) NOT NULL, "
"[nValue] INTEGER DEFAULT 0, "
"[User] VARCHAR(100) DEFAULT (''), "
"[Date] DATETIME DEFAULT (datetime('now','localtime')));";

constexpr auto sqlCreatePreferences =
"CREATE TABLE IF NOT EXISTS [Preferences] ("
"[Key] VARCHAR(50) PRIMARY KEY, "
"[nValue] INTEGER DEFAULT 0, "
"[sValue] VARCHAR(200));";

constexpr auto sqlCreateRain =
"CREATE TABLE IF NOT EXISTS [Rain] ("
"[DeviceRowID] BIGINT(10) NOT NULL, "
"[Total] FLOAT NOT NULL, "
"[Rate] INTEGER DEFAULT 0, "
"[Date] DATETIME DEFAULT (datetime('now','localtime')));";

constexpr auto sqlCreateRain_Calendar =
"CREATE TABLE IF NOT EXISTS [Rain_Calendar] ("
"[DeviceRowID] BIGINT(10) NOT NULL, "
"[Total] FLOAT NOT NULL, "
"[Rate] INTEGER DEFAULT 0, "
"[Date] DATE NOT NULL);";

constexpr auto sqlCreateTemperature =
"CREATE TABLE IF NOT EXISTS [Temperature] ("
"[DeviceRowID] BIGINT(10) NOT NULL, "
"[Temperature] FLOAT NOT NULL, "
"[Chill] FLOAT DEFAULT 0, "
"[Humidity] INTEGER DEFAULT 0, "
"[Barometer] INTEGER DEFAULT 0, "
"[DewPoint] FLOAT DEFAULT 0, "
"[SetPoint] FLOAT DEFAULT 0, "
"[Date] DATETIME DEFAULT (datetime('now','localtime')));";

constexpr auto sqlCreateTemperature_Calendar =
"CREATE TABLE IF NOT EXISTS [Temperature_Calendar] ("
"[DeviceRowID] BIGINT(10) NOT NULL, "
"[Temp_Min] FLOAT NOT NULL, "
"[Temp_Max] FLOAT NOT NULL, "
"[Temp_Avg] FLOAT DEFAULT 0, "
"[Chill_Min] FLOAT DEFAULT 0, "
"[Chill_Max] FLOAT, "
"[Humidity] INTEGER DEFAULT 0, "
"[Barometer] INTEGER DEFAULT 0, "
"[DewPoint] FLOAT DEFAULT 0, "
"[SetPoint_Min] FLOAT DEFAULT 0, "
"[SetPoint_Max] FLOAT DEFAULT 0, "
"[SetPoint_Avg] FLOAT DEFAULT 0, "
"[Date] DATE NOT NULL);";

constexpr auto sqlCreateTimers =
"CREATE TABLE IF NOT EXISTS [Timers] ("
"[ID] INTEGER PRIMARY KEY, "
"[Active] BOOLEAN DEFAULT true, "
"[DeviceRowID] BIGINT(10) NOT NULL, "
"[Date] DATE DEFAULT 0, "
"[Time] TIME NOT NULL, "
"[Type] INTEGER NOT NULL, "
"[Cmd] INTEGER NOT NULL, "
"[Level] INTEGER DEFAULT 15, "
"[Color] TEXT DEFAULT NULL, "
"[UseRandomness] INTEGER DEFAULT 0, "
"[TimerPlan] INTEGER DEFAULT 0, "
"[Days] INTEGER NOT NULL, "
"[Month] INTEGER DEFAULT 0, "
"[MDay] INTEGER DEFAULT 0, "
"[Occurence] INTEGER DEFAULT 0);";

constexpr auto sqlCreateUV =
"CREATE TABLE IF NOT EXISTS [UV] ("
"[DeviceRowID] BIGINT(10) NOT NULL, "
"[Level] FLOAT NOT NULL, "
"[Date] DATETIME DEFAULT (datetime('now','localtime')));";

constexpr auto sqlCreateUV_Calendar =
"CREATE TABLE IF NOT EXISTS [UV_Calendar] ("
"[DeviceRowID] BIGINT(10) NOT NULL, "
"[Level] FLOAT, "
"[Date] DATE NOT NULL);";

constexpr auto sqlCreateWind =
"CREATE TABLE IF NOT EXISTS [Wind] ("
"[DeviceRowID] BIGINT(10) NOT NULL, "
"[Direction] FLOAT NOT NULL, "
"[Speed] INTEGER NOT NULL, "
"[Gust] INTEGER NOT NULL, "
"[Date] DATETIME DEFAULT (datetime('now','localtime')));";

constexpr auto sqlCreateWind_Calendar =
"CREATE TABLE IF NOT EXISTS [Wind_Calendar] ("
"[DeviceRowID] BIGINT(10) NOT NULL, "
"[Direction] FLOAT NOT NULL, "
"[Speed_Min] INTEGER NOT NULL, "
"[Speed_Max] INTEGER NOT NULL, "
"[Gust_Min] INTEGER NOT NULL, "
"[Gust_Max] INTEGER NOT NULL, "
"[Date] DATE NOT NULL);";

constexpr auto sqlCreateMultiMeter =
"CREATE TABLE IF NOT EXISTS [MultiMeter] ("
"[DeviceRowID] BIGINT(10) NOT NULL, "
"[Value1] BIGINT NOT NULL, "
"[Value2] BIGINT DEFAULT 0, "
"[Value3] BIGINT DEFAULT 0, "
"[Value4] BIGINT DEFAULT 0, "
"[Value5] BIGINT DEFAULT 0, "
"[Value6] BIGINT DEFAULT 0, "
"[Price] FLOAT DEFAULT 0, "
"[Date] DATETIME DEFAULT (datetime('now','localtime')));";

constexpr auto sqlCreateMultiMeter_Calendar =
"CREATE TABLE IF NOT EXISTS [MultiMeter_Calendar] ("
"[DeviceRowID] BIGINT(10) NOT NULL, "
"[Value1] BIGINT NOT NULL, "
"[Value2] BIGINT NOT NULL, "
"[Value3] BIGINT NOT NULL, "
"[Value4] BIGINT NOT NULL, "
"[Value5] BIGINT NOT NULL, "
"[Value6] BIGINT NOT NULL, "
"[Counter1] BIGINT DEFAULT 0, "
"[Counter2] BIGINT DEFAULT 0, "
"[Counter3] BIGINT DEFAULT 0, "
"[Counter4] BIGINT DEFAULT 0, "
"[Price] FLOAT DEFAULT 0, "
"[Date] DATETIME DEFAULT (datetime('now','localtime')));";

constexpr auto sqlCreateKWHStats =
"CREATE TABLE IF NOT EXISTS [KWHStats] ("
"[ID] INTEGER PRIMARY KEY, "
"[DeviceRowID] BIGINT(10) NOT NULL, "
"[Value] TEXT, "
"[LastUpdate] DATETIME DEFAULT(datetime('now', 'localtime')));";

constexpr auto sqlCreateNotifications =
"CREATE TABLE IF NOT EXISTS [Notifications] ("
"[ID] INTEGER PRIMARY KEY, "
"[Active] BOOLEAN DEFAULT true, "
"[DeviceRowID] BIGINT(10) NOT NULL, "
"[Params] VARCHAR(100), "
"[CustomMessage] VARCHAR(300) DEFAULT (''), "
"[CustomAction] VARCHAR(200) DEFAULT '', "
"[ActiveSystems] VARCHAR(200) DEFAULT (''), "
"[Priority] INTEGER default 0, "
"[SendAlways] INTEGER default 0, "
"[LastSend] DATETIME DEFAULT 0);";

constexpr auto sqlCreateHardware =
"CREATE TABLE IF NOT EXISTS [Hardware] ("
"[ID] INTEGER PRIMARY KEY, "
"[Name] VARCHAR(200) NOT NULL, "
"[Enabled] INTEGER DEFAULT 1, "
"[Type] INTEGER NOT NULL, "
"[LogLevel] INTEGER default 7, " //LOG_NORM + LOG_STATUS + LOG_ERROR
"[Address] VARCHAR(200), "
"[Port] INTEGER, "
"[SerialPort] TEXT DEFAULT (''), "
"[Username] VARCHAR(100), "
"[Password] VARCHAR(100), "
"[Extra] TEXT DEFAULT (''),"
"[Mode1] CHAR DEFAULT 0, "
"[Mode2] CHAR DEFAULT 0, "
"[Mode3] CHAR DEFAULT 0, "
"[Mode4] CHAR DEFAULT 0, "
"[Mode5] CHAR DEFAULT 0, "
"[Mode6] CHAR DEFAULT 0, "
"[DataTimeout] INTEGER DEFAULT 0, "
"[Configuration] TEXT DEFAULT (''), "
"[Settings] TEXT DEFAULT (''));";

constexpr auto sqlCreateUsers =
"CREATE TABLE IF NOT EXISTS [Users] ("
"[ID] INTEGER PRIMARY KEY, "
"[Active] INTEGER NOT NULL DEFAULT 0, "
"[Username] VARCHAR(200) NOT NULL, "
"[Password] VARCHAR(200) NOT NULL, "
"[MFAsecret] VARCHAR(200) NULL, "
"[Rights] INTEGER DEFAULT 255, "
"[TabsEnabled] INTEGER DEFAULT 255, "
"[RemoteSharing] INTEGER DEFAULT 0, "
"[Passkeys] TEXT DEFAULT NULL);";

constexpr auto sqlCreateMeter =
"CREATE TABLE IF NOT EXISTS [Meter] ("
"[DeviceRowID] BIGINT NOT NULL, "
"[Value] BIGINT NOT NULL, "
"[Usage] INTEGER DEFAULT 0, "
"[Price] FLOAT DEFAULT 0, "
"[Date] DATETIME DEFAULT (datetime('now','localtime')));";

constexpr auto sqlCreateMeter_Calendar =
"CREATE TABLE IF NOT EXISTS [Meter_Calendar] ("
"[DeviceRowID] BIGINT NOT NULL, "
"[Value] BIGINT NOT NULL, "
"[Counter] BIGINT DEFAULT 0, "
"[Price] FLOAT DEFAULT 0, "
"[Date] DATETIME DEFAULT (datetime('now','localtime')));";

constexpr auto sqlCreateLightSubDevices =
"CREATE TABLE IF NOT EXISTS [LightSubDevices] ("
"[ID] INTEGER PRIMARY KEY, "
"[DeviceRowID] INTEGER NOT NULL, "
"[ParentID] INTEGER NOT NULL);";

constexpr auto sqlCreateCameras =
"CREATE TABLE IF NOT EXISTS [Cameras] ("
"[ID] INTEGER PRIMARY KEY, "
"[Name] VARCHAR(200) NOT NULL, "
"[Enabled] INTEGER DEFAULT 1, "
"[Address] VARCHAR(200), "
"[Port] INTEGER, "
"[Protocol] INTEGER DEFAULT 0, "
"[AspectRatio] INTEGER DEFAULT 0, " //0=4:3, 1=16:9
"[Username] VARCHAR(100) DEFAULT (''), "
"[Password] VARCHAR(100) DEFAULT (''), "
"[ImageURL] VARCHAR(200) DEFAULT (''));";

constexpr auto sqlCreateCamerasActiveDevices =
"CREATE TABLE IF NOT EXISTS [CamerasActiveDevices] ("
"[ID] INTEGER PRIMARY KEY, "
"[CameraRowID] INTEGER NOT NULL, "
"[DevSceneType] INTEGER NOT NULL, "
"[DevSceneRowID] INTEGER NOT NULL, "
"[DevSceneWhen] INTEGER NOT NULL, "
"[DevSceneDelay] INTEGER NOT NULL);";

constexpr auto sqlCreatePlanMappings =
"CREATE TABLE IF NOT EXISTS [DeviceToPlansMap] ("
"[ID] INTEGER PRIMARY KEY, "
"[DeviceRowID] BIGINT NOT NULL, "
"[DevSceneType] INTEGER DEFAULT 0, "
"[PlanID] BIGINT NOT NULL, "
"[Order] INTEGER BIGINT(10) DEFAULT 0, "
"[XOffset] INTEGER default 0, "
"[YOffset] INTEGER default 0);";

constexpr auto sqlCreateDevicesToPlanStatusTrigger =
"CREATE TRIGGER IF NOT EXISTS deviceplantatusupdate AFTER INSERT ON DeviceToPlansMap\n"
"BEGIN\n"
"	UPDATE DeviceToPlansMap SET [Order] = (SELECT MAX([Order]) FROM DeviceToPlansMap)+1 WHERE DeviceToPlansMap.ID = NEW.ID;\n"
"END;\n";

constexpr auto sqlCreatePlans =
"CREATE TABLE IF NOT EXISTS [Plans] ("
"[ID] INTEGER PRIMARY KEY, "
"[Order] INTEGER BIGINT(10) default 0, "
"[Name] VARCHAR(200) NOT NULL, "
"[FloorplanID] INTEGER default 0, "
"[Area] VARCHAR(200) DEFAULT '');";

constexpr auto sqlCreatePlanOrderTrigger =
"CREATE TRIGGER IF NOT EXISTS planordertrigger AFTER INSERT ON Plans\n"
"BEGIN\n"
"	UPDATE Plans SET [Order] = (SELECT MAX([Order]) FROM Plans)+1 WHERE Plans.ID = NEW.ID;\n"
"END;\n";

constexpr auto sqlCreateScenes =
"CREATE TABLE IF NOT EXISTS [Scenes] (\n"
"[ID] INTEGER PRIMARY KEY, \n"
"[Name] VARCHAR(100) NOT NULL, \n"
"[Favorite] INTEGER DEFAULT 0, \n"
"[Order] INTEGER BIGINT(10) default 0, \n"
"[nValue] INTEGER DEFAULT 0, \n"
"[SceneType] INTEGER DEFAULT 0, \n"
"[Protected] INTEGER DEFAULT 0, \n"
"[OnAction] VARCHAR(200) DEFAULT '', "
"[OffAction] VARCHAR(200) DEFAULT '', "
"[Description] VARCHAR(200) DEFAULT '', "
"[Activators] VARCHAR(200) DEFAULT '', "
"[LastUpdate] DATETIME DEFAULT (datetime('now','localtime')));\n";

constexpr auto sqlCreateScenesTrigger =
"CREATE TRIGGER IF NOT EXISTS scenesupdate AFTER INSERT ON Scenes\n"
"BEGIN\n"
"	UPDATE Scenes SET [Order] = (SELECT MAX([Order]) FROM Scenes)+1 WHERE Scenes.ID = NEW.ID;\n"
"END;\n";

constexpr auto sqlCreateSceneDevices =
"CREATE TABLE IF NOT EXISTS [SceneDevices] ("
"[ID] INTEGER PRIMARY KEY, "
"[Order] INTEGER BIGINT(10) default 0, "
"[SceneRowID] BIGINT NOT NULL, "
"[DeviceRowID] BIGINT NOT NULL, "
"[Cmd] INTEGER DEFAULT 1, "
"[Level] INTEGER DEFAULT 100, "
"[Color] TEXT DEFAULT NULL, "
"[OnDelay] INTEGER DEFAULT 0, "
"[OffDelay] INTEGER DEFAULT 0);";

constexpr auto sqlCreateSceneDeviceTrigger =
"CREATE TRIGGER IF NOT EXISTS scenedevicesupdate AFTER INSERT ON SceneDevices\n"
"BEGIN\n"
"	UPDATE SceneDevices SET [Order] = (SELECT MAX([Order]) FROM SceneDevices)+1 WHERE SceneDevices.ID = NEW.ID;\n"
"END;\n";

constexpr auto sqlCreateTimerPlans =
"CREATE TABLE IF NOT EXISTS [TimerPlans] ("
"[ID] INTEGER PRIMARY KEY, "
"[Name] VARCHAR(200) NOT NULL);";

constexpr auto sqlCreateSceneTimers =
"CREATE TABLE IF NOT EXISTS [SceneTimers] ("
"[ID] INTEGER PRIMARY KEY, "
"[Active] BOOLEAN DEFAULT true, "
"[SceneRowID] BIGINT(10) NOT NULL, "
"[Date] DATE DEFAULT 0, "
"[Time] TIME NOT NULL, "
"[Type] INTEGER NOT NULL, "
"[Cmd] INTEGER NOT NULL, "
"[Level] INTEGER DEFAULT 15, "
"[UseRandomness] INTEGER DEFAULT 0, "
"[TimerPlan] INTEGER DEFAULT 0, "
"[Days] INTEGER NOT NULL, "
"[Month] INTEGER DEFAULT 0, "
"[MDay] INTEGER DEFAULT 0, "
"[Occurence] INTEGER DEFAULT 0);";

constexpr auto sqlCreateSetpointTimers =
"CREATE TABLE IF NOT EXISTS [SetpointTimers] ("
"[ID] INTEGER PRIMARY KEY, "
"[Active] BOOLEAN DEFAULT true, "
"[DeviceRowID] BIGINT(10) NOT NULL, "
"[Date] DATE DEFAULT 0, "
"[Time] TIME NOT NULL, "
"[Type] INTEGER NOT NULL, "
"[Temperature] FLOAT DEFAULT 0, "
"[TimerPlan] INTEGER DEFAULT 0, "
"[Days] INTEGER NOT NULL, "
"[Month] INTEGER DEFAULT 0, "
"[MDay] INTEGER DEFAULT 0, "
"[Occurence] INTEGER DEFAULT 0);";

constexpr auto sqlCreateSharedDevices =
"CREATE TABLE IF NOT EXISTS [SharedDevices] ("
"[ID] INTEGER PRIMARY KEY,  "
"[SharedUserID] BIGINT NOT NULL, "
"[DeviceRowID] BIGINT NOT NULL, "
"[Favorite] INTEGER DEFAULT 0, "
"[Order] INTEGER BIGINT(10) default 0);";

constexpr auto sqlCreateSharedDevicesTrigger =
"CREATE TRIGGER IF NOT EXISTS shareddevicesupdate AFTER INSERT ON SharedDevices\n"
"BEGIN\n"
"	UPDATE SharedDevices SET [Order] = (SELECT MAX([Order]) FROM SharedDevices)+1 WHERE SharedDevices.ID = NEW.ID;\n"
"END;\n";

constexpr auto sqlCreateEventMaster =
"CREATE TABLE IF NOT EXISTS [EventMaster] ("
"[ID] INTEGER PRIMARY KEY,  "
"[Name] VARCHAR(200) NOT NULL, "
"[Interpreter] VARCHAR(10) DEFAULT 'Blockly', "
"[Type] VARCHAR(10) DEFAULT 'All', "
"[XMLStatement] TEXT NOT NULL, "
"[Status] INTEGER DEFAULT 0, "
"[FolderID] INTEGER DEFAULT 0);";

constexpr auto sqlCreateEventFolder =
"CREATE TABLE IF NOT EXISTS [EventFolder] ("
"[ID] INTEGER PRIMARY KEY, "
"[Name] VARCHAR(200) NOT NULL, "
"[Order] INTEGER DEFAULT 0);";

constexpr auto sqlCreateEventRules =
"CREATE TABLE IF NOT EXISTS [EventRules] ("
"[ID] INTEGER PRIMARY KEY, "
"[EMID] INTEGER, "
"[Conditions] TEXT NOT NULL, "
"[Actions] TEXT NOT NULL, "
"[SequenceNo] INTEGER NOT NULL, "
"FOREIGN KEY (EMID) REFERENCES EventMaster(ID));";

constexpr auto sqlCreateWOLNodes =
"CREATE TABLE IF NOT EXISTS [WOLNodes] ("
"[ID] INTEGER PRIMARY KEY, "
"[HardwareID] INTEGER NOT NULL, "
"[Name] VARCHAR(100) DEFAULT Unknown, "
"[MacAddress] VARCHAR(50) DEFAULT Unknown, "
"[Timeout] INTEGER DEFAULT 5);";

constexpr auto sqlCreatePercentage =
"CREATE TABLE IF NOT EXISTS [Percentage] ("
"[DeviceRowID] BIGINT(10) NOT NULL, "
"[Percentage] FLOAT NOT NULL, "
"[Date] DATETIME DEFAULT (datetime('now','localtime')));";

constexpr auto sqlCreatePercentage_Calendar =
"CREATE TABLE IF NOT EXISTS [Percentage_Calendar] ("
"[DeviceRowID] BIGINT(10) NOT NULL, "
"[Percentage_Min] FLOAT NOT NULL, "
"[Percentage_Max] FLOAT NOT NULL, "
"[Percentage_Avg] FLOAT DEFAULT 0, "
"[Date] DATE NOT NULL);";

constexpr auto sqlCreateFan =
"CREATE TABLE IF NOT EXISTS [Fan] ("
"[DeviceRowID] BIGINT(10) NOT NULL, "
"[Speed] INTEGER NOT NULL, "
"[Date] DATETIME DEFAULT (datetime('now','localtime')));";

constexpr auto sqlCreateFan_Calendar =
"CREATE TABLE IF NOT EXISTS [Fan_Calendar] ("
"[DeviceRowID] BIGINT(10) NOT NULL, "
"[Speed_Min] INTEGER NOT NULL, "
"[Speed_Max] INTEGER NOT NULL, "
"[Speed_Avg] INTEGER DEFAULT 0, "
"[Date] DATE NOT NULL);";

constexpr auto sqlCreateBackupLog =
"CREATE TABLE IF NOT EXISTS [BackupLog] ("
"[Key] VARCHAR(50) NOT NULL, "
"[nValue] INTEGER DEFAULT 0);";

constexpr auto sqlCreateEnOceanNodes =
"CREATE TABLE IF NOT EXISTS [EnOceanNodes] ("
"[ID] INTEGER PRIMARY KEY, "
"[HardwareID] INTEGER NOT NULL, "
"[NodeID] INTEGER NOT NULL, "
"[Name] VARCHAR(100) DEFAULT Unknown, "
"[ManufacturerID] INTEGER DEFAULT 0, "
"[RORG] INTEGER DEFAULT 0, "
"[Func] INTEGER DEFAULT 0, "
"[Type] INTEGER DEFAULT 0, "
"[Description] VARCHAR(100) DEFAULT Unknown, "
"[nValue] INTEGER DEFAULT 0);";

constexpr auto sqlCreatePushLink =
"CREATE TABLE IF NOT EXISTS [PushLink] ("
"[ID] INTEGER PRIMARY KEY, "
"[PushType] INTEGER, "
"[DeviceRowID] BIGINT NOT NULL, "
"[DelimitedValue] INTEGER DEFAULT 0, "
"[TargetType] INTEGER DEFAULT 0, "
"[TargetVariable] VARCHAR(100), "
"[TargetDeviceID] INTEGER, "
"[TargetProperty] VARCHAR(100), "
"[Enabled] INTEGER DEFAULT 1, "
"[IncludeUnit] INTEGER default 0);";

constexpr auto sqlCreateUserVariables =
"CREATE TABLE IF NOT EXISTS [UserVariables] ("
"[ID] INTEGER PRIMARY KEY, "
"[Name] VARCHAR(200), "
"[ValueType] INT NOT NULL, "
"[Value] TEXT, "
"[LastUpdate] DATETIME DEFAULT(datetime('now', 'localtime')));";

constexpr auto sqlCreateFloorplans =
"CREATE TABLE IF NOT EXISTS [Floorplans] ("
"[ID] INTEGER PRIMARY KEY, "
"[Name] VARCHAR(200) NOT NULL, "
"[Image] BLOB, "
"[ScaleFactor] FLOAT DEFAULT 1.0, "
"[Order] INTEGER BIGINT(10) default 0);";

constexpr auto sqlCreateFloorplanOrderTrigger =
"CREATE TRIGGER IF NOT EXISTS floorplanordertrigger AFTER INSERT ON Floorplans\n"
"BEGIN\n"
"	UPDATE Floorplans SET [Order] = (SELECT MAX([Order]) FROM Floorplans)+1 WHERE Floorplans.ID = NEW.ID;\n"
"END;\n";

constexpr auto sqlCreateCustomImages =
"CREATE TABLE IF NOT EXISTS [CustomImages]("
"	[ID] INTEGER PRIMARY KEY, "
"	[Base] VARCHAR(80) NOT NULL, "
"	[Name] VARCHAR(80) NOT NULL, "
"	[Description] VARCHAR(80) NOT NULL, "
"	[IconSmall] BLOB, "
"	[IconOn] BLOB, "
"	[IconOff] BLOB);";

constexpr auto sqlCreateWebAssets =
"CREATE TABLE IF NOT EXISTS [WebAssets]("
"	[ID] INTEGER PRIMARY KEY, "
"	[Name] VARCHAR(128) NOT NULL, "
"	[SourceURL] VARCHAR(500) DEFAULT '', "
"	[Companions] TEXT DEFAULT '', "
"	[LastUpdate] DATETIME DEFAULT (datetime('now','localtime')), "
"	[Title] VARCHAR(128) DEFAULT '');";

constexpr auto sqlCreateMySensors =
"CREATE TABLE IF NOT EXISTS [MySensors]("
" [HardwareID] INTEGER NOT NULL,"
" [ID] INTEGER NOT NULL,"
" [Name] VARCHAR(100) DEFAULT Unknown,"
" [SketchName] VARCHAR(100) DEFAULT Unknown,"
" [SketchVersion] VARCHAR(40) DEFAULT(1.0));";

constexpr auto sqlCreateMySensorsVariables =
"CREATE TABLE IF NOT EXISTS [MySensorsVars]("
" [HardwareID] INTEGER NOT NULL,"
" [NodeID] INTEGER NOT NULL,"
" [ChildID] INTEGER NOT NULL,"
" [VarID] INTEGER NOT NULL,"
" [Value] VARCHAR(100) NOT NULL);";

constexpr auto sqlCreateMySensorsChilds =
"CREATE TABLE IF NOT EXISTS [MySensorsChilds]("
" [HardwareID] INTEGER NOT NULL,"
" [NodeID] INTEGER NOT NULL,"
" [ChildID] INTEGER NOT NULL,"
" [Name] VARCHAR(100) DEFAULT '',"
" [Type] INTEGER NOT NULL,"
" [UseAck] INTEGER DEFAULT 0,"
" [AckTimeout] INTEGER DEFAULT 1200);";

constexpr auto sqlCreateToonDevices =
"CREATE TABLE IF NOT EXISTS [ToonDevices]("
" [HardwareID] INTEGER NOT NULL,"
" [UUID] VARCHAR(100) NOT NULL);";

constexpr auto sqlCreateUserSessions =
"CREATE TABLE IF NOT EXISTS [UserSessions]("
" [SessionID] VARCHAR(100) NOT NULL,"
" [Username] VARCHAR(100) NOT NULL,"
" [AuthToken] VARCHAR(100) UNIQUE NOT NULL,"
" [ExpirationDate] DATETIME NOT NULL,"
" [RemoteHost] VARCHAR(50) NOT NULL,"
" [LastUpdate] DATETIME DEFAULT(datetime('now', 'localtime')),"
" PRIMARY KEY([SessionID]));";

constexpr auto sqlCreateMobileDevices =
"CREATE TABLE IF NOT EXISTS [MobileDevices]("
"[ID] INTEGER PRIMARY KEY, "
"[Active] BOOLEAN DEFAULT false, "
"[Name] VARCHAR(100) DEFAULT '',"
"[DeviceType] VARCHAR(100) DEFAULT '',"
"[SenderID] TEXT NOT NULL,"
"[UUID] TEXT NOT NULL, "
"[LastUpdate] DATETIME DEFAULT(datetime('now', 'localtime'))"
");";

constexpr auto sqlCreateApplications =
"CREATE TABLE IF NOT EXISTS [Applications]("
"[ID] INTEGER PRIMARY KEY, "
"[Active] BOOLEAN NOT NULL DEFAULT false, "
"[Public] BOOLEAN NOT NULL DEFAULT false, "
"[Applicationname] VARCHAR(100) DEFAULT '',"
"[Secret] VARCHAR(100) DEFAULT '',"
"[Pemfile] VARCHAR(100) DEFAULT '',"
"[SigningSecret] VARCHAR(100) DEFAULT '',"
"[RefreshExpire] INTEGER DEFAULT 0,"
"[AcceptLegacyTokensUntil] INTEGER DEFAULT 0,"
"[RedirectUris] TEXT DEFAULT '',"
"[LastSeen] DATETIME DEFAULT NULL,"
"[LastUpdate] DATETIME DEFAULT(datetime('now', 'localtime'))"
");";

constexpr auto sqlCreateAccessTokens =
"CREATE TABLE IF NOT EXISTS [AccessTokens]("
"[ID] INTEGER PRIMARY KEY, "
"[Name] VARCHAR(100) NOT NULL DEFAULT '', "
"[Rights] INTEGER NOT NULL DEFAULT 0, "
"[Expiry] INTEGER NOT NULL DEFAULT 0, "
"[TokenHash] VARCHAR(64) NOT NULL DEFAULT '', "
"[CreatedAt] DATETIME DEFAULT(datetime('now', 'localtime')), "
"[LastUpdate] DATETIME DEFAULT NULL"
");";

constexpr auto sqlCreateDashboardLayouts =
"CREATE TABLE IF NOT EXISTS [DashboardLayouts]("
"[id] TEXT NOT NULL PRIMARY KEY,"
"[userid] INTEGER NOT NULL,"
"[name] TEXT NOT NULL DEFAULT 'My Dashboard',"
"[isdefault] INTEGER NOT NULL DEFAULT 0,"
"[layout] TEXT NOT NULL DEFAULT '{}',"
"[created] DATETIME NOT NULL DEFAULT (datetime('now','localtime')),"
"[updated] DATETIME NOT NULL DEFAULT (datetime('now','localtime'))"
");";

extern std::string szUserDataFolder;

CSQLHelper::CSQLHelper()
{
	m_LastSwitchRowID = 0;
	m_dbase = nullptr;
	m_sensortimeoutcounter = 0;
	m_bAcceptNewHardware = true;
	m_bAllowWidgetOrdering = true;
	m_ActiveTimerPlan = 0;
	m_windunit = WINDUNIT_MS;
	m_tempunit = TEMPUNIT_C;
	m_weightunit = WEIGHTUNIT_KG;
	SetUnitsAndScale();
	m_bAcceptHardwareTimerActive = false;
	m_iAcceptHardwareTimerCounter = 0;
	m_bEnableEventSystem = true;
	m_bEnableEventSystemFullURLLog = true;
	m_bDisableDzVentsSystem = false;
	m_ShortLogInterval = 5;
	m_bShortLogAddOnlyNewValues = false;
	m_bLogUnusedSensors = true;
	m_PriceResolution = 60;
	m_bPreviousAcceptNewHardware = false;
	m_bLogEventScriptTrigger = false;

	SetDatabaseName("domoticz.db");
}

CSQLHelper::~CSQLHelper()
{
	StopThread();
	CloseDatabase();
}

bool CSQLHelper::OpenDatabase()
{
	//Open Database
	int rc = sqlite3_open(m_dbase_name.c_str(), &m_dbase);
	if (rc)
	{
		_log.Log(LOG_ERROR, "Error opening SQLite3 database: %s", sqlite3_errmsg(m_dbase));
		sqlite3_close(m_dbase);
		m_dbase = nullptr;
		return false;
	}
	std::string pragma_journal_mode = "PRAGMA journal_mode = " + m_journal_mode;
	sqlite3_exec(m_dbase, pragma_journal_mode.c_str(), nullptr, nullptr, nullptr);
	sqlite3_exec(m_dbase, "PRAGMA synchronous = NORMAL", nullptr, nullptr, nullptr);
	sqlite3_exec(m_dbase, "PRAGMA foreign_keys = ON", nullptr, nullptr, nullptr);
	sqlite3_exec(m_dbase, "PRAGMA busy_timeout = 1000", nullptr, nullptr, nullptr);

	std::vector<std::vector<std::string> > result = query("SELECT name FROM sqlite_master WHERE type='table' AND name='DeviceStatus'");
	bool bNewInstall = (result.empty());
	int dbversion = 0;
	if (!bNewInstall)
	{
		GetPreferencesVar("DB_Version", dbversion);
		if (dbversion > DB_VERSION)
		{
			//User is using a newer database on a old Domoticz version
			//This is very dangerous and should not be allowed
			_log.Log(LOG_ERROR, "Database incompatible with this Domoticz version. (You cannot downgrade to an old Domoticz version!)");
			sqlite3_close(m_dbase);
			m_dbase = nullptr;
			return false;
		}
		//Pre-SQL Patches
	}

	//create database (if not exists)
	sqlite3_exec(m_dbase, "BEGIN TRANSACTION;", nullptr, nullptr, nullptr);
	query(sqlCreateDeviceStatus);
	query(sqlCreateDeviceStatusTrigger);
	query(sqlCreateLightingLog);
	query(sqlCreateSceneLog);
	query(sqlCreatePreferences);
	query(sqlCreateRain);
	query(sqlCreateRain_Calendar);
	query(sqlCreateTemperature);
	query(sqlCreateTemperature_Calendar);
	query(sqlCreateTimers);
	query(sqlCreateSetpointTimers);
	query(sqlCreateUV);
	query(sqlCreateUV_Calendar);
	query(sqlCreateWind);
	query(sqlCreateWind_Calendar);
	query(sqlCreateMeter);
	query(sqlCreateMeter_Calendar);
	query(sqlCreateMultiMeter);
	query(sqlCreateMultiMeter_Calendar);
	query(sqlCreateKWHStats);
	query(sqlCreateNotifications);
	query(sqlCreateHardware);
	query(sqlCreateUsers);
	query(sqlCreateLightSubDevices);
	query(sqlCreateCameras);
	query(sqlCreateCamerasActiveDevices);
	query(sqlCreatePlanMappings);
	query(sqlCreateDevicesToPlanStatusTrigger);
	query(sqlCreatePlans);
	query(sqlCreatePlanOrderTrigger);
	query(sqlCreateScenes);
	query(sqlCreateScenesTrigger);
	query(sqlCreateSceneDevices);
	query(sqlCreateSceneDeviceTrigger);
	query(sqlCreateTimerPlans);
	query(sqlCreateSceneTimers);
	query(sqlCreateSharedDevices);
	query(sqlCreateSharedDevicesTrigger);
	query(sqlCreateEventMaster);
	query(sqlCreateEventRules);
	query(sqlCreateEventFolder);
	query(sqlCreateWOLNodes);
	query(sqlCreatePercentage);
	query(sqlCreatePercentage_Calendar);
	query(sqlCreateFan);
	query(sqlCreateFan_Calendar);
	query(sqlCreateBackupLog);
	query(sqlCreateEnOceanNodes);
	query(sqlCreatePushLink);
	query(sqlCreateUserVariables);
	query(sqlCreateFloorplans);
	query(sqlCreateFloorplanOrderTrigger);
	query(sqlCreateCustomImages);
	query(sqlCreateWebAssets);
	query(sqlCreateMySensors);
	query(sqlCreateMySensorsVariables);
	query(sqlCreateMySensorsChilds);
	query(sqlCreateToonDevices);
	query(sqlCreateUserSessions);
	query(sqlCreateMobileDevices);
	query(sqlCreateApplications);
	query(sqlCreateAccessTokens);
	query(sqlCreateDashboardLayouts);
	CThemeSettings::CreateTable();
	//Add indexes to log tables
	query("create index if not exists ds_hduts_idx	on DeviceStatus(HardwareID, DeviceID, Unit, Type, SubType);");
	query("create index if not exists f_id_idx		on Fan(DeviceRowID);");
	query("create index if not exists f_id_date_idx   on Fan(DeviceRowID, Date);");
	query("create index if not exists fc_id_idx	   on Fan_Calendar(DeviceRowID);");
	query("create index if not exists fc_id_date_idx  on Fan_Calendar(DeviceRowID, Date);");
	query("create index if not exists ll_id_idx	   on LightingLog(DeviceRowID);");
	query("create index if not exists ll_id_date_idx  on LightingLog(DeviceRowID, Date);");
	query("create index if not exists sl_id_idx	   on SceneLog(SceneRowID);");
	query("create index if not exists sl_id_date_idx  on SceneLog(SceneRowID, Date);");
	query("create index if not exists m_id_idx		on Meter(DeviceRowID);");
	query("create index if not exists m_id_date_idx   on Meter(DeviceRowID, Date);");
	query("create index if not exists mc_id_idx	   on Meter_Calendar(DeviceRowID);");
	query("create index if not exists mc_id_date_idx  on Meter_Calendar(DeviceRowID, Date);");
	query("create index if not exists mm_id_idx	   on MultiMeter(DeviceRowID);");
	query("create index if not exists mm_id_date_idx  on MultiMeter(DeviceRowID, Date);");
	query("create index if not exists mmc_id_idx	  on MultiMeter_Calendar(DeviceRowID);");
	query("create index if not exists mmc_id_date_idx on MultiMeter_Calendar(DeviceRowID, Date);");
	query("create index if not exists p_id_idx		on Percentage(DeviceRowID);");
	query("create index if not exists p_id_date_idx   on Percentage(DeviceRowID, Date);");
	query("create index if not exists pc_id_idx	   on Percentage_Calendar(DeviceRowID);");
	query("create index if not exists pc_id_date_idx  on Percentage_Calendar(DeviceRowID, Date);");
	query("create index if not exists r_id_idx		on Rain(DeviceRowID);");
	query("create index if not exists r_id_date_idx   on Rain(DeviceRowID, Date);");
	query("create index if not exists rc_id_idx	   on Rain_Calendar(DeviceRowID);");
	query("create index if not exists rc_id_date_idx  on Rain_Calendar(DeviceRowID, Date);");
	query("create index if not exists t_id_idx		on Temperature(DeviceRowID);");
	query("create index if not exists t_id_date_idx   on Temperature(DeviceRowID, Date);");
	query("create index if not exists tc_id_idx	   on Temperature_Calendar(DeviceRowID);");
	query("create index if not exists tc_id_date_idx  on Temperature_Calendar(DeviceRowID, Date);");
	query("create index if not exists u_id_idx		on UV(DeviceRowID);");
	query("create index if not exists u_id_date_idx   on UV(DeviceRowID, Date);");
	query("create index if not exists uv_id_idx	   on UV_Calendar(DeviceRowID);");
	query("create index if not exists uv_id_date_idx  on UV_Calendar(DeviceRowID, Date);");
	query("create index if not exists w_id_idx		on Wind(DeviceRowID);");
	query("create index if not exists w_id_date_idx   on Wind(DeviceRowID, Date);");
	query("create index if not exists wc_id_idx	   on Wind_Calendar(DeviceRowID);");
	query("create index if not exists wc_id_date_idx  on Wind_Calendar(DeviceRowID, Date);");
	query("CREATE INDEX IF NOT EXISTS [ix_DashboardLayouts_userid] ON [DashboardLayouts]([userid]);");
	sqlite3_exec(m_dbase, "END TRANSACTION;", nullptr, nullptr, nullptr);

	if ((!bNewInstall) && (dbversion < DB_VERSION))
	{
		//Post-SQL Patches
		if (dbversion < 2)
		{
			query("ALTER TABLE DeviceStatus ADD COLUMN [Order] INTEGER BIGINT(10) default 0");
			query(sqlCreateDeviceStatusTrigger);
			CheckAndUpdateDeviceOrder();
		}
		if (dbversion < 3)
		{
			query("ALTER TABLE Hardware ADD COLUMN [Enabled] INTEGER default 1");
		}
		if (dbversion < 4)
		{
			query("ALTER TABLE DeviceStatus ADD COLUMN [AddjValue] FLOAT default 0");
			query("ALTER TABLE DeviceStatus ADD COLUMN [AddjMulti] FLOAT default 1");
		}
		if (dbversion < 5)
		{
			query("ALTER TABLE SceneDevices ADD COLUMN [Cmd] INTEGER default 1");
			query("ALTER TABLE SceneDevices ADD COLUMN [Level] INTEGER default 100");
		}
		if (dbversion < 6)
		{
			query("ALTER TABLE Cameras ADD COLUMN [ImageURL] VARCHAR(100)");
		}
		if (dbversion < 7)
		{
			query("ALTER TABLE DeviceStatus ADD COLUMN [AddjValue2] FLOAT default 0");
			query("ALTER TABLE DeviceStatus ADD COLUMN [AddjMulti2] FLOAT default 1");
		}
		if (dbversion < 8)
		{
			query("DROP TABLE IF EXISTS [Cameras]");
			query(sqlCreateCameras);
		}
		if (dbversion < 9) {
			query("UPDATE Notifications SET Params = 'S' WHERE Params = ''");
		}
		if (dbversion < 10)
		{
			//P1 Smart meter power change, need to delete all short logs from today
			char szDateStart[40];
			time_t now = mytime(nullptr);
			struct tm tm1;
			localtime_r(&now, &tm1);
			struct tm ltime;
			ltime.tm_isdst = tm1.tm_isdst;
			ltime.tm_hour = 0;
			ltime.tm_min = 0;
			ltime.tm_sec = 0;
			ltime.tm_year = tm1.tm_year;
			ltime.tm_mon = tm1.tm_mon;
			ltime.tm_mday = tm1.tm_mday;

			sprintf(szDateStart, "%04d-%02d-%02d %02d:%02d:%02d", ltime.tm_year + 1900, ltime.tm_mon + 1, ltime.tm_mday, ltime.tm_hour, ltime.tm_min, ltime.tm_sec);

			std::vector<std::vector<std::string> > result;
			result = safe_query("SELECT ID FROM DeviceStatus WHERE (Type=%d)", pTypeP1Power);
			if (!result.empty())
			{
				for (const auto &sd : result)
				{
					std::string idx = sd[0];
					safe_query("DELETE FROM MultiMeter WHERE (DeviceRowID='%q') AND (Date>='%q')", idx.c_str(), szDateStart);
				}
			}
		}
		if (dbversion < 11)
		{
			std::vector<std::vector<std::string> > result;

			result = safe_query("SELECT ID, Username, Password FROM Cameras ORDER BY ID");
			if (!result.empty())
			{
				for (const auto &sd : result)
				{
					std::string camuser = base64_encode(sd[1]);
					std::string campwd = base64_encode(sd[2]);
					safe_query("UPDATE Cameras SET Username='%q', Password='%q' WHERE (ID=='%q')",
						camuser.c_str(), campwd.c_str(), sd[0].c_str());
				}
			}
		}
		if (dbversion < 12)
		{
			std::vector<std::vector<std::string> > result;
			result = query("SELECT t.RowID, u.RowID from MultiMeter_Calendar as t, MultiMeter_Calendar as u WHERE (t.[Date] == u.[Date]) AND (t.[DeviceRowID] == u.[DeviceRowID]) AND (t.[RowID] != u.[RowID])");
			if (!result.empty())
			{
				for (auto itt = result.begin(); itt != result.end(); ++itt)
				{
					++itt;
					std::vector<std::string> sd = *itt;
					safe_query("DELETE FROM MultiMeter_Calendar WHERE (RowID=='%q')", sd[0].c_str());
				}
			}

		}
		if (dbversion < 13)
		{
			DeleteHardware("1001");
		}
		if (dbversion < 14)
		{
			query("ALTER TABLE Users ADD COLUMN [RemoteSharing] INTEGER default 0");
		}
		if (dbversion < 15)
		{
			query("DROP TABLE IF EXISTS [HardwareSharing]");
			query("ALTER TABLE DeviceStatus ADD COLUMN [LastLevel] INTEGER default 0");
		}
		if (dbversion < 16)
		{
			query("ALTER TABLE Events RENAME TO tmp_Events;");
			query("CREATE TABLE Events ([ID] INTEGER PRIMARY KEY, [Name] VARCHAR(200) NOT NULL, [XMLStatement] TEXT NOT NULL,[Conditions] TEXT, [Actions] TEXT);");
			query("INSERT INTO Events(Name, XMLStatement) SELECT Name, XMLStatement FROM tmp_Events;");
			query("DROP TABLE tmp_Events;");
		}
		if (dbversion < 17)
		{
			query("ALTER TABLE Events ADD COLUMN [Status] INTEGER default 0");
		}
		if (dbversion < 18)
		{
			query("ALTER TABLE Temperature ADD COLUMN [DewPoint] FLOAT default 0");
			query("ALTER TABLE Temperature_Calendar ADD COLUMN [DewPoint] FLOAT default 0");
		}
		if (dbversion < 19)
		{
			query("ALTER TABLE Scenes ADD COLUMN [SceneType] INTEGER default 0");
		}

		if (dbversion < 20)
		{
			query("INSERT INTO EventMaster(Name, XMLStatement, Status) SELECT Name, XMLStatement, Status FROM Events;");
			query("INSERT INTO EventRules(EMID, Conditions, Actions, SequenceNo) SELECT EventMaster.ID, Events.Conditions, Events.Actions, 1 FROM Events INNER JOIN EventMaster ON EventMaster.Name = Events.Name;");
			query("DROP TABLE Events;");
		}
		if (dbversion < 21)
		{
			//increase Video/Image URL for camera's
			//create a backup
			query("ALTER TABLE Cameras RENAME TO tmp_Cameras");
			//Create the new table
			query(sqlCreateCameras);
			//Copy values from tmp_Cameras back into our new table
			query(
				"INSERT INTO Cameras([ID],[Name],[Enabled],[Address],[Port],[Username],[Password],[ImageURL])"
				"SELECT [ID],[Name],[Enabled],[Address],[Port],[Username],[Password],[ImageURL]"
				"FROM tmp_Cameras");
			//Drop the tmp_Cameras table
			query("DROP TABLE tmp_Cameras");
		}
		if (dbversion < 22)
		{
			query("ALTER TABLE DeviceToPlansMap ADD COLUMN [Order] INTEGER BIGINT(10) default 0");
			query(sqlCreateDevicesToPlanStatusTrigger);
		}
		if (dbversion < 23)
		{
			query("ALTER TABLE Temperature_Calendar ADD COLUMN [Temp_Avg] FLOAT default 0");

			std::vector<std::vector<std::string> > result;
			result = query("SELECT RowID, (Temp_Max+Temp_Min)/2 FROM Temperature_Calendar");
			if (!result.empty())
			{
				sqlite3_exec(m_dbase, "BEGIN TRANSACTION;", nullptr, nullptr, nullptr);
				for (const auto &sd : result)
				{
					safe_query("UPDATE Temperature_Calendar SET Temp_Avg=%.1f WHERE RowID='%q'", atof(sd[1].c_str()), sd[0].c_str());
				}
				sqlite3_exec(m_dbase, "END TRANSACTION;", nullptr, nullptr, nullptr);
			}
		}
		if (dbversion < 24)
		{
			query("ALTER TABLE SceneDevices ADD COLUMN [Order] INTEGER BIGINT(10) default 0");
			query(sqlCreateSceneDeviceTrigger);
			CheckAndUpdateSceneDeviceOrder();
		}
		if (dbversion < 25)
		{
			query("DROP TABLE IF EXISTS [Plans]");
			query(sqlCreatePlans);
			query(sqlCreatePlanOrderTrigger);
		}
		if (dbversion < 26)
		{
			query("DROP TABLE IF EXISTS [DeviceToPlansMap]");
			query(sqlCreatePlanMappings);
			query(sqlCreateDevicesToPlanStatusTrigger);
		}
		if (dbversion < 27)
		{
			query("ALTER TABLE DeviceStatus ADD COLUMN [CustomImage] INTEGER default 0");
		}
		if (dbversion < 28)
		{
			query("ALTER TABLE Timers ADD COLUMN [UseRandomness] INTEGER default 0");
			query("ALTER TABLE SceneTimers ADD COLUMN [UseRandomness] INTEGER default 0");
			query("UPDATE Timers SET [Type]=2, [UseRandomness]=1 WHERE ([Type]=5)");
			query("UPDATE SceneTimers SET [Type]=2, [UseRandomness]=1 WHERE ([Type]=5)");
			//"[] INTEGER DEFAULT 0, "
		}
		if (dbversion < 30)
		{
			query("ALTER TABLE DeviceToPlansMap ADD COLUMN [DevSceneType] INTEGER default 0");
		}
		if (dbversion < 31)
		{
			query("ALTER TABLE Users ADD COLUMN [TabsEnabled] INTEGER default 255");
		}
		if (dbversion < 32)
		{
			query("ALTER TABLE SceneDevices ADD COLUMN [Hue] INTEGER default 0");
			query("ALTER TABLE SceneTimers ADD COLUMN [Hue] INTEGER default 0");
			query("ALTER TABLE Timers ADD COLUMN [Hue] INTEGER default 0");
		}
		if (dbversion < 33)
		{
			query("DROP TABLE IF EXISTS [Load]");
			query("DROP TABLE IF EXISTS [Load_Calendar]");
			query("DROP TABLE IF EXISTS [Fan]");
			query("DROP TABLE IF EXISTS [Fan_Calendar]");
			query(sqlCreatePercentage);
			query(sqlCreatePercentage_Calendar);
			query(sqlCreateFan);
			query(sqlCreateFan_Calendar);

			std::vector<std::vector<std::string> > result;
			result = query("SELECT ID FROM DeviceStatus WHERE (DeviceID LIKE 'WMI%')");
			if (!result.empty())
			{
				for (const auto &sd : result)
				{
					std::string idx = sd[0];
					safe_query("DELETE FROM Temperature WHERE (DeviceRowID='%q')", idx.c_str());
					safe_query("DELETE FROM Temperature_Calendar WHERE (DeviceRowID='%q')", idx.c_str());
				}
			}
			query("DELETE FROM DeviceStatus WHERE (DeviceID LIKE 'WMI%')");
		}
		if (dbversion < 34)
		{
			query("ALTER TABLE DeviceStatus ADD COLUMN [StrParam1] VARCHAR(200) DEFAULT ''");
			query("ALTER TABLE DeviceStatus ADD COLUMN [StrParam2] VARCHAR(200) DEFAULT ''");
		}
		if (dbversion < 35)
		{
			query("ALTER TABLE Notifications ADD COLUMN [Priority] INTEGER default 0");
		}
		if (dbversion < 36)
		{
			query("ALTER TABLE Meter ADD COLUMN [Usage] INTEGER default 0");
		}
		if (dbversion < 37)
		{
			//move all load data from tables into the new percentage one
			query(
				"INSERT INTO Percentage([DeviceRowID],[Percentage],[Date])"
				"SELECT [DeviceRowID],[Load],[Date] FROM Load");
			query(
				"INSERT INTO Percentage_Calendar([DeviceRowID],[Percentage_Min],[Percentage_Max],[Percentage_Avg],[Date])"
				"SELECT [DeviceRowID],[Load_Min],[Load_Max],[Load_Avg],[Date] FROM Load_Calendar");
			query("DROP TABLE IF EXISTS [Load]");
			query("DROP TABLE IF EXISTS [Load_Calendar]");
		}
		if (dbversion < 38)
		{
			query("ALTER TABLE DeviceStatus ADD COLUMN [Protected] INTEGER default 0");
		}
		if (dbversion < 39)
		{
			query("ALTER TABLE Scenes ADD COLUMN [Protected] INTEGER default 0");
		}
		if (dbversion < 40)
		{
			FixDaylightSaving();
		}
		if (dbversion < 41)
		{
			query("ALTER TABLE FibaroLink ADD COLUMN [IncludeUnit] INTEGER default 0");
		}
		if (dbversion < 42)
		{
			query("INSERT INTO Plans (Name) VALUES ('$Hidden Devices')");
		}
		if (dbversion < 43)
		{
			query("ALTER TABLE Scenes ADD COLUMN [OnAction] VARCHAR(200) DEFAULT ''");
			query("ALTER TABLE Scenes ADD COLUMN [OffAction] VARCHAR(200) DEFAULT ''");
		}
		if (dbversion < 44)
		{
			//Drop VideoURL
			//create a backup
			query("ALTER TABLE Cameras RENAME TO tmp_Cameras");
			//Create the new table
			query(sqlCreateCameras);
			//Copy values from tmp_Cameras back into our new table
			query(
				"INSERT INTO Cameras([ID],[Name],[Enabled],[Address],[Port],[Username],[Password],[ImageURL])"
				"SELECT [ID],[Name],[Enabled],[Address],[Port],[Username],[Password],[ImageURL]"
				"FROM tmp_Cameras");
			//Drop the tmp_Cameras table
			query("DROP TABLE tmp_Cameras");
		}
		if (dbversion < 45)
		{
			query("ALTER TABLE Timers ADD COLUMN [TimerPlan] INTEGER default 0");
			query("ALTER TABLE SceneTimers ADD COLUMN [TimerPlan] INTEGER default 0");
		}
		if (dbversion < 46)
		{
			query("ALTER TABLE Plans ADD COLUMN [FloorplanID] INTEGER default 0");
			query("ALTER TABLE Plans ADD COLUMN [Area] VARCHAR(200) DEFAULT ''");
			query("ALTER TABLE DeviceToPlansMap ADD COLUMN [XOffset] INTEGER default 0");
			query("ALTER TABLE DeviceToPlansMap ADD COLUMN [YOffset] INTEGER default 0");
		}
		if (dbversion < 47)
		{
			query("ALTER TABLE Hardware ADD COLUMN [DataTimeout] INTEGER default 0");
		}
		if (dbversion < 48)
		{
			result = safe_query("SELECT ID FROM DeviceStatus WHERE (Type=%d)", pTypeUsage);
			if (!result.empty())
			{
				for (const auto &sd : result)
				{
					std::string idx = sd[0];
					safe_query("UPDATE Meter SET Value = Value * 10 WHERE (DeviceRowID='%q')", idx.c_str());
					safe_query("UPDATE Meter_Calendar SET Value = Value * 10 WHERE (DeviceRowID='%q')", idx.c_str());
					safe_query("UPDATE MultiMeter_Calendar SET Value1 = Value1 * 10, Value2 = Value2 * 10 WHERE (DeviceRowID='%q')", idx.c_str());
				}
			}
			query("ALTER TABLE Hardware ADD COLUMN [DataTimeout] INTEGER default 0");
		}
		if (dbversion < 49)
		{
			query("ALTER TABLE Plans ADD COLUMN [FloorplanID] INTEGER default 0");
			query("ALTER TABLE Plans ADD COLUMN [Area] VARCHAR(200) DEFAULT ''");
			query("ALTER TABLE DeviceToPlansMap ADD COLUMN [XOffset] INTEGER default 0");
			query("ALTER TABLE DeviceToPlansMap ADD COLUMN [YOffset] INTEGER default 0");
		}
		if (dbversion < 50)
		{
			query("ALTER TABLE Timers ADD COLUMN [Date] DATE default 0");
			query("ALTER TABLE SceneTimers ADD COLUMN [Date] DATE default 0");
		}
		if (dbversion < 51)
		{
			query("ALTER TABLE Meter_Calendar ADD COLUMN [Counter] BIGINT default 0");
			query("ALTER TABLE MultiMeter_Calendar ADD COLUMN [Counter1] BIGINT default 0");
			query("ALTER TABLE MultiMeter_Calendar ADD COLUMN [Counter2] BIGINT default 0");
			query("ALTER TABLE MultiMeter_Calendar ADD COLUMN [Counter3] BIGINT default 0");
			query("ALTER TABLE MultiMeter_Calendar ADD COLUMN [Counter4] BIGINT default 0");
		}
		if (dbversion < 52)
		{
			//Move onboard system sensor (temperature) to the motherboard hardware
			std::vector<std::vector<std::string> > result;
			result = safe_query("SELECT ID FROM Hardware WHERE (Type==%d) AND (Name=='Motherboard') LIMIT 1", HTYPE_System);
			if (!result.empty())
			{
				int hwId = atoi(result[0][0].c_str());
				safe_query("UPDATE DeviceStatus SET HardwareID=%d WHERE (HardwareID=1000)", hwId);
			}
		}
		if (dbversion < 53)
		{
			query("ALTER TABLE Floorplans ADD COLUMN [ScaleFactor] Float default 1.0");
		}
		if (dbversion < 54)
		{
			query("ALTER TABLE Temperature ADD COLUMN [SetPoint] FLOAT default 0");
			query("ALTER TABLE Temperature_Calendar ADD COLUMN [SetPoint_Min] FLOAT default 0");
			query("ALTER TABLE Temperature_Calendar ADD COLUMN [SetPoint_Max] FLOAT default 0");
			query("ALTER TABLE Temperature_Calendar ADD COLUMN [SetPoint_Avg] FLOAT default 0");
		}
		if (dbversion < 55)
		{
			query("DROP TABLE IF EXISTS [CustomImages]");
			query(sqlCreateCustomImages);
		}
		if (dbversion < 56)
		{
			std::stringstream szQuery2;
			std::vector<std::vector<std::string> > result2;
			std::string pHash;
			szQuery2 << "SELECT sValue FROM Preferences WHERE (Key='WebPassword')";
			result2 = query(szQuery2.str());
			if (!result2.empty())
			{
				std::string pwd = result2[0][0];
				if (pwd.size() != 32)
				{
					pHash = GenerateMD5Hash(base64_decode(pwd));
					szQuery2.clear();
					szQuery2.str("");
					szQuery2 << "UPDATE Preferences SET sValue='" << pHash << "' WHERE (Key='WebPassword')";
					query(szQuery2.str());
				}
			}

			szQuery2.clear();
			szQuery2.str("");
			szQuery2 << "SELECT sValue FROM Preferences WHERE (Key='SecPassword')";
			result2 = query(szQuery2.str());
			if (!result2.empty())
			{
				std::string pwd = result2[0][0];
				if (pwd.size() != 32)
				{
					pHash = GenerateMD5Hash(base64_decode(pwd));
					szQuery2.clear();
					szQuery2.str("");
					szQuery2 << "UPDATE Preferences SET sValue='" << pHash << "' WHERE (Key='SecPassword')";
					query(szQuery2.str());
				}
			}

			szQuery2.clear();
			szQuery2.str("");
			szQuery2 << "SELECT sValue FROM Preferences WHERE (Key='ProtectionPassword')";
			result2 = query(szQuery2.str());
			if (!result2.empty())
			{
				std::string pwd = result2[0][0];
				if (pwd.size() != 32)
				{
					pHash = GenerateMD5Hash(base64_decode(pwd));
					szQuery2.clear();
					szQuery2.str("");
					szQuery2 << "UPDATE Preferences SET sValue='" << pHash << "' WHERE (Key='ProtectionPassword')";
					query(szQuery2.str());
				}
			}
			szQuery2.clear();
			szQuery2.str("");
			szQuery2 << "SELECT ID, Password FROM Users";
			result2 = query(szQuery2.str());
			for (const auto &sd : result2)
			{
				std::string pwd = sd[1];
				if (pwd.size() != 32)
				{
					pHash = GenerateMD5Hash(base64_decode(pwd));
					szQuery2.clear();
					szQuery2.str("");
					szQuery2 << "UPDATE Users SET Password='" << pHash << "' WHERE (ID=" << sd[0] << ")";
					query(szQuery2.str());
				}
			}

			szQuery2.clear();
			szQuery2.str("");
			szQuery2 << "SELECT ID, Password FROM Hardware WHERE ([Type]==" << HTYPE_Domoticz << ")";
			result2 = query(szQuery2.str());
			for (const auto &sd : result2)
			{
				std::string pwd = sd[1];
				if (pwd.size() != 32)
				{
					pHash = GenerateMD5Hash(pwd);
					szQuery2.clear();
					szQuery2.str("");
					szQuery2 << "UPDATE Hardware SET Password='" << pHash << "' WHERE (ID=" << sd[0] << ")";
					query(szQuery2.str());
				}
			}
		}
		if (dbversion < 57)
		{
			//S0 Meter patch
			std::stringstream szQuery2;
			std::vector<std::vector<std::string> > result;
			szQuery2 << "SELECT ID, Mode1, Mode2, Mode3, Mode4 FROM HARDWARE WHERE ([Type]==" << HTYPE_S0SmartMeterUSB << ")";
			result = query(szQuery2.str());
			if (!result.empty())
			{
				for (const auto &sd : result)
				{
					std::stringstream szAddress;
					szAddress
						<< sd[1] << ";" << sd[2] << ";"
						<< sd[3] << ";" << sd[4] << ";"
						<< sd[1] << ";" << sd[2] << ";"
						<< sd[1] << ";" << sd[2] << ";"
						<< sd[1] << ";" << sd[2];
					szQuery2.clear();
					szQuery2.str("");
					szQuery2 << "UPDATE Hardware SET Address='" << szAddress.str() << "', Mode1=0, Mode2=0, Mode3=0, Mode4=0 WHERE (ID=" << sd[0] << ")";
					query(szQuery2.str());
				}
			}
		}
		if (dbversion < 58)
		{
			//Patch for new ZWave light sensor type
			std::stringstream szQuery2;
			std::vector<std::vector<std::string> > result;
			result = query("SELECT ID FROM Hardware WHERE ([Type] = 9) OR ([Type] = 21)");
			if (!result.empty())
			{
				for (const auto &sd : result)
				{
					szQuery2.clear();
					szQuery2.str("");
					//#define sTypeZWaveSwitch 0xA1
					szQuery2 << "UPDATE DeviceStatus SET SubType=" << 0xA1 << " WHERE ([Type]=" << pTypeLighting2 << ") AND (SubType=" << sTypeAC << ") AND (HardwareID=" << sd[0] << ")";
					query(szQuery2.str());
				}
			}
		}
		if (dbversion < 60)
		{
			query("ALTER TABLE SceneDevices ADD COLUMN [OnDelay] INTEGER default 0");
			query("ALTER TABLE SceneDevices ADD COLUMN [OffDelay] INTEGER default 0");
		}
		if (dbversion < 61)
		{
			query("ALTER TABLE DeviceStatus ADD COLUMN [Description] VARCHAR(200) DEFAULT ''");
		}
		if (dbversion < 62)
		{
			//Fix for Teleinfo hardware, where devices where created with Hardware_ID=0
			std::stringstream szQuery2;
			std::vector<std::vector<std::string> > result;
			result = query("SELECT ID FROM Hardware WHERE ([Type] = 19)");
			if (!result.empty())
			{
				int TeleInfoHWID = atoi(result[0][0].c_str());
				szQuery2 << "UPDATE DeviceStatus SET HardwareID=" << TeleInfoHWID << " WHERE ([HardwareID]=0)";
				query(szQuery2.str());
			}
		}
		if (dbversion < 63)
		{
			query("DROP TABLE IF EXISTS [TempVars]");
		}
		if (dbversion < 64)
		{
			FixDaylightSaving();
		}
		if (dbversion < 65)
		{
			//Patch for Toon, reverse counters
			std::stringstream szQuery;
			std::vector<std::vector<std::string> > result;
			std::vector<std::vector<std::string> > result2;
			std::vector<std::vector<std::string> > result3;
			szQuery << "SELECT ID FROM HARDWARE WHERE ([Type]==" << HTYPE_TOONTHERMOSTAT << ")";
			result = query(szQuery.str());
			for (const auto &sd : result)
			{
				int hwid = atoi(sd[0].c_str());

				szQuery.clear();
				szQuery.str("");
				szQuery << "SELECT ID FROM DeviceStatus WHERE (Type=" << pTypeP1Power << ") AND (HardwareID=" << hwid << ")";
				result2 = query(szQuery.str());
				for (const auto &sd : result2)
				{
					//First the shortlog
					szQuery.clear();
					szQuery.str("");
					szQuery << "SELECT ROWID, Value1, Value2, Value3, Value4, Value5, Value6 FROM MultiMeter WHERE (DeviceRowID==" << sd[0] << ")";
					result3 = query(szQuery.str());
					for (const auto &sd : result3)
					{
						//value1 = powerusage1;
						//value2 = powerdeliv1;
						//value5 = powerusage2;
						//value6 = powerdeliv2;
						//value3 = usagecurrent;
						//value4 = delivcurrent;
						szQuery.clear();
						szQuery.str("");
						szQuery << "UPDATE MultiMeter SET Value1=" << sd[5] << ", Value2=" << sd[6] << ", Value5=" << sd[1] << ", Value6=" << sd[2] << " WHERE (ROWID=" << sd[0] << ")";
						query(szQuery.str());
					}
					//Next for the calendar
					szQuery.clear();
					szQuery.str("");
					szQuery << "SELECT ROWID, Value1, Value2, Value3, Value4, Value5, Value6, Counter1, Counter2, Counter3, Counter4 FROM MultiMeter_Calendar WHERE (DeviceRowID==" << sd[0] << ")";
					result3 = query(szQuery.str());
					for (const auto &sd : result3)
					{
						szQuery.clear();
						szQuery.str("");
						szQuery << "UPDATE MultiMeter_Calendar SET Value1=" << sd[5] << ", Value2=" << sd[6] << ", Value5=" << sd[1] << ", Value6=" << sd[2] << ", Counter1=" << sd[9] << ", Counter2=" << sd[10] << ", Counter3=" << sd[7] << ", Counter4=" << sd[8] << " WHERE (ROWID=" << sd[0] << ")";
						query(szQuery.str());
					}
				}
			}
		}
		if (dbversion < 66)
		{
			query("ALTER TABLE Hardware ADD COLUMN [Mode6] CHAR default 0");
		}
		if (dbversion < 67)
		{
			//Enable all notification systems
			UpdatePreferencesVar("ProwlEnabled", 1);
			UpdatePreferencesVar("PushALotEnabled", 1);
			UpdatePreferencesVar("PushoverEnabled", 1);
			UpdatePreferencesVar("PushsaferEnabled", 1);
			UpdatePreferencesVar("ClickatellEnabled", 1);
		}
		if (dbversion < 68)
		{
			query("ALTER TABLE Notifications ADD COLUMN [CustomMessage] VARCHAR(300) DEFAULT ('')");
			query("ALTER TABLE Notifications ADD COLUMN [ActiveSystems] VARCHAR(300) DEFAULT ('')");
		}
		if (dbversion < 69)
		{
			//Serial Port patch (using complete port paths now)
			query("ALTER TABLE Hardware ADD COLUMN [SerialPort] VARCHAR(50) DEFAULT ('')");

			//Convert all serial hardware to use the new column
			std::stringstream szQuery;
			std::vector<std::vector<std::string> > result;
			szQuery << "SELECT ID,[Type],Port FROM Hardware";
			result = query(szQuery.str());
			if (!result.empty())
			{
				for (const auto &sd : result)
				{
					int hwId = atoi(sd[0].c_str());
					_eHardwareTypes hwtype = (_eHardwareTypes)atoi(sd[1].c_str());
					size_t Port = (size_t)atoi(sd[2].c_str());

					if (IsSerialDevice(hwtype))
					{
						char szSerialPort[50];
#if defined WIN32
						sprintf(szSerialPort, "COM%d", (int)Port);
#else
						bool bUseDirectPath = false;
						std::vector<std::string> serialports = GetSerialPorts(bUseDirectPath);
						if (bUseDirectPath)
						{
							if (Port >= serialports.size())
							{
								_log.Log(LOG_ERROR, "Serial Port out of range!...");
								continue;
							}
							strcpy(szSerialPort, serialports[Port].c_str());
						}
						else
						{
							sprintf(szSerialPort, "/dev/ttyUSB%d", (int)Port);
						}
#endif
						safe_query("UPDATE Hardware SET Port=0, SerialPort='%q' WHERE (ID=%d)",
							szSerialPort, hwId);
					}
				}
			}
		}
		if (dbversion < 70)
		{
			query("ALTER TABLE [WOLNodes] ADD COLUMN [Timeout] INTEGER DEFAULT 5");
		}
		if (dbversion < 71)
		{
			//Dropping debug cleanup triggers
			query("DROP TRIGGER IF EXISTS onTemperatureDelete");
			query("DROP TRIGGER IF EXISTS onRainDelete");
			query("DROP TRIGGER IF EXISTS onWindDelete");
			query("DROP TRIGGER IF EXISTS onUVDelete");
			query("DROP TRIGGER IF EXISTS onMeterDelete");
			query("DROP TRIGGER IF EXISTS onMultiMeterDelete");
			query("DROP TRIGGER IF EXISTS onPercentageDelete");
			query("DROP TRIGGER IF EXISTS onFanDelete");
		}
		if (dbversion < 72)
		{
			query("ALTER TABLE [Notifications] ADD COLUMN [SendAlways] INTEGER DEFAULT 0");
		}
		if (dbversion < 73)
		{
			if (!DoesColumnExistsInTable("Description", "DeviceStatus"))
			{
				query("ALTER TABLE DeviceStatus ADD COLUMN [Description] VARCHAR(200) DEFAULT ''");
			}
			query("ALTER TABLE Scenes ADD COLUMN [Description] VARCHAR(200) DEFAULT ''");
		}
		if (dbversion < 74)
		{
			if (!DoesColumnExistsInTable("Description", "DeviceStatus"))
			{
				query("ALTER TABLE DeviceStatus ADD COLUMN [Description] VARCHAR(200) DEFAULT ''");
			}
		}
		if (dbversion < 75)
		{
			//safe_query("UPDATE Hardware SET Username='%q', Password='%q' WHERE ([Type]=%d)",
			//	"Change_user_pass", "", HTYPE_THERMOSMART);
			if (!DoesColumnExistsInTable("Description", "DeviceStatus"))
			{
				query("ALTER TABLE DeviceStatus ADD COLUMN [Description] VARCHAR(200) DEFAULT ''");
			}
		}
		if (dbversion < 76)
		{
			if (!DoesColumnExistsInTable("Name", "MySensorsChilds"))
			{
				query("ALTER TABLE MySensorsChilds ADD COLUMN [Name] VARCHAR(100) DEFAULT ''");
			}
			if (!DoesColumnExistsInTable("UseAck", "MySensorsChilds"))
			{
				query("ALTER TABLE MySensorsChilds ADD COLUMN [UseAck] INTEGER DEFAULT 0");
			}
		}
		if (dbversion < 77)
		{
			//Simplify Scenes table, and add support for multiple activators
			query("ALTER TABLE Scenes ADD COLUMN [Activators] VARCHAR(200) DEFAULT ''");
			std::vector<std::vector<std::string> > result, result2;
			result = safe_query("SELECT ID, HardwareID, DeviceID, Unit, [Type], SubType, SceneType, ListenCmd FROM Scenes");
			if (!result.empty())
			{
				for (const auto &sd : result)
				{
					std::string Activator;
					result2 = safe_query("SELECT ID FROM DeviceStatus WHERE (HardwareID==%q) AND (DeviceID=='%q') AND (Unit==%q) AND ([Type]==%q) AND (SubType==%q)",
						sd[1].c_str(), sd[2].c_str(), sd[3].c_str(), sd[4].c_str(), sd[5].c_str());
					if (!result2.empty())
					{
						Activator = result2[0][0];
						if (sd[6] == "0") { //Scene
							Activator += ":" + sd[7];
						}
					}
					safe_query("UPDATE Scenes SET Activators='%q' WHERE (ID==%q)", Activator.c_str(), sd[0].c_str());
				}
			}
			//create a backup
			query("ALTER TABLE Scenes RENAME TO tmp_Scenes");
			//Create the new table
			query(sqlCreateScenes);
			//Copy values from tmp_Scenes back into our new table
			query(
				"INSERT INTO Scenes ([ID],[Name],[Favorite],[Order],[nValue],[SceneType],[LastUpdate],[Protected],[OnAction],[OffAction],[Description],[Activators])"
				"SELECT [ID],[Name],[Favorite],[Order],[nValue],[SceneType],[LastUpdate],[Protected],[OnAction],[OffAction],[Description],[Activators] FROM tmp_Scenes");
			//Drop the tmp table
			query("DROP TABLE tmp_Scenes");
		}
		if (dbversion < 78)
		{
			//Patch for soil moisture to use large ID
			result = safe_query("SELECT ID, DeviceID FROM DeviceStatus WHERE (Type=%d) AND (SubType=%d)", pTypeGeneral, sTypeSoilMoisture);
			if (!result.empty())
			{
				for (const auto &sd : result)
				{
					std::string idx = sd[0];
					int lid = atoi(sd[1].c_str());
					char szTmp[20];
					sprintf(szTmp, "%08X", lid);
					safe_query("UPDATE DeviceStatus SET DeviceID='%q' WHERE (ID='%q')", szTmp, idx.c_str());
				}
			}
		}
		if (dbversion < 79)
		{
			//MQTT filename for ca file
			query("ALTER TABLE Hardware ADD COLUMN [Extra] VARCHAR(200) DEFAULT ('')");
		}
		if (dbversion < 81)
		{
			// MQTT set default mode
			std::stringstream szQuery2;
			szQuery2 << "UPDATE Hardware SET Mode1=1 WHERE  ([Type]==" << HTYPE_MQTT << " )";
			query(szQuery2.str());
		}
		if (dbversion < 82)
		{
			//pTypeEngery sensor to new kWh sensor
			std::vector<std::vector<std::string> > result2;
			result2 = safe_query("SELECT ID, DeviceID FROM DeviceStatus WHERE ([Type] = %d)", pTypeENERGY);
			for (const auto &sd2 : result2)
			{
				//Change type to new sensor, and update ID
				int oldID = atoi(sd2[1].c_str());
				char szTmp[20];
				sprintf(szTmp, "%08X", oldID);
				safe_query("UPDATE DeviceStatus SET [DeviceID]='%s', [Type]=%d, [SubType]=%d, [Unit]=1 WHERE (ID==%s)", szTmp, pTypeGeneral, sTypeKwh, sd2[0].c_str());

				//meter table
				safe_query("UPDATE Meter SET Value=Value/100, Usage=Usage*10 WHERE DeviceRowID=%s", sd2[0].c_str());
				//meter_calendar table
				safe_query("UPDATE Meter_Calendar SET Value=Value/100, Counter=Counter/100 WHERE (DeviceRowID==%s)", sd2[0].c_str());
			}
		}
		if (dbversion < 83)
		{
			//Add hardware monitor as normal hardware class (if not already added)
			std::vector<std::vector<std::string> > result;
			result = safe_query("SELECT ID FROM Hardware WHERE (Type==%d)", HTYPE_System);
			if (result.empty())
			{
				safe_query("INSERT INTO Hardware (Name, Enabled, Type, Address, Port, Username, Password, Mode1, Mode2, Mode3, Mode4, Mode5, Mode6) VALUES ('Motherboard',1, %d,'127.0.0.1',8085,'','',0,0,0,0,0,0)", HTYPE_System);
			}
		}
		if (dbversion < 85)
		{
			//MySensors, default use ACK for Childs
			safe_query("UPDATE MySensorsChilds SET[UseAck] = 1 WHERE (ChildID != 255)");
		}
		if (dbversion < 86)
		{
			//MySensors add Name field
			query("ALTER TABLE MySensors ADD COLUMN [Name] VARCHAR(100) DEFAULT ''");
			safe_query("UPDATE MySensors SET [Name] = [SketchName]");
		}
		if (dbversion < 87)
		{
			//MySensors change waterflow percentage sensor to a real waterflow sensor
			std::stringstream szQuery;
			std::vector<std::vector<std::string> > result;
			szQuery << "SELECT HardwareID,NodeID,ChildID FROM MySensorsChilds WHERE ([Type]==" << 21 << ")";
			result = query(szQuery.str());
			for (const auto &sd : result)
			{
				int hwid = atoi(sd[0].c_str());
				int nodeid = atoi(sd[1].c_str());
				//int childid = atoi(sd[2].c_str());

				szQuery.clear();
				szQuery.str("");

				char szID[20];
				sprintf(szID, "%08X", nodeid);

				szQuery << "UPDATE DeviceStatus SET SubType=" << sTypeWaterflow << " WHERE ([Type]=" << pTypeGeneral << ") AND (SubType=" << sTypePercentage << ") AND (HardwareID=" << hwid << ") AND (DeviceID='" << szID << "')";
				query(szQuery.str());
			}
		}
		if (dbversion < 88)
		{
			query("ALTER TABLE DeviceStatus ADD COLUMN [Options] VARCHAR(1024) DEFAULT null");
		}
		if (dbversion < 89)
		{
			std::stringstream szQuery;
			szQuery << "UPDATE DeviceStatus SET [DeviceID]='0' || DeviceID WHERE ([Type]=" << pTypeGeneralSwitch << ") AND (SubType=" << sSwitchTypeSelector << ") AND length(DeviceID) = 7";
			query(szQuery.str());
		}
		if (dbversion < 90)
		{
			if (!DoesColumnExistsInTable("Interpreter", "EventMaster"))
			{
				query("ALTER TABLE EventMaster ADD COLUMN [Interpreter] VARCHAR(10) DEFAULT 'Blockly'");
			}
			if (!DoesColumnExistsInTable("Type", "EventMaster"))
			{
				query("ALTER TABLE EventMaster ADD COLUMN [Type] VARCHAR(10) DEFAULT 'All'");
			}
		}
		if (dbversion < 91)
		{
			//Add DomoticzInternal as normal hardware class (if not already added)
			int hwdID = -1;
			std::string securityPanelDeviceID = "148702"; // 0x00148702
			std::vector<std::vector<std::string> > result;
			result = safe_query("SELECT ID FROM Hardware WHERE (Type==%d)", HTYPE_DomoticzInternal);
			if (result.empty())
			{
				safe_query("INSERT INTO Hardware (Name, Enabled, Type, Address, Port, Username, Password, Mode1, Mode2, Mode3, Mode4, Mode5, Mode6) VALUES ('Domoticz Internal',1, %d,'',1,'','',0,0,0,0,0,0)", HTYPE_DomoticzInternal);
				result = safe_query("SELECT ID FROM Hardware WHERE (Type==%d)", HTYPE_DomoticzInternal);
			}
			if (!result.empty())
			{
				hwdID = atoi(result[0][0].c_str());
			}
			if (hwdID > 0)
			{
				// Update HardwareID for Security Panel device
				int oldHwdID = 1000;
				result = safe_query("SELECT ID FROM DeviceStatus WHERE (HardwareID==%d) AND (DeviceID='%q') AND (Type=%d) AND (SubType=%d)", oldHwdID, securityPanelDeviceID.c_str(), pTypeSecurity1, sTypeDomoticzSecurity);
				if (!result.empty())
				{
					safe_query("UPDATE DeviceStatus SET HardwareID=%d WHERE (HardwareID==%d) AND (DeviceID='%q') AND (Type=%d) AND (SubType=%d)", hwdID, oldHwdID, securityPanelDeviceID.c_str(), pTypeSecurity1, sTypeDomoticzSecurity);
				}
				// Update Name for Security Panel device
				result = safe_query("SELECT ID FROM DeviceStatus WHERE (HardwareID==%d) AND (DeviceID='%q') AND (Type=%d) AND (SubType=%d) AND Name='Unknown'", hwdID, securityPanelDeviceID.c_str(), pTypeSecurity1, sTypeDomoticzSecurity);
				if (!result.empty())
				{
					safe_query("UPDATE DeviceStatus SET Name='Domoticz Security Panel' WHERE (HardwareID==%d) AND (DeviceID='%q') AND (Type=%d) AND (SubType=%d) AND Name='Unknown'", hwdID, securityPanelDeviceID.c_str(), pTypeSecurity1, sTypeDomoticzSecurity);
				}
			}
		}
		if (dbversion < 92)
		{
			// Change DeviceStatus.Options datatype from VARCHAR(1024) to TEXT
			std::string tableName = "DeviceStatus";
			std::string fieldList = "[ID],[HardwareID],[DeviceID],[Unit],[Name],[Used],[Type],[SubType],[SwitchType],[Favorite],[SignalLevel],[BatteryLevel],[nValue],[sValue],[LastUpdate],[Order],[AddjValue],[AddjMulti],[AddjValue2],[AddjMulti2],[StrParam1],[StrParam2],[LastLevel],[Protected],[CustomImage],[Description],[Options]";
			std::stringstream szQuery;

			sqlite3_exec(m_dbase, "PRAGMA foreign_keys=off", nullptr, nullptr, nullptr);
			sqlite3_exec(m_dbase, "BEGIN TRANSACTION", nullptr, nullptr, nullptr);

			// Drop indexes and trigger
			safe_query("DROP TRIGGER IF EXISTS devicestatusupdate");
			// Save all table rows
			szQuery.clear();
			szQuery.str("");
			szQuery << "ALTER TABLE " << tableName << " RENAME TO _" << tableName << "_old";
			safe_query(szQuery.str().c_str());
			// Create new table
			safe_query(sqlCreateDeviceStatus);
			// Restore all table rows
			szQuery.clear();
			szQuery.str("");
			szQuery << "INSERT INTO " << tableName << " (" << fieldList << ") SELECT " << fieldList << " FROM _" << tableName << "_old";
			safe_query(szQuery.str().c_str());
			// Restore indexes and triggers
			safe_query(sqlCreateDeviceStatusTrigger);
			// Delete old table
			szQuery.clear();
			szQuery.str("");
			szQuery << "DROP TABLE IF EXISTS _" << tableName << "_old";
			safe_query(szQuery.str().c_str());

			sqlite3_exec(m_dbase, "END TRANSACTION", nullptr, nullptr, nullptr);
			sqlite3_exec(m_dbase, "PRAGMA foreign_keys=on", nullptr, nullptr, nullptr);
		}
		if (dbversion < 93)
		{
			if (!DoesColumnExistsInTable("Month", "Timers"))
			{
				query("ALTER TABLE Timers ADD COLUMN [Month] INTEGER DEFAULT 0");
			}
			if (!DoesColumnExistsInTable("MDay", "Timers"))
			{
				query("ALTER TABLE Timers ADD COLUMN [MDay] INTEGER DEFAULT 0");
			}
			if (!DoesColumnExistsInTable("Occurence", "Timers"))
			{
				query("ALTER TABLE Timers ADD COLUMN [Occurence] INTEGER DEFAULT 0");
			}
			if (!DoesColumnExistsInTable("Month", "SceneTimers"))
			{
				query("ALTER TABLE SceneTimers ADD COLUMN [Month] INTEGER DEFAULT 0");
			}
			if (!DoesColumnExistsInTable("MDay", "SceneTimers"))
			{
				query("ALTER TABLE SceneTimers ADD COLUMN [MDay] INTEGER DEFAULT 0");
			}
			if (!DoesColumnExistsInTable("Occurence", "SceneTimers"))
			{
				query("ALTER TABLE SceneTimers ADD COLUMN [Occurence] INTEGER DEFAULT 0");
			}
		}
		if (dbversion < 94)
		{
			std::stringstream szQuery;
			szQuery << "UPDATE Timers SET [Type]=[Type]+2 WHERE ([Type]>" << TTYPE_FIXEDDATETIME << ")";
			query(szQuery.str());
			szQuery.clear();
			szQuery.str("");
			szQuery << "UPDATE SceneTimers SET [Type]=[Type]+2 WHERE ([Type]>" << TTYPE_FIXEDDATETIME << ")";
			query(szQuery.str());
		}
		if (dbversion < 95)
		{
			if (!DoesColumnExistsInTable("Month", "SetpointTimers"))
			{
				query("ALTER TABLE SetpointTimers ADD COLUMN [Month] INTEGER DEFAULT 0");
			}
			if (!DoesColumnExistsInTable("MDay", "SetpointTimers"))
			{
				query("ALTER TABLE SetpointTimers ADD COLUMN [MDay] INTEGER DEFAULT 0");
			}
			if (!DoesColumnExistsInTable("Occurence", "SetpointTimers"))
			{
				query("ALTER TABLE SetpointTimers ADD COLUMN [Occurence] INTEGER DEFAULT 0");
			}
		}
		if (dbversion < 96)
		{
			if (!DoesColumnExistsInTable("Name", "MobileDevices"))
			{
				query("ALTER TABLE MobileDevices ADD COLUMN [Name] VARCHAR(100) DEFAULT ''");
			}
		}
		if (dbversion < 97)
		{
			//Patch for pTypeLighting2/sTypeZWaveSwitch to pTypeGeneralSwitch/sSwitchGeneralSwitch
			std::stringstream szQuery, szQuery2;
			std::vector<std::vector<std::string> > result, result2;
			result = query("SELECT ID FROM Hardware WHERE ([Type] = 9) OR ([Type] = 21)");
			if (!result.empty())
			{
				for (const auto &sd : result)
				{
					szQuery.clear();
					szQuery.str("");
					szQuery << "SELECT ID, DeviceID FROM DeviceStatus WHERE ([Type]=" << pTypeLighting2 << ") AND (SubType=" << 0xA1 << ") AND (HardwareID=" << sd[0] << ")";
					result2 = query(szQuery.str());
					if (!result2.empty())
					{
						for (const auto &sd : result2)
						{
							std::string ndeviceid = "0" + sd[1];
							szQuery2.clear();
							szQuery2.str("");
							//#define sTypeZWaveSwitch 0xA1
							szQuery2 << "UPDATE DeviceStatus SET DeviceID='" << ndeviceid << "', [Type]=" << pTypeGeneralSwitch << ", SubType=" << sSwitchGeneralSwitch << " WHERE (ID=" << sd[0] << ")";
							query(szQuery2.str());
						}
					}
				}
			}
		}
		if (dbversion < 98)
		{
			// Shorthen cookies validity to 30 days
			query("UPDATE UserSessions SET ExpirationDate = datetime(ExpirationDate, '-335 days')");
		}
		if (dbversion < 99)
		{
			//Convert depricated CounterType 'Time' to type Counter with options ValueQuantity='Time' & ValueUnits='Min'
			//Add options ValueQuantity='Count' to existing CounterType 'Counter'
			const unsigned char charNTYPE_TODAYTIME = 'm';
			std::stringstream szQuery, szQuery1, szQuery2, szQuery3;
			std::vector<std::vector<std::string> > result, result1;
			szQuery.clear();
			szQuery.str("");
			szQuery << "SELECT ID FROM Hardware"
				" WHERE (([Type] = " << HTYPE_Dummy << ") OR ([Type] = " << HTYPE_YouLess << "))";
			result = query(szQuery.str());
			if (!result.empty())
			{
				for (const auto &sd : result)
				{
					szQuery1.clear();
					szQuery1.str("");
					szQuery1 << "SELECT ID, DeviceID, SwitchType FROM DeviceStatus"
						" WHERE ((([Type]=" << pTypeRFXMeter << ") AND (SubType=" << sTypeRFXMeterCount << "))"
						" OR (([Type]=" << pTypeGeneral << ") AND (SubType=" << sTypeCounterIncremental << "))"
						" OR ([Type]=" << pTypeYouLess << "))"
						" AND ((SwitchType=" << MTYPE_COUNTER << ") OR (SwitchType=" << MTYPE_TIME << "))"
						" AND (HardwareID=" << sd[0] << ")";
					result1 = query(szQuery1.str());
					if (!result1.empty())
					{
						for (const auto &sd : result1)
						{
							uint64_t devidx = atoi(sd[0].c_str());
							_eMeterType switchType = (_eMeterType)atoi(sd[2].c_str());

							if (switchType == MTYPE_COUNTER)
							{
								//Add options to existing SwitchType 'Counter'
								SetDeviceOptions(devidx, BuildDeviceOptions("ValueQuantity:Count;ValueUnits:", false));
							}
							else if (switchType == MTYPE_TIME)
							{
								//Set default options
								SetDeviceOptions(devidx, BuildDeviceOptions("ValueQuantity:Time;ValueUnits:Min", false));

								//Convert to Counter
								szQuery2.clear();
								szQuery2.str("");
								szQuery2 << "UPDATE DeviceStatus"
									" SET SwitchType=" << MTYPE_COUNTER << " WHERE (ID=" << devidx << ")";
								query(szQuery2.str());

								//Update notifications 'Time' -> 'Counter'
								szQuery3.clear();
								szQuery3.str("");
								szQuery3 << "UPDATE Notifications"
									" SET Params=REPLACE(Params, '" << charNTYPE_TODAYTIME << ";', '" << Notification_Type_Desc(NTYPE_TODAYCOUNTER, 1) << ";')"
									" WHERE (DeviceRowID=" << devidx << ")";
								query(szQuery3.str());
							}
						}
					}
				}
			}
		}
		if (dbversion < 100)
		{
			//Convert temperature sensor type sTypeTEMP10 to sTypeTEMP5 for specified hardware classes
			std::stringstream szQuery, szQuery2;
			std::vector<std::vector<std::string> > result;
			szQuery << "SELECT ID FROM Hardware WHERE ( "
				<< "([Type] = " << HTYPE_OpenThermGateway << ") OR "
				<< "([Type] = " << HTYPE_OpenThermGatewayTCP << ") OR "
				<< "([Type] = " << HTYPE_DavisVantage << ") OR "
				<< "([Type] = " << HTYPE_System << ") OR "
				<< "([Type] = " << HTYPE_ICYTHERMOSTAT << ") OR "
				<< "([Type] = " << HTYPE_Meteostick << ") OR "
				<< "([Type] = " << HTYPE_PVOUTPUT_INPUT << ") OR "
				<< "([Type] = " << HTYPE_SBFSpot << ") OR "
				<< "([Type] = " << HTYPE_TE923 << ") OR "
				<< "([Type] = " << HTYPE_TOONTHERMOSTAT << ") OR "
				<< "([Type] = " << HTYPE_Wunderground << ") OR "
				<< "([Type] = " << HTYPE_DarkSky << ") OR "
				<< "([Type] = " << HTYPE_VisualCrossing << ") OR "
				<< "([Type] = " << HTYPE_AccuWeather << ") "
				<< ")";
			result = query(szQuery.str());
			if (!result.empty())
			{
				for (const auto &sd : result)
				{
					szQuery2.clear();
					szQuery2.str("");
					szQuery2 << "UPDATE DeviceStatus SET SubType=" << sTypeTEMP5 << " WHERE ([Type]==" << pTypeTEMP << ") AND (SubType==" << sTypeTEMP10 << ") AND (HardwareID=" << sd[0] << ")";
					query(szQuery2.str());
				}
			}
		}
		if (dbversion < 101)
		{
			//Convert TempHum sensor type sTypeTH2 to sTypeHUM1 for specified hardware classes
			std::stringstream szQuery, szQuery2;
			std::vector<std::vector<std::string> > result;
			szQuery << "SELECT ID FROM Hardware WHERE ( "
				<< "([Type] = " << HTYPE_DavisVantage << ") OR "
				<< "([Type] = " << HTYPE_TE923 << ") "
				<< ")";
			result = query(szQuery.str());
			if (!result.empty())
			{
				for (const auto &sd : result)
				{
					szQuery2.clear();
					szQuery2.str("");
					szQuery2 << "UPDATE DeviceStatus SET SubType=" << sTypeHUM1 << " WHERE ([Type]==" << pTypeHUM << ") AND (SubType==" << sTypeTH2 << ") AND (HardwareID=" << sd[0] << ")";
					query(szQuery2.str());
				}
			}
		}
		if (dbversion < 102)
		{
			// Remove old indexes
			query("drop index if exists f_idx;");
			query("drop index if exists fc_idx;");
			query("drop index if exists l_idx;");
			query("drop index if exists s_idx;");
			query("drop index if exists m_idx;");
			query("drop index if exists mc_idx;");
			query("drop index if exists mm_idx;");
			query("drop index if exists mmc_idx;");
			query("drop index if exists p_idx;");
			query("drop index if exists pc_idx;");
			query("drop index if exists r_idx;");
			query("drop index if exists rc_idx;");
			query("drop index if exists t_idx;");
			query("drop index if exists tc_idx;");
			query("drop index if exists u_idx;");
			query("drop index if exists uv_idx;");
			query("drop index if exists w_idx;");
			query("drop index if exists wc_idx;");
			// Add new indexes
			query("create index if not exists ds_hduts_idx	on DeviceStatus(HardwareID, DeviceID, Unit, Type, SubType);");
			query("create index if not exists f_id_idx		on Fan(DeviceRowID);");
			query("create index if not exists f_id_date_idx   on Fan(DeviceRowID, Date);");
			query("create index if not exists fc_id_idx	   on Fan_Calendar(DeviceRowID);");
			query("create index if not exists fc_id_date_idx  on Fan_Calendar(DeviceRowID, Date);");
			query("create index if not exists ll_id_idx	   on LightingLog(DeviceRowID);");
			query("create index if not exists ll_id_date_idx  on LightingLog(DeviceRowID, Date);");
			query("create index if not exists sl_id_idx	   on SceneLog(SceneRowID);");
			query("create index if not exists sl_id_date_idx  on SceneLog(SceneRowID, Date);");
			query("create index if not exists m_id_idx		on Meter(DeviceRowID);");
			query("create index if not exists m_id_date_idx   on Meter(DeviceRowID, Date);");
			query("create index if not exists mc_id_idx	   on Meter_Calendar(DeviceRowID);");
			query("create index if not exists mc_id_date_idx  on Meter_Calendar(DeviceRowID, Date);");
			query("create index if not exists mm_id_idx	   on MultiMeter(DeviceRowID);");
			query("create index if not exists mm_id_date_idx  on MultiMeter(DeviceRowID, Date);");
			query("create index if not exists mmc_id_idx	  on MultiMeter_Calendar(DeviceRowID);");
			query("create index if not exists mmc_id_date_idx on MultiMeter_Calendar(DeviceRowID, Date);");
			query("create index if not exists p_id_idx		on Percentage(DeviceRowID);");
			query("create index if not exists p_id_date_idx   on Percentage(DeviceRowID, Date);");
			query("create index if not exists pc_id_idx	   on Percentage_Calendar(DeviceRowID);");
			query("create index if not exists pc_id_date_idx  on Percentage_Calendar(DeviceRowID, Date);");
			query("create index if not exists r_id_idx		on Rain(DeviceRowID);");
			query("create index if not exists r_id_date_idx   on Rain(DeviceRowID, Date);");
			query("create index if not exists rc_id_idx	   on Rain_Calendar(DeviceRowID);");
			query("create index if not exists rc_id_date_idx  on Rain_Calendar(DeviceRowID, Date);");
			query("create index if not exists t_id_idx		on Temperature(DeviceRowID);");
			query("create index if not exists t_id_date_idx   on Temperature(DeviceRowID, Date);");
			query("create index if not exists tc_id_idx	   on Temperature_Calendar(DeviceRowID);");
			query("create index if not exists tc_id_date_idx  on Temperature_Calendar(DeviceRowID, Date);");
			query("create index if not exists u_id_idx		on UV(DeviceRowID);");
			query("create index if not exists u_id_date_idx   on UV(DeviceRowID, Date);");
			query("create index if not exists uv_id_idx	   on UV_Calendar(DeviceRowID);");
			query("create index if not exists uv_id_date_idx  on UV_Calendar(DeviceRowID, Date);");
			query("create index if not exists w_id_idx		on Wind(DeviceRowID);");
			query("create index if not exists w_id_date_idx   on Wind(DeviceRowID, Date);");
			query("create index if not exists wc_id_idx	   on Wind_Calendar(DeviceRowID);");
			query("create index if not exists wc_id_date_idx  on Wind_Calendar(DeviceRowID, Date);");
		}
		if (dbversion < 103)
		{
			FixDaylightSaving();
		}
		if (dbversion < 104)
		{
			//S0 Meter patch
			std::stringstream szQuery2;
			std::vector<std::vector<std::string> > result;
			szQuery2 << "SELECT ID, Address FROM Hardware WHERE ([Type]==" << HTYPE_S0SmartMeterUSB << ")";
			result = query(szQuery2.str());
			if (!result.empty())
			{
				for (const auto &sd : result)
				{
					szQuery2.clear();
					szQuery2.str("");
					szQuery2 << "UPDATE Hardware SET Extra='" << sd[1] << "', Address='' WHERE (ID=" << sd[0] << ")";
					query(szQuery2.str());
				}
			}
		}
		if (dbversion < 105)
		{
			if (!DoesColumnExistsInTable("AckTimeout", "MySensorsChilds"))
			{
				query("ALTER TABLE MySensorsChilds ADD COLUMN [AckTimeout] INTEGER DEFAULT 1200");
			}
		}
		if (dbversion < 106)
		{
			//Adjust Limited device id's to uppercase HEX
			std::stringstream szQuery2;
			std::vector<std::vector<std::string> > result;
			szQuery2 << "SELECT ID, DeviceID FROM DeviceStatus WHERE ([Type]==" << pTypeColorSwitch << ")";
			result = query(szQuery2.str());
			if (!result.empty())
			{
				for (const auto &sd : result)
				{
					szQuery2.clear();
					szQuery2.str("");
					uint32_t lID;
					std::stringstream s_strid;
					s_strid << std::hex << sd[1];
					s_strid >> lID;

					if (lID > 9)
					{
						char szTmp[10];
						sprintf(szTmp, "%08X", lID);
						szQuery2 << "UPDATE DeviceStatus SET DeviceID='" << szTmp << "' WHERE (ID=" << sd[0] << ")";
						query(szQuery2.str());
					}
				}
			}
		}
		if (dbversion < 107)
		{
			if (!DoesColumnExistsInTable("User", "LightingLog"))
			{
				query("ALTER TABLE LightingLog ADD COLUMN [User] VARCHAR(100) DEFAULT ('')");
			}
		}
		if (dbversion < 108)
		{
			//Fix possible HTTP notifier problem
			std::string sValue;
			GetPreferencesVar("HTTPPostContentType", sValue);
			if ((sValue.size() > 100) || (sValue.empty()))
			{
				sValue = "application/json";
				std::string sencoded = base64_encode(sValue);
				UpdatePreferencesVar("HTTPPostContentType", sencoded);
			}
		}
		if (dbversion < 109)
		{
			query("INSERT INTO TimerPlans (ID, Name) VALUES (0, 'default')");
			query("INSERT INTO TimerPlans (ID, Name) VALUES (1, 'Holiday')");
		}
		if (dbversion < 110)
		{
			query("ALTER TABLE Hardware RENAME TO tmp_Hardware;");
			query(sqlCreateHardware);
			query("INSERT INTO Hardware(ID, Name, Enabled, Type, Address, Port, SerialPort, Username, Password, Extra, Mode1, Mode2, Mode3, Mode4, Mode5, Mode6, DataTimeout) SELECT ID, Name, Enabled, Type, Address, Port, SerialPort, Username, Password, Extra, Mode1, Mode2, Mode3, Mode4, Mode5, Mode6, DataTimeout FROM tmp_Hardware;");
			query("DROP TABLE tmp_Hardware;");

			result = safe_query("SELECT ID, Extra FROM Hardware WHERE Type=%d", HTYPE_HTTPPOLLER);
			if (!result.empty())
			{
				std::stringstream szQuery2;
				for (const auto &sd : result)
				{
					std::string id = sd[0];
					std::string extra = sd[1];
					std::string extraBase64 = base64_encode(extra);
					szQuery2.clear();
					szQuery2.str("");
					szQuery2 << "UPDATE Hardware SET Mode1=0, Extra='%s' WHERE (ID=" << id << ")";
					safe_query(szQuery2.str().c_str(), extraBase64.c_str());
				}
			}
		}
		if (dbversion < 111)
		{
			//SolarEdge API, no need for Serial Number anymore
			std::stringstream szQuery2;
			std::vector<std::vector<std::string> > result;
			szQuery2 << "SELECT ID, Password FROM Hardware WHERE ([Type]==" << HTYPE_SolarEdgeAPI << ")";
			result = query(szQuery2.str());
			if (!result.empty())
			{
				for (const auto &sd : result)
				{
					safe_query("UPDATE Hardware SET Username='%q', Password='' WHERE (ID=%s)", sd[1].c_str(), sd[0].c_str());
				}
			}
		}
		if (dbversion < 112)
		{
			//Fix for MySensor general switch with wrong subtype
			std::stringstream szQuery2;
			std::vector<std::vector<std::string> > result;
			szQuery2 << "SELECT ID FROM Hardware WHERE ([Type]==" << HTYPE_MySensorsTCP << ") OR ([Type]==" << HTYPE_MySensorsUSB << ")";
			result = query(szQuery2.str());
			if (!result.empty())
			{
				for (const auto &sd : result)
				{
					szQuery2.clear();
					szQuery2.str("");
					szQuery2 << "UPDATE DeviceStatus SET SubType=" << sSwitchTypeAC << " WHERE ([Type]==" << pTypeGeneralSwitch << ") AND (SubType==" << sTypeAC << ") AND (HardwareID=" << sd[0] << ")";
					query(szQuery2.str());
				}
			}
		}
		if (dbversion < 113)
		{
			//Patch for new 1-Wire subtypes
			std::stringstream szQuery2;
			std::vector<std::vector<std::string> > result;
			szQuery2 << "SELECT ID FROM Hardware WHERE ([Type]==" << HTYPE_1WIRE << ")";
			result = query(szQuery2.str());
			if (!result.empty())
			{
				for (const auto &sd : result)
				{
					safe_query("UPDATE DeviceStatus SET SubType='%d' WHERE ([Type]==%d) AND (SubType==%d) AND (HardwareID=%s)",
						sTypeTEMP5, pTypeTEMP, sTypeTEMP10, sd[0].c_str());

					safe_query("UPDATE DeviceStatus SET SubType='%d' WHERE ([Type]==%d) AND (SubType==%d) AND (HardwareID=%s)",
						sTypeHUM1, pTypeHUM, sTypeHUM2, sd[0].c_str());
				}
			}
		}
		if (dbversion < 114)
		{
			//Set default values for new parameters in EcoDevices and Teleinfo EDF
			std::stringstream szQuery1, szQuery2;
			szQuery1 << "UPDATE Hardware SET Mode1 = 0, Mode2 = 60 WHERE Type =" << HTYPE_ECODEVICES;
			query(szQuery1.str());
			szQuery2 << "UPDATE Hardware SET Mode1 = 0, Mode2 = 0, Mode3 = 60 WHERE Type =" << HTYPE_TeleinfoMeter;
			query(szQuery2.str());
		}
		if (dbversion < 115)
		{
			//Patch for Evohome Web
			std::stringstream szQuery2;
			std::vector<std::vector<std::string> > result;
			szQuery2 << "SELECT ID, Name, Mode1, Mode2, Mode3, Mode4, Mode5 FROM Hardware WHERE ([Type]==" << HTYPE_EVOHOME_WEB << ")";
			result = query(szQuery2.str());
			if (!result.empty())
			{
				for (const auto &sd : result)
				{
					std::string lowerName = "fitbit";
					const bool isLongEnoughForFitbit = sd[1].size() >= lowerName.size();
					if (isLongEnoughForFitbit)
					{
						for (uint8_t i = 0; i < lowerName.size(); i++)
							lowerName[i] = sd[1][i] | 0x20;
					}
					if (isLongEnoughForFitbit && lowerName == "fitbit")
						safe_query("DELETE FROM Hardware WHERE ID=%s", sd[0].c_str());
					else
					{
						int newParams = (sd[3] == "0") ? 0 : 1;
						if (sd[4] == "1")
							newParams += 2;
						if (sd[5] == "1")
							newParams += 4;
						safe_query("UPDATE Hardware SET Mode2=%d, Mode3=%s, Mode4=0, Mode5=0 WHERE ID=%s", newParams, sd[6].c_str(), sd[0].c_str());
						safe_query("UPDATE DeviceStatus SET StrParam1='' WHERE HardwareID=%s", sd[0].c_str());
					}
				}
			}
		}
		if (dbversion < 116)
		{
			//Patch for GCM/FCM
			safe_query("UPDATE MobileDevices SET Active=1");
			if (!DoesColumnExistsInTable("DeviceType", "MobileDevices"))
			{
				query("ALTER TABLE MobileDevices ADD COLUMN [DeviceType] VARCHAR(100) DEFAULT ('')");
			}
		}
		if (dbversion < 117)
		{
			//Add Protocol for Camera (HTTP/HTTPS/...)
			if (!DoesColumnExistsInTable("Protocol", "Cameras"))
			{
				query("ALTER TABLE Cameras ADD COLUMN [Protocol] INTEGER DEFAULT 0");
			}
		}
		if (dbversion < 118)
		{
			//Delete script that could crash domoticz (maybe the dev can have a look?)
			std::string sfile = szUserDataFolder + "scripts/python/script_device_PIRsmarter.py";
			std::remove(sfile.c_str());
		}
		if (dbversion < 119)
		{
			//change Disable Event System to Enable Event System
			int nValue = 0;
			if (GetPreferencesVar("DisableEventScriptSystem", nValue))
			{
				UpdatePreferencesVar("EnableEventScriptSystem", !nValue);
			}
			DeletePreferencesVar("DisableEventScriptSystem");
		}
		if (dbversion < 120)
		{
			// remove old dzVents dirs
			std::string dzv_Dir, dzv_scripts;
#ifdef WIN32
			dzv_Dir = szUserDataFolder + "scripts\\dzVents\\generated_scripts\\";
			dzv_scripts = szUserDataFolder + "scripts\\dzVents\\";
#else
			dzv_Dir = szUserDataFolder + "scripts/dzVents/generated_scripts/";
			dzv_scripts = szUserDataFolder + "scripts/dzVents/";
#endif
			const std::string
				dzv_rm_Dir1 = dzv_scripts + "runtime",
				dzv_rm_Dir2 = dzv_scripts + "documentation";

			if ((file_exist(dzv_rm_Dir1.c_str()) || file_exist(dzv_rm_Dir2.c_str())) &&
				!szUserDataFolder.empty())
			{
				std::string errorPath;
				if (int returncode = RemoveDir(dzv_rm_Dir1 + "|" + dzv_rm_Dir2, errorPath))
					_log.Log(LOG_ERROR, "EventSystem: (%d) Could not remove %s, please remove manually!", returncode, errorPath.c_str());
			}
		}
		if (dbversion < 121)
		{
			// incorrect call to hardware class from mainworker: move Evohome installation parameters from Mode5 to unused Mode3
			std::stringstream szQuery2;
			std::vector<std::vector<std::string> > result;
			szQuery2 << "SELECT ID, Mode5 FROM Hardware WHERE ([Type]==" << HTYPE_EVOHOME_WEB << ")";
			result = query(szQuery2.str());
			if (!result.empty())
			{
				for (const auto &sd : result)
				{
					safe_query("UPDATE Hardware SET Mode3='%q', Mode5='' WHERE (ID=%s)", sd[1].c_str(), sd[0].c_str());
				}
			}
		}
		if (dbversion < 122)
		{
			//Patch for Darksky ozone sensor
			std::stringstream szQuery2;
			std::vector<std::vector<std::string> > result;
			std::vector<std::vector<std::string> > result2;
			std::vector<std::vector<std::string> > result3;
			szQuery2 << "SELECT ID FROM Hardware WHERE ([Type]==" << HTYPE_DarkSky << ")";
			result = query(szQuery2.str());
			if (!result.empty())
			{
				for (const auto &sd : result)
				{
					szQuery2.clear();
					szQuery2.str("");
					szQuery2 << "SELECT ID FROM DeviceStatus WHERE ([Type]=" << (int)pTypeGeneral << ") AND (SubType=" << (int)sTypeSolarRadiation << ") AND (HardwareID=" << sd[0] << ")";
					result2 = query(szQuery2.str());

					for (const auto &sd : result2)
					{
						//Change device type
						szQuery2.clear();
						szQuery2.str("");
						szQuery2 << "UPDATE DeviceStatus SET SubType=" << (int)sTypeCustom << ", DeviceID='00000100', Options='1;DU' WHERE (ID=" << sd[0] << ")";
						query(szQuery2.str());

						//change log
						szQuery2.clear();
						szQuery2.str("");
						szQuery2 << "SELECT Value, Date FROM Meter WHERE ([DeviceRowID]=" << sd[0] << ")";
						result3 = query(szQuery2.str());

						for (const auto &sd3 : result3)
						{
							szQuery2.clear();
							szQuery2.str("");
							szQuery2 << "INSERT INTO Percentage (DeviceRowID, Percentage, Date) VALUES (" << sd[0] << ", " << (float)atof(sd3[0].c_str()) / 10.0F << ", '"
								 << sd3[1] << "')";
							query(szQuery2.str());
						}
						szQuery2.clear();
						szQuery2.str("");
						szQuery2 << "DELETE FROM Meter WHERE ([DeviceRowID]=" << sd[0] << ")";
						query(szQuery2.str());

						szQuery2.clear();
						szQuery2.str("");
						szQuery2 << "SELECT Value1, Value2, Value3, Date FROM MultiMeter_Calendar WHERE ([DeviceRowID]=" << sd[0] << ")";
						result3 = query(szQuery2.str());

						for (const auto &sd3 : result3)
						{
							szQuery2.clear();
							szQuery2.str("");
							float percentage_min = (float)atof(sd3[0].c_str()) / 10.0F;
							float percentage_max = (float)atof(sd3[1].c_str()) / 10.0F;
							float percentage_avg = (float)atof(sd3[2].c_str()) / 10.0F;
							szQuery2 << "INSERT INTO Percentage_Calendar (DeviceRowID, Percentage_Min, Percentage_Max, Percentage_Avg, Date) VALUES (" << sd[0] << ", " << percentage_min << ", " << percentage_max << ", " << percentage_avg << ", '" << sd3[3] << "')";
							query(szQuery2.str());
						}
						szQuery2.clear();
						szQuery2.str("");
						szQuery2 << "DELETE FROM Meter_Calendar WHERE ([DeviceRowID]=" << sd[0] << ")";
						query(szQuery2.str());
					}
				}
			}
		}
		if (dbversion < 124)
		{
			query("ALTER TABLE DeviceStatus ADD COLUMN [Color] TEXT DEFAULT NULL");
			query("ALTER TABLE Timers ADD COLUMN [Color] TEXT DEFAULT NULL");
			query("ALTER TABLE SceneDevices ADD COLUMN [Color] TEXT DEFAULT NULL");

			std::stringstream szQuery2;
			std::vector<std::vector<std::string> > result;
			std::vector<std::vector<std::string> > result2;

			//Convert stored Hue in Timers to color
			result = query("SELECT ID, Hue FROM Timers WHERE (Hue!=0)");
			if (!result.empty())
			{
				for (const auto &sd : result)
				{
					int r, g, b;

					//convert hue to RGB
					float iHue = float(atof(sd[1].c_str()));
					hsb2rgb(iHue, 1.0F, 1.0F, r, g, b, 255);

					_tColor color = _tColor(r, g, b, 0, 0, ColorModeRGB);
					szQuery2.clear();
					szQuery2.str("");
					szQuery2 << "UPDATE Timers SET Color='" << color.toJSONString() << "' WHERE (ID=" << sd[0] << ")";
					query(szQuery2.str());
				}
			}

			//Convert stored Hue in SceneDevices to color
			result = query("SELECT ID, Hue FROM SceneDevices WHERE (Hue!=0)");
			if (!result.empty())
			{
				for (const auto &sd : result)
				{
					int r, g, b;

					//convert hue to RGB
					float iHue = float(atof(sd[1].c_str()));
					hsb2rgb(iHue, 1.0F, 1.0F, r, g, b, 255);

					_tColor color = _tColor(r, g, b, 0, 0, ColorModeRGB);
					szQuery2.clear();
					szQuery2.str("");
					szQuery2 << "UPDATE SceneDevices SET Color='" << color.toJSONString() << "' WHERE (ID=" << sd[0] << ")";
					query(szQuery2.str());
				}
			}
		}
		if (dbversion < 125)
		{
			std::string sFile = szWWWFolder + "/js/domoticz.js.gz";
			std::remove(sFile.c_str());
		}
		if (dbversion < 126)
		{
			std::string sFile = szWWWFolder + "/js/domoticzdevices.js.gz";
			std::remove(sFile.c_str());
		}
		if (dbversion < 127)
		{
			safe_query("UPDATE Hardware SET Mode2 = 3 WHERE Type = %d", HTYPE_Philips_Hue);
		}
		if (dbversion < 128)
		{
			//Two more files to remove
			std::remove(std::string(szWWWFolder + "/js/domoticzblocks.js.gz").c_str());
			std::remove(std::string(szWWWFolder + "/js/domoticzblocks_messages_en.js.gz").c_str());

			// Check for selector action url's that are UrlEncoded and convert to non-encoded url's
			std::vector<std::vector<std::string>> result;

			// Get all selector devices
			result = safe_query("SELECT ID, Options FROM DeviceStatus WHERE (SwitchType=%d)", STYPE_Selector);
			for (const auto &sd : result)
			{
				std::string idx = sd[0];
				std::string sOptions = sd[1];
				if (!sOptions.empty())
				{
					std::map<std::string, std::string> options = BuildDeviceOptions(sOptions, true);
					std::string levelActions = options["LevelActions"];

					if (!levelActions.empty())
					{
						std::string laLower(levelActions);
						stdlower(laLower);

						if (laLower.find("http%3a//") != std::string::npos || laLower.find("https%3a//") != std::string::npos)
						{
							options["LevelActions"] = CURLEncode::URLDecode(levelActions);
							uint64_t ullidx = std::stoull(idx);
							SetDeviceOptions(ullidx, options);
						}
					}
				}
			}
		}
		if (dbversion < 129)
		{
			//Put floorplan images into the database
			if (!DoesColumnExistsInTable("Image", "Floorplans"))
			{
				query("ALTER TABLE Floorplans ADD COLUMN [Image] BLOB");
			}

			//Move image files into database
			//Get Dynamic Theme Files
			std::map<std::string, int> _FloorplanFiles;
			GetDirFilesRecursive(szWWWFolder + "/images/floorplans/", _FloorplanFiles);

			for (const auto &sd : _FloorplanFiles)
			{
				std::string tname(sd.first);
				stdlower(tname);

				if (
					(tname.find(".jpg") == std::string::npos)
					&& (tname.find(".jpeg") == std::string::npos)
					&& (tname.find(".png") == std::string::npos)
					&& (tname.find(".bmp") == std::string::npos)
					&& (tname.find(".gif") == std::string::npos)
					)
					continue; //not an image file

				std::string sname = sd.first.substr(szWWWFolder.size() + 1);
				//Find the image file in our database
				std::vector<std::vector<std::string> > result;
				result = safe_query("SELECT ID FROM Floorplans WHERE (ImageFile == '%q') COLLATE NOCASE", sname.c_str());
				if (result.empty())
				{
					//could be our example sketch, or left over images, add it to the database
					std::string vname = sname.substr(strlen("images/floorplans/"));
					size_t tpos = vname.rfind('.');
					if (tpos != std::string::npos)
					{
						vname = vname.substr(0, tpos);
					}
					safe_query("INSERT INTO Floorplans ([Name],[ImageFile]) VALUES('%q','%q')", vname.c_str(), sname.c_str());
					result = safe_query("SELECT ID FROM Floorplans WHERE (ImageFile == '%q')", sname.c_str());
				}
				if (!result.empty())
				{
					std::string sID = result[0][0];
					std::ifstream is(sd.first.c_str(), std::ios::in | std::ios::binary);
					if (is)
					{
						std::string cfile;
						cfile.append((std::istreambuf_iterator<char>(is)),
							(std::istreambuf_iterator<char>()));
						is.close();

						if (safe_UpdateBlobInTableWithID("Floorplans", "Image", sID, cfile))
							std::remove(sd.first.c_str());
						else
							_log.Log(LOG_ERROR, "SQL: Problem converting floorplan image into database! ");
					}
				}
			}
			//Remove ImageFile column
			query("ALTER TABLE Floorplans RENAME TO tmp_Floorplans;");
			query("CREATE TABLE[Floorplans]([ID] INTEGER PRIMARY KEY, [Name] VARCHAR(200) NOT NULL, [Image] BLOB, [Order] INTEGER BIGINT(10) default 0, [ScaleFactor] Float default 1.0);");

			query(
				"INSERT INTO Floorplans ([ID],[Name],[Image],[Order],[ScaleFactor]) "
				"SELECT [ID],[Name],[Image],[Order],[ScaleFactor] "
				"FROM tmp_Floorplans");

			query("DROP TABLE tmp_Floorplans;");
		}
		if (dbversion < 130)
		{
			//Patch for energymeters to store calculated or device energy usage in options map
			result = safe_query("SELECT ID, Options FROM DeviceStatus WHERE (Type=%d) AND (SubType=%d)", pTypeGeneral, sTypeKwh);
			if (!result.empty())
			{
				for (const auto &sd : result)
				{
					std::string idx = sd[0];
					std::string EnergyMeterMode = sd[1];
					if (EnergyMeterMode == "1")
					{
						uint64_t ullidx = std::stoull(idx);
						SetDeviceOptions(ullidx, BuildDeviceOptions("EnergyMeterMode:" + EnergyMeterMode, false));
					}
				}
			}
		}
		if (dbversion < 131)
		{
			query("DROP TABLE IF EXISTS [EventActions]");
		}
		if (dbversion < 132)
		{
			//Patch for PhilipsHue pTypeLighting2/sTypeAC to pTypeGeneralSwitch/sSwitchGeneralSwitch
			std::stringstream szQuery;
			std::vector<std::vector<std::string> > result, result2;
			szQuery.clear();
			szQuery.str("");
			szQuery << "SELECT ID FROM Hardware WHERE ([Type]==" << HTYPE_Philips_Hue << ")";
			result = query(szQuery.str());
			if (!result.empty())
			{
				for (const auto &sd : result)
				{
					szQuery.clear();
					szQuery.str("");
					szQuery << "SELECT ID, DeviceID FROM DeviceStatus WHERE ([Type]=" << pTypeLighting2 << ") AND (SubType=" << sTypeAC << ") AND (HardwareID=" << sd[0] << ")";
					result2 = query(szQuery.str());
					if (!result2.empty())
					{
						for (const auto &sd : result2)
						{
							std::string ndeviceid = "0" + sd[1];

							szQuery.clear();
							szQuery.str("");
							szQuery << "UPDATE DeviceStatus SET DeviceID='" << ndeviceid << "', [Type]=" << pTypeGeneralSwitch << ", SubType=" << sSwitchGeneralSwitch << " WHERE (ID=" << sd[0] << ")";
							query(szQuery.str());
						}
					}
				}
			}
		}
		if (dbversion < 134)
		{
			query("ALTER TABLE Hardware RENAME TO tmp_Hardware;");
			query(sqlCreateHardware);
			query("INSERT INTO Hardware(ID, Name, Enabled, Type, Address, Port, SerialPort, Username, Password, Extra, Mode1, Mode2, Mode3, Mode4, Mode5, Mode6, DataTimeout) SELECT ID, Name, Enabled, Type, Address, Port, SerialPort, Username, Password, Extra, Mode1, Mode2, Mode3, Mode4, Mode5, Mode6, DataTimeout FROM tmp_Hardware;");
			query("DROP TABLE tmp_Hardware;");
		}
		if (dbversion < 135)
		{
		}
		if (dbversion < 136)
		{
			//SolarEdge WEB API Frequency sensor change from Percentage to Custom type
			std::stringstream szQuery;
			std::vector<std::vector<std::string> > hwResult, dsResult;
			szQuery << "SELECT ID FROM Hardware WHERE ([Type]==" << HTYPE_SolarEdgeAPI << ")";
			hwResult = query(szQuery.str());
			if (!hwResult.empty())
			{
				for (const auto &sd : hwResult)
				{
					szQuery.clear();
					szQuery.str("");
					szQuery << "SELECT ID, DeviceID FROM DeviceStatus WHERE ([Type]=" << pTypeGeneral << ") AND (SubType=" << sTypePercentage << ") AND (HardwareID=" << sd[0] << ")";
					dsResult = query(szQuery.str());
					if (!dsResult.empty())
					{
						for (const auto &sd : dsResult)
						{
							int id = atoi(sd[1].c_str());
							char szTmp[20];
							sprintf(szTmp, "%06X01", id);

							szQuery.clear();
							szQuery.str("");
							szQuery << "UPDATE DeviceStatus SET DeviceID='" << szTmp << "', [Type]=" << pTypeGeneral << ", SubType=" << sTypeCustom << ", Options=\"1;Hz\" WHERE (ID=" << sd[0] << ")";
							query(szQuery.str());
						}
					}
				}
			}
		}
		if (dbversion < 137)
		{
			// Patch for OpenWebNetTCP: update unit and deviceID for Alert devices, update subtype for GeneralSwitch devices
			std::stringstream szQuery;
			std::vector<std::vector<std::string> > result, result2;
			szQuery << "SELECT ID FROM Hardware WHERE ([Type]==" << HTYPE_OpenWebNetTCP << ")";
			result = query(szQuery.str());
			if (!result.empty())
			{
				for (const auto &sd : result)
				{
					szQuery.clear();
					szQuery.str("");
					szQuery << "SELECT ID, DeviceID, SubType FROM DeviceStatus WHERE (HardwareID=" << sd[0] << ")";
					result2 = query(szQuery.str());

					if (!result2.empty())
					{
						for (const auto &sd : result2)
						{
							int sub_type = atoi(sd[2].c_str());
							uint32_t NodeID;
							std::stringstream s_strid;
							s_strid << std::hex << sd[1];
							s_strid >> NodeID;

							if (sub_type == sTypeAlert)
							{
								NodeID = NodeID & 0x000000ff;
								if (NodeID > 8) NodeID = 0xff - NodeID + 17; // update id BURGLAR status to allow the 'id bus interface'

								char ndeviceid[10];
								sprintf(ndeviceid, "%u", NodeID);

								_log.Log(LOG_STATUS, "COpenWebNetTCP: ID:%s, DeviceID change from %s to %s!", sd[0].c_str(), sd[1].c_str(), ndeviceid);

								szQuery.clear();
								szQuery.str("");
								szQuery << "UPDATE DeviceStatus SET DeviceID='" << ndeviceid << "', Unit=1 WHERE (ID=" << sd[0] << ")";
								query(szQuery.str());
							}
							else if ((sub_type == sSwitchBlindsT1) || (sub_type == sSwitchLightT1) || (sub_type == sSwitchContactT1) || (sub_type == sSwitchAuxiliaryT1))
							{
								char ndeviceid[10];
								sprintf(ndeviceid, "%07X", NodeID);

								_log.Log(LOG_STATUS, "COpenWebNetTCP: ID:%s, DeviceID change from %s to %s!", sd[0].c_str(), sd[1].c_str(), ndeviceid);
								szQuery.clear();
								szQuery.str("");
								szQuery << "UPDATE DeviceStatus SET DeviceID='" << ndeviceid << "', Type='" << pTypeLighting2 << "', SubType='" << sTypeAC << "' WHERE (ID=" << sd[0] << ")";
								query(szQuery.str());
							}
						}
					}
				}
			}
		}
		if (dbversion < 138)
		{
			query("ALTER TABLE SharedDevices ADD COLUMN [Favorite] INTEGER DEFAULT 0");
			query("UPDATE SharedDevices SET Favorite = 1 WHERE DeviceRowID IN (SELECT ID FROM DeviceStatus WHERE (Favorite=1))");
		}
		if (dbversion < 139)
		{
			if (!DoesColumnExistsInTable("User", "SceneLog"))
			{
				query("ALTER TABLE SceneLog ADD COLUMN [User] VARCHAR(100) DEFAULT ('')");
			}
		}
		if (dbversion < 140)
		{
			query("ALTER TABLE SharedDevices ADD COLUMN [Order] INTEGER BIGINT(10) default 0");

			//Migrate all Pushers into one table
			safe_query("UPDATE PushLink SET PushType = %d", CBasePush::PushType::PUSHTYPE_INFLUXDB);

			struct _tPushHelper
			{
				std::string DBName;
				CBasePush::PushType PushType;
				_tPushHelper(const std::string& dbname, const CBasePush::PushType pushtype)
				{
					DBName = dbname;
					PushType = pushtype;
				}
			};
			std::vector<_tPushHelper> dbToMigrate{ _tPushHelper("HttpLink", CBasePush::PushType::PUSHTYPE_HTTP),
							       _tPushHelper("GooglePubSubLink", CBasePush::PushType::PUSHTYPE_GOOGLE_PUB_SUB),
							       _tPushHelper("FibaroLink", CBasePush::PushType::PUSHTYPE_FIBARO) };

			for (const auto &sd : dbToMigrate)
			{
				safe_query("INSERT INTO PushLink (PushType, DeviceID, DelimitedValue, TargetType, TargetVariable, "
					   "TargetDeviceID, TargetProperty, Enabled, IncludeUnit) "
					   "SELECT %d, [DeviceID], [DelimitedValue], [TargetType], [TargetVariable], [TargetDeviceID], "
					   "[TargetProperty], [Enabled], [IncludeUnit] FROM %s",
					   sd.PushType, sd.DBName.c_str());
				safe_query("DROP TABLE %s", sd.DBName.c_str());
			}
			//Change DeviceID to DeviceRowID
			query("ALTER TABLE PushLink RENAME TO tmp_PushLink");
			query(sqlCreatePushLink);
			//Copy values from tmp_PushLink back into our new table
			query(
				"INSERT INTO PushLink (PushType, DeviceRowID, DelimitedValue, TargetType, TargetVariable, TargetDeviceID, TargetProperty, Enabled, IncludeUnit) "
				"SELECT [PushType], [DeviceID], [DelimitedValue], [TargetType], [TargetVariable], [TargetDeviceID], [TargetProperty], [Enabled], [IncludeUnit] FROM tmp_PushLink");
			query("DROP TABLE tmp_PushLink");
		}
		if (dbversion < 141)
		{
			// Patch for OpenWebNetTCP: update unit and deviceID for Alert devices, update subtype for GeneralSwitch devices
			std::stringstream szQuery;
			std::vector<std::vector<std::string> > result;
			szQuery << "SELECT ID FROM Hardware WHERE ([Type]==" << HTYPE_OpenWebNetTCP << ")";
			result = query(szQuery.str());
			if (!result.empty())
			{
				for (const auto &sd : result)
				{
					safe_query("UPDATE DeviceStatus SET DeviceID='0' || DeviceID, Type=%d, SubType=%d WHERE (HardwareID=%s AND Type=%d AND SubType=%d)", pTypeGeneralSwitch, sSwitchTypeAC, sd[0].c_str(), pTypeLighting2, sTypeAC);
				}
			}
		}
		if (dbversion < 142)
		{
			//(MySensors)MQTT, prevent loop by default
			safe_query("UPDATE Hardware SET Mode3=1 WHERE ([Type]==%d OR [Type]==%d)", HTYPE_MQTT, HTYPE_MySensorsMQTT);
		}
		if (dbversion < 143)
		{
			//Rename Google Cloud Messaging setting to Firebase Cloud Messaging
			int iEnabled = 0;
			if (!GetPreferencesVar("GCMEnabled", iEnabled))
				UpdatePreferencesVar("FCMEnabled", iEnabled);
		}
		if (dbversion < 144)
		{
			//Make key in preferences primary key
			//legacy_alter_table: shareddevicesupdate trigger references a column added in step 147
			std::string sError;
			auto exec144 = [this, &sError](const char *sql) {
				char *errorMessage = nullptr;
				if (sqlite3_exec(m_dbase, sql, nullptr, nullptr, &errorMessage) == SQLITE_OK)
					return true;
				sError = std::string("'") + sql + "' failed: " + (errorMessage ? errorMessage : "unknown error");
				sqlite3_free(errorMessage);
				return false;
			};
			//Hold the SQL lock so other threads cannot write into this transaction
			std::unique_lock<std::timed_mutex> l(m_sqlQueryMutex);
			sqlite3_exec(m_dbase, "PRAGMA legacy_alter_table=ON", nullptr, nullptr, nullptr);
			bool bOK = exec144("BEGIN TRANSACTION");
			if (bOK)
			{
				bOK = exec144("ALTER TABLE Preferences RENAME to Preferences_without_primary_key")
					&& exec144("DELETE from Preferences_without_primary_key WHERE Rowid NOT IN (SELECT MIN(rowid) FROM Preferences_without_primary_key GROUP BY Key)")
					&& exec144("CREATE TABLE [Preferences] ([Key] VARCHAR(50) PRIMARY KEY, [nValue] INTEGER DEFAULT 0, [sValue] VARCHAR(200))")
					&& exec144("INSERT INTO Preferences SELECT * from Preferences_without_primary_key")
					&& exec144("DROP TABLE Preferences_without_primary_key")
					&& exec144("COMMIT TRANSACTION");
				if (!bOK)
					sqlite3_exec(m_dbase, "ROLLBACK TRANSACTION", nullptr, nullptr, nullptr);
			}
			sqlite3_exec(m_dbase, "PRAGMA legacy_alter_table=OFF", nullptr, nullptr, nullptr);
			l.unlock();
			if (!bOK)
				_log.Log(LOG_ERROR, "DB upgrade (144): %s, Preferences kept without primary key", sError.c_str());
		}
		if (dbversion < 145)
		{
			// Patch for OpenWebNetTCP: update deviceID for Area devices
			std::stringstream szQuery;
			std::vector<std::vector<std::string> > result, result2;
			szQuery << "SELECT ID FROM Hardware WHERE ([Type]==" << HTYPE_OpenWebNetTCP << ")";
			result = query(szQuery.str());
			if (!result.empty())
			{
				for (const auto &sd : result)
				{
					szQuery.clear();
					szQuery.str("");
					szQuery << "SELECT ID, DeviceID FROM DeviceStatus WHERE (HardwareID=" << sd[0] << ")";
					result2 = query(szQuery.str());

					if (!result2.empty())
					{
						for (const auto &sd : result2)
						{
							uint32_t NodeID = 0UL;
							std::stringstream s_strid;
							s_strid << std::hex << sd[1];
							s_strid >> NodeID;
							int who = (NodeID >> 16) & 0xffff;
							int where = NodeID & 0xffff;
							if (((who == 1) || (who == 2)) && (where < 1000))	// light or automation
							{
								if ((where > 0) && (where < 10))			// < 10 mean area device
									NodeID += 0x4000; // Area devices flag!
								else if ((where > 99) && (where < 1000))	// need 4 chars
									NodeID += 0x2000; // 4 chars devices flag!
								if (NodeID & 0xF000)
								{
									char ndeviceid[10];
									sprintf(ndeviceid, "%08X", NodeID);

									_log.Log(LOG_STATUS, "COpenWebNetTCP: ID:%s, DeviceID change from %s to %s!", sd[0].c_str(), sd[1].c_str(), ndeviceid);
									szQuery.clear();
									szQuery.str("");
									szQuery << "UPDATE DeviceStatus SET DeviceID='" << ndeviceid << "' WHERE (ID=" << sd[0] << ")";
									query(szQuery.str());
								}
							}
						}
					}
				}
			}
		}
		if (dbversion < 146)
		{
			// Set Max. Power Usage to 6000
			int nValue = 4000;
			if (GetPreferencesVar("MaxElectricPower", nValue))
			{
				if (nValue == 4000)
					UpdatePreferencesVar("MaxElectricPower", 6000);
			}
		}
		if (dbversion < 147)
		{
			if (!DoesColumnExistsInTable("Order", "SharedDevices"))
			{
				query("ALTER TABLE SharedDevices ADD COLUMN [Order] INTEGER BIGINT(10) default 0");
			}

			//Pushlink is not zero based anymore
			safe_exec_no_return("UPDATE PushLink SET DelimitedValue=1 WHERE (DelimitedValue == 0)");
		}
		if (dbversion < 148)
		{
			if (!DoesColumnExistsInTable("LogLevel", "Hardware"))
			{
				query("ALTER TABLE Hardware ADD COLUMN [LogLevel] INTEGER DEFAULT 7"); // LOG_NORM + LOG_STATUS + LOG_ERROR
			}
		}
		if (dbversion < 149)
		{
			// Patch for MQTT: adding default in/ouput topics
			std::stringstream szQuery;
			std::vector<std::vector<std::string>> result;
			szQuery << "SELECT ID, Extra FROM Hardware WHERE ([Type]==" << HTYPE_MQTT << ")";
			result = query(szQuery.str());
			if (!result.empty())
			{
				for (const auto &sd : result)
				{
					std::string ID = sd.at(0);
					std::string Options = sd.at(1);

					std::vector<std::string> strarray;
					StringSplit(Options, ";", strarray);

					if (strarray.size()==4)
						continue;

					if (strarray.empty())
					{
						strarray.push_back("");
						strarray.push_back("domoticz/in");
						strarray.push_back("domoticz/out");
					}
					else if (strarray.size() == 1)
					{
						strarray.push_back("domoticz/in");
						strarray.push_back("domoticz/out");
						strarray.push_back("");
					}
					else if (strarray.size() == 2)
					{
						if (strarray[1].empty())
							strarray[1] = "domoticz/in";
						strarray.push_back("domoticz/out;");
					}
					else if (strarray.size() == 2)
					{
						if (strarray[1].empty())
							strarray[1] = "domoticz/in";
						if (strarray[2].empty())
							strarray[2] = "domoticz/out";
					}
					strarray.push_back("");
					Options.clear();
					int iIndex = 0;
					for (const auto ittOptions : strarray)
					{
						if (iIndex > 0)
							Options += ";";
						Options += ittOptions;
						iIndex++;
					}
					safe_query("UPDATE Hardware SET Extra='%q' WHERE (ID=%s)", Options.c_str(), ID.c_str());
				}
			}
		}
		if (dbversion < 150)
		{ // Populate EnOceanNodes table from EnoceanSensors table
			std::vector<std::vector<std::string>> result;

			result = safe_query("SELECT ID, HardwareID, DeviceID, Manufacturer, Profile, Type FROM EnoceanSensors");
			if (!result.empty())
			{
				for (const auto &sdn : result)
				{
					safe_query("INSERT INTO EnOceanNodes (ID, HardwareID, NodeID, ManufacturerID, Func, Type) VALUES ('%q','%q',%u,'%q','%q','%q')",
						sdn[0].c_str(), sdn[1].c_str(), static_cast<uint32_t>(std::stoul(sdn[2], 0, 16)), sdn[3].c_str(), sdn[4].c_str(), sdn[5].c_str());
				}
			}
			query("DROP TABLE EnoceanSensors");
		}
		if (dbversion < 151)
		{
			// convert previously MQTT auto discovery hardware to new type
			std::vector<std::vector<std::string>> result;
			result = safe_query("SELECT ID, Extra FROM Hardware WHERE Type=%d", HTYPE_MQTT);
			if (!result.empty())
			{
				for (const auto& sd : result)
				{
					std::string ID = sd[0];
					std::string Extra = sd[1];

					std::vector<std::string> strarray;
					StringSplit(Extra, ";", strarray);
					if (strarray.size() > 3)
					{
						safe_query("UPDATE Hardware SET Type=%d WHERE (ID=%q)", HTYPE_MQTTAutoDiscovery, ID.c_str());
					}
				}
			}
		}
		if (dbversion < 152)
		{
			query("ALTER TABLE Notifications ADD COLUMN [CustomAction] VARCHAR(200) DEFAULT ''");
		}
		if (dbversion < 153)
		{
			UpdatePreferencesVar("Unique_ID", GenerateUUID());
		}
		if (dbversion < 154)
		{
			query("ALTER TABLE Cameras ADD COLUMN [AspectRatio] INTEGER DEFAULT 0");
		}
		if (dbversion < 155)
		{
			//Merge remote proxy IP's into local networks

			std::string WebLocalNetworks, RemoteProxyIPs;
			GetPreferencesVar("WebLocalNetworks", WebLocalNetworks);
			GetPreferencesVar("WebRemoteProxyIPs", RemoteProxyIPs);

			std::vector<std::string> strarray;
			StringSplit(RemoteProxyIPs, ";", strarray);
			for (const auto& str : strarray)
			{
				if (WebLocalNetworks.find(str) == std::string::npos)
				{
					if (!WebLocalNetworks.empty())
						WebLocalNetworks += ";";
					WebLocalNetworks += str;
				}
			}
			UpdatePreferencesVar("WebLocalNetworks", WebLocalNetworks);
			DeletePreferencesVar("WebRemoteProxyIPs");
		}
		if (dbversion < 156)
		{
			//Convert inverted blinds to normal blinds
			safe_query("UPDATE DeviceStatus SET SwitchType=%d WHERE (SwitchType=%d)", STYPE_Blinds, 6); //STYPE_BlindsInverted
			safe_query("UPDATE DeviceStatus SET SwitchType=%d WHERE (SwitchType=%d)", STYPE_BlindsPercentage, 16); //STYPE_BlindsPercentageInverted
			safe_query("UPDATE DeviceStatus SET SwitchType=%d WHERE (SwitchType=%d)", STYPE_BlindsPercentageWithStop, 22); //STYPE_BlindsPercentageInvertedWithStop
		}
		if (dbversion < 157)
		{
			// Step 1: Migrate this 'Admin User' from Preferences to a real User with Admin rights
			// Either insert a new User or Update an existing User with the same name to Admin or skip
			// And remove the old Preference variables
			std::string WebUserName, WebPassword;
			int nValue;
			if (GetPreferencesVar("WebUserName", nValue, WebUserName))
			{
				if (GetPreferencesVar("WebPassword", nValue, WebPassword))
				{
					if (!WebUserName.empty() && !WebPassword.empty())
					{
						result = safe_query("SELECT ROWID, Active, Rights, TabsEnabled FROM Users WHERE Username='%s'", WebUserName.c_str());
						if (result.empty())
						{
							// Add this User to the Users table as no User with this name exists
							safe_query("INSERT INTO Users (Active, Username, Password, Rights, TabsEnabled) VALUES (1, '%s', '%s', %d, 0x1F)", WebUserName.c_str(), WebPassword.c_str(), http::server::URIGHTS_ADMIN);
						}
						else
						{
							nValue = atoi(result[0][0].c_str());	// RowID
							int iActive = atoi(result[0][1].c_str());
							int iRights = atoi(result[0][2].c_str());
							int iTabsEnabled = atoi(result[0][3].c_str());
							if (iActive != 1 || iTabsEnabled == 0 || iRights != http::server::URIGHTS_ADMIN)
							{
								// Although there already is a User with the same Username as the WebUserName
								// this User is not an Admin and/or is not Active so cannot be used if we don't update it
								safe_query("UPDATE Users SET Password='%s', Active=1, Rights=%d, TabsEnabled=31 WHERE ROWID=%d", WebPassword.c_str(), http::server::URIGHTS_ADMIN, nValue);
								//to be sure, delete it's shared devices
								safe_query("DELETE FROM SharedDevices WHERE SharedUserID=%d", nValue);
							}
						}
					}
				}
				// Remove these Pref vars as we do not use them anymore
				DeletePreferencesVar("WebPassword");
				DeletePreferencesVar("WebUserName");
			}
			// Step 2: Make sure that there is at least 1 active Admin user otherwise no-one can maintain the User administration
			// If no User exists with Admin right, a default 'admin' is inserted
			// and any already existing user called 'admin' is renamed to 'admin_old'
			result = safe_query("SELECT COUNT(*) FROM Users WHERE Active=1 AND Rights=%d", http::server::URIGHTS_ADMIN);
			if(!result.empty())
			{
				nValue = atoi(result[0][0].c_str());
				if (nValue == 0)
				{
					result = safe_query("SELECT ROWID FROM Users WHERE Username='%s'", base64_encode(DEFAULT_ADMINUSER).c_str());
					if (!result.empty())
					{
						// There is already a User called Admin but apparently either not Active and/or with Admin privileges
						nValue = atoi(result[0][0].c_str());
						std::string oldUserName = DEFAULT_ADMINUSER;
						oldUserName.append("_old");
						safe_query("UPDATE Users SET Username='%s' WHERE ROWID='%d'", base64_encode(oldUserName).c_str(), nValue);
					}
					// Add a default Admin User as no active users with Admin priviliges exist
					safe_query("INSERT INTO Users (Active, Username, Password, Rights, TabsEnabled) VALUES (1, '%s', '%s', %d, 0x1F)", base64_encode(DEFAULT_ADMINUSER).c_str(), GenerateMD5Hash(DEFAULT_ADMINPWD).c_str(), http::server::URIGHTS_ADMIN);
					_log.Log(LOG_STATUS, "A default admin User called 'admin' has been added with a default password!");
				}
			}
		}
		if (dbversion < 158)
		{
			// Remove these Pref vars as we do not use them anymore
			DeletePreferencesVar("EnableTabLights");
			DeletePreferencesVar("EnableTabTemp");
			DeletePreferencesVar("EnableTabWeather");
			DeletePreferencesVar("EnableTabUtility");
			DeletePreferencesVar("EnableTabCustom");
			DeletePreferencesVar("EnableTabScenes");
			DeletePreferencesVar("EnableTabFloorplans");
		}
		if (dbversion < 159)
		{
			DeletePreferencesVar("AuthenticationMethod");
		}
		if (dbversion < 160)
		{
			//Change UserVariables Value type to TEXT
			query("ALTER TABLE UserVariables RENAME TO tmp_UserVariables");
			query(sqlCreateUserVariables);
			query(
				"INSERT INTO UserVariables ([ID],[Name],[ValueType],[Value],[LastUpdate]) "
				"SELECT [ID],[Name],[ValueType],[Value],[LastUpdate] "
				"FROM tmp_UserVariables");
			query("DROP TABLE tmp_UserVariables;");
		}
		if (dbversion < 161)
		{
			//delete Goodwe inverter hardware as it's not working for quite some time
			//and there is a python plugin for it
			auto result = safe_query("SELECT ID FROM Hardware WHERE ([Type]==84)");
			if (!result.empty())
			{
				for (const auto& sd : result)
				{
					DeleteHardware(sd[0]);
				}
			}
		}
		if (dbversion < 162)
		{
			//add Order column to SharedDevices
			if (!DoesColumnExistsInTable("Order", "SharedDevices"))
				query("ALTER TABLE SharedDevices ADD COLUMN [Order] INTEGER BIGINT(10) default 0");
			query(sqlCreateSharedDevicesTrigger);
			std::vector<std::vector<std::string> > result;
			result = safe_query("SELECT A.[Order], B.ID FROM DeviceStatus as A, SharedDevices as B WHERE (B.[Order] == 0) AND (A.ID == B.DeviceRowID)");
			if (!result.empty())
			{
				for (const auto& sd : result)
				{
					safe_query("UPDATE SharedDevices SET [Order] = %s WHERE (ROWID == '%q')", sd[0].c_str(), sd[1].c_str());
				}
			}
		}
		if (dbversion < 163)
		{
			// Add MFA secret column to Users table
			query("ALTER TABLE Users ADD COLUMN [MFAsecret] VARCHAR(200) NULL");

			// Make sure the default Applications are there (domoticzUI (enabled) and domoticzMobileApp (disabled))
			result = safe_query("SELECT ID, Active, Applicationname FROM Applications WHERE Applicationname IN ('domoticzUI', 'domoticzMobileApp') order by Applicationname desc");
			if (result.empty())
			{
				// None of the default Applications exist, so add them
				safe_query("INSERT INTO Applications (Active, Public, Applicationname) VALUES (1, 1, 'domoticzUI')");
				safe_query("INSERT INTO Applications (Active, Public, Applicationname) VALUES (0, 0, 'domoticzMobileApp')");
			}
		}
		if (dbversion < 164)
		{
			result = safe_query("SELECT ID FROM DeviceStatus WHERE (Type=%d) AND (SubType=%d)", pTypeSetpoint, sTypeSetpoint);
			if (!result.empty())
			{
				for (const auto& sd : result)
				{
					std::string idx = sd[0];

					auto result2 = safe_query("SELECT ID, Params FROM Notifications WHERE (DeviceRowID=%q)", idx.c_str());
					for (const auto& sd2 : result2)
					{
						std::string idx2 = sd2[0];
						std::string szParams = sd2[1];
						if (szParams[0] == Notification_Type_Desc(NTYPE_TEMPERATURE, 1)[0])
						{
							szParams[0] = Notification_Type_Desc(NTYPE_SETPOINT, 1)[0];
							safe_query("UPDATE Notifications SET Params='%q' WHERE (ID=%q)", szParams.c_str(), idx2.c_str());
						}
					}
				}
			}
		}
		if (dbversion < 165)
		{
			//Make Enphase counter offset related to hardware ID
			result = m_sql.safe_query("SELECT ID FROM HARDWARE WHERE ([Type]==%d)", HTYPE_EnphaseAPI);
			if (!result.empty())
			{
				int hwID = atoi(result[0][0].c_str());
				std::string szOldName = "EnphaseOffset_Production";
				result = m_sql.safe_query("SELECT ID, Value FROM UserVariables WHERE (Name=='%q')", szOldName.c_str());
				if (!result.empty())
				{
					int vID = atoi(result[0][0].c_str());
					std::string szValue = result[0][1];
					std::string szNewName = szOldName + "_" + std::to_string(hwID);
					m_sql.safe_query("INSERT INTO UserVariables (Name, ValueType, Value) VALUES ('%q',%d,'%q')", szNewName.c_str(), USERVARTYPE_STRING, szValue.c_str());
					m_sql.safe_query("DELETE FROM UserVariables WHERE (ID=%d)", vID);
				}
			}
		}
		if (dbversion < 166)
		{
			query("ALTER TABLE DeviceStatus ADD COLUMN [OrgHardwareID] INTEGER default 0");
		}
		if (dbversion < 167)
		{
			query("ALTER TABLE Notifications ADD COLUMN [Active] BOOLEAN DEFAULT true");
		}
		if (dbversion < 168)
		{
			query("ALTER TABLE Meter ADD COLUMN [Price] FLOAT DEFAULT 0");
			query("ALTER TABLE Meter_Calendar ADD COLUMN [Price] FLOAT DEFAULT 0");
			query("ALTER TABLE MultiMeter ADD COLUMN [Price] FLOAT DEFAULT 0");
			query("ALTER TABLE MultiMeter_Calendar ADD COLUMN [Price] FLOAT DEFAULT 0");
		}
		if (dbversion < 169)
		{ // new version of BleBox module
			result = m_sql.safe_query("SELECT ID FROM HARDWARE WHERE ([Type]==%d)", HTYPE_BleBox);
			if (!result.empty())
			{
				int hwID = atoi(result[0][0].c_str());
				result = safe_query("SELECT ID, DeviceID, SwitchType FROM DeviceStatus WHERE (HardwareID=%d)", hwID);
				if (!result.empty())
				{
					for (const auto& sd : result)
					{
						std::string idx = sd[0];
						std::string deviceId = sd[1];

						if (deviceId.size() == 8)
						{
							std::stringstream ss;
							for (int i = 0; i < 4; ++i) {
								std::string part = deviceId.substr(i * 2, 2);
								int value;
								std::stringstream(part) >> std::hex >> value;
								ss << (i == 0 ? "" : ".") << value;
							}
							auto ip = ss.str();

							safe_query("UPDATE DeviceStatus SET StrParam1='4', StrParam2='%q' WHERE (ID=='%q')", ip.c_str(), idx.c_str());
						}
						else if (deviceId.size() == 7)
						{
							std::string part = deviceId.substr(1, 2);
							int value1;
							std::stringstream(part) >> std::hex >> value1;
							if (value1 == 168)
							{
								std::stringstream ss;
								ss << "192.168.";
								for (int i = 0; i < 2; ++i) {
									std::string part = deviceId.substr(i * 2 + 3, 2);
									int value;
									std::stringstream(part) >> std::hex >> value;
									ss << (i == 0 ? "" : ".") << value;
								}
								const auto ip = ss.str();

								int type = 0;
								if (sd[2] == std::to_string(STYPE_BlindsPercentage)) type = 1;
								if (sd[2] == std::to_string(STYPE_Dimmer)) type = 2;

								safe_query("UPDATE DeviceStatus SET StrParam1='%d', StrParam2='%q' WHERE (ID=='%q')", type, ip.c_str(), idx.c_str());
							}
							else
							{ // remove duplicated node
								DeleteDevices(idx);
							}
						}
						else
						{ // remove duplicated node
							DeleteDevices(idx);
						}
					}
				}
			}
		}
		if (dbversion < 170)
		{
			// Update Philips Hue to use HTTPS
			m_sql.safe_query("UPDATE HARDWARE SET Port=443, SerialPort=433 WHERE ([Type]==%d) AND Port=80", HTYPE_Philips_Hue);
		}
		if (dbversion < 171)
		{
			// Add columns for per-application refresh token lifetime and JWT signing
			query("ALTER TABLE Applications ADD COLUMN [RefreshExpire] INTEGER DEFAULT 0");
			query("ALTER TABLE Applications ADD COLUMN [SigningSecret] VARCHAR(100) DEFAULT ''");
			query("ALTER TABLE Applications ADD COLUMN [AcceptLegacyTokensUntil] INTEGER DEFAULT 0");

			// Accept any existing auth tokens for the hour it takes them to expire,
			// after which they'll need to have been refreshed anyway.
			time_t legacy_until = mytime(nullptr) + OAUTH2_AUTHTOKEN_EXPIRETIME;

			result = safe_query("SELECT ID FROM Applications");
			for (const auto& sd : result)
			{
				std::string id = sd[0];
				std::string signingsecret = GenerateUUID();

				safe_query("UPDATE Applications SET SigningSecret='%q', AcceptLegacyTokensUntil=%ld WHERE ID=%q",
					signingsecret.c_str(), (long)legacy_until, id.c_str());
			}
		}
		if (dbversion < 172)
		{
			//Upgrade CounterHelper

			//Enphase
			result = safe_query("SELECT ID, Name, Value FROM UserVariables WHERE Name LIKE \"EnphaseOffset_Production_%%\"");
			if (!result.empty())
			{
				for (const auto& sd : result)
				{
					std::string uID = sd[0];
					std::string szName = sd[1];
					std::string szValue = sd[2];
					std::vector<std::string> fields;
					StringSplit(szName, "_", fields);
					if (fields.size() >= 2)
					{
						const int hwID = std::stoi(fields.at(fields.size() - 1));
						const int NodeID = hwID;
						const int ChildID = 1;
						std::string szID = std_format("%08X", static_cast<unsigned int>((NodeID << 8) | ChildID));

						safe_query("UPDATE DeviceStatus SET LastLevel='%lld' WHERE (HardwareID=%d) AND (DeviceID = '%q') AND (Type=%d) AND (SubType=%d)",
							static_cast<long long int>(std::stod(szValue) * 1000.0),
							hwID, szID.c_str(), pTypeGeneral, sTypeKwh);
						safe_query("DELETE FROM UserVariables WHERE (ID=%q)", uID.c_str());
					}
				}
			}
			//Mitshubishi
			result = safe_query("SELECT ID, Name, Value FROM UserVariables WHERE Name LIKE \"MitsubishiWF_kWh_%%\"");
			if (!result.empty())
			{
				for (const auto& sd : result)
				{
					std::string uID = sd[0];
					std::string szName = sd[1];
					std::string szValue = sd[2];
					std::vector<std::string> fields;
					StringSplit(szName, "_", fields);
					if (fields.size() >= 2)
					{
						const int hwID = std::stoi(fields.at(fields.size() - 1));
						const int NodeID = 1;
						const int ChildID = 1;
						std::string szID = std_format("%08X", static_cast<unsigned int>((NodeID << 8) | ChildID));

						safe_query("UPDATE DeviceStatus SET LastLevel='%lld' WHERE (HardwareID=%d) AND (DeviceID = '%q') AND (Type=%d) AND (SubType=%d)",
							static_cast<long long int>(std::stod(szValue) * 1000.0),
							hwID, szID.c_str(), pTypeGeneral, sTypeKwh);
						safe_query("DELETE FROM UserVariables WHERE (ID=%q)", uID.c_str());
					}
				}
			}
		}
		if (dbversion < 173)
		{
			// Add Passkeys column to Users table for WebAuthn/passkey support
			query("ALTER TABLE Users ADD COLUMN [Passkeys] TEXT DEFAULT NULL");

			// Add forecast field to existing Thermostat 6 devices with barometer
			// Since this is a new field being added in this version, all existing devices
			// are guaranteed not to have it yet, so we can simply append it

			result = safe_query("SELECT ID, sValue FROM DeviceStatus WHERE (Type=%d) AND (SubType IN (%d, %d))",
				pTypeThermostat6, sTypeThermostat6TempBaro, sTypeThermostat6TempHumBaro);

			if (!result.empty())
			{
				for (const auto& sd : result)
				{
					std::string deviceID = sd[0];
					std::string sValue = sd[1];

					// Append forecast field with default value 0
					std::string newSValue = sValue + ";0";
					safe_query("UPDATE DeviceStatus SET sValue='%q' WHERE (ID=%q)", newSValue.c_str(), deviceID.c_str());
				}
			}
		}
		if (dbversion < 174)
		{
			if (!DoesColumnExistsInTable("FolderID", "EventMaster"))
			{
				query("ALTER TABLE EventMaster ADD COLUMN [FolderID] INTEGER DEFAULT 0");
			}
		}
		if (dbversion < 175)
		{
			// Fix for fresh installs that were missing the Passkeys column (GitHub #6601)
			if (!DoesColumnExistsInTable("Passkeys", "Users"))
			{
				query("ALTER TABLE Users ADD COLUMN [Passkeys] TEXT DEFAULT NULL");
			}
		}
		if (dbversion < 177)
		{
			if (!DoesColumnExistsInTable("Settings", "Hardware"))
			{
				query("ALTER TABLE Hardware ADD COLUMN [Settings] TEXT DEFAULT ''");
			}
		}
		if (dbversion < 178)
		{
			// Recalculate historic P1 day prices in MultiMeter_Calendar (GitHub #6915).
			// Returned energy used to be priced at the usage tariff (T1/T2) instead of the
			// configured return tariffs (R1/R2). Only applies when prices come from the internal
			// meter tariffs; with a dynamic price device the stored prices are correct.
			// Each day counter accrues only while its own tariff channel is active, so the
			// corrected price follows directly from the calendar row itself.
			int iHP_E_Idx = 0;
			GetPreferencesVar("HourIdxElectricityDevice", iHP_E_Idx);
			if (iHP_E_Idx == 0x98765)
			{
				int nValue = 0;
				GetPreferencesVar("CostEnergy", nValue);
				float priceT1 = static_cast<float>(nValue) / 10000.0F;
				nValue = 0;
				GetPreferencesVar("CostEnergyT2", nValue);
				float priceT2 = static_cast<float>(nValue) / 10000.0F;
				//The 800 (=0.08) fallback matches the default seeding that normally runs at
				//every startup (which also resets a stored 0 back to 800)
				nValue = 0;
				if ((!GetPreferencesVar("CostEnergyR1", nValue)) || (nValue == 0))
					nValue = 800;
				float priceR1 = static_cast<float>(nValue) / 10000.0F;
				nValue = 0;
				if ((!GetPreferencesVar("CostEnergyR2", nValue)) || (nValue == 0))
					nValue = 800;
				float priceR2 = static_cast<float>(nValue) / 10000.0F;

				float EnergyDivider = 1000.0F;
				if (GetPreferencesVar("MeterDividerEnergy", nValue) && (nValue != 0))
					EnergyDivider = static_cast<float>(nValue);

				// Value1 = T1 usage, Value2 = R1 return, Value5 = T2 usage, Value6 = R2 return (all in Wh).
				// Same spike protection as the day rollover: skip rows where the implied
				// tariff would exceed a plausible rate (e.g. counter glitches); the energy
				// divider cancels on both sides of that comparison
				safe_query(
					"UPDATE MultiMeter_Calendar SET Price = ((Value1*%f + Value5*%f) - (Value2*%f + Value6*%f)) / %f "
					"WHERE (DeviceRowID IN (SELECT ID FROM DeviceStatus WHERE (Type=%d))) "
					"AND (ABS((Value1*%f + Value5*%f) - (Value2*%f + Value6*%f)) <= ((Value1 + Value2 + Value5 + Value6) * 3.0))",
					priceT1, priceT2, priceR1, priceR2, EnergyDivider, pTypeP1Power,
					priceT1, priceT2, priceR1, priceR2);
			}
		}
		if (dbversion < 179)
		{
			// Seed the proxy-forwarding header family with the value that was hardcoded
			// before it became configurable, so upgrading changes nothing for existing
			// reverse-proxy setups.
			UpdatePreferencesVar("WebProxyHeaderFamily", static_cast<int>(http::server::ProxyHeaderFamily::XForwardedFor));
		}
		if (dbversion < 180)
		{
			// Deleting a user used to leave its DashboardLayouts rows behind. Since Users.ID
			// is an INTEGER PRIMARY KEY (a rowid alias), SQLite can reuse that id for a new
			// user, who would then silently inherit the old user's dashboard layouts. Purge
			// any layouts whose userid no longer matches an existing user.
			query("DELETE FROM DashboardLayouts WHERE userid NOT IN (SELECT ID FROM Users)");
		}
		if (dbversion < 181)
		{
			// Applications can now pin the OAuth2 redirect URIs they accept. Existing
			// applications start with none registered, which keeps the previous
			// behaviour of accepting any shape-valid URI until an administrator fills
			// the list in, so upgrading breaks no existing account linking.
			query("ALTER TABLE Applications ADD COLUMN [RedirectUris] TEXT DEFAULT ''");
		}
		if (dbversion < 182)
		{
			CThemeSettings::MigrateFromPreferences();
		}
		if (dbversion < 183)
		{
			query("ALTER TABLE DeviceStatus ADD COLUMN [Icon] TEXT DEFAULT ''");
			query(sqlCreateWebAssets);
		}
		if (dbversion < 184)
		{
			// Undo the former upgrade step 176, which multiplied every Temperature_Calendar
			// barometer below 8500 by 10. The storage never changed: Temp+Hum+Baro sensors
			// other than THBFloat store plain hPa, every other barometer type hPa * 10.
			// A plain hPa value never exceeds 2000 and a *10 value never exceeds 20000,
			// so anything above that was multiplied and is divided again.
			safe_query("UPDATE Temperature_Calendar SET Barometer = Barometer / 10 WHERE Barometer > 2000 AND DeviceRowID IN "
				"(SELECT ID FROM DeviceStatus WHERE Type = %d AND SubType != %d)", pTypeTEMP_HUM_BARO, sTypeTHBFloat);
			safe_query("UPDATE Temperature_Calendar SET Barometer = Barometer / 10 WHERE Barometer > 20000 AND DeviceRowID NOT IN "
				"(SELECT ID FROM DeviceStatus WHERE Type = %d AND SubType != %d)", pTypeTEMP_HUM_BARO, sTypeTHBFloat);
		}
	}
	else if (bNewInstall)
	{
		//place here actions that needs to be performed on new databases
		query("INSERT INTO Plans (Name) VALUES ('$Hidden Devices')");
		// Add hardware for internal use
		safe_query("INSERT INTO Hardware (Name, Enabled, Type, Address, Port, Username, Password, Mode1, Mode2, Mode3, Mode4, Mode5, Mode6) VALUES ('Domoticz Internal',1, %d,'',1,'','',0,0,0,0,0,0)", HTYPE_DomoticzInternal);
		// Admin user is no longer created here - created via setup wizard or Docker env vars
		safe_query("INSERT INTO Applications (Active, Public, Applicationname) VALUES (1, 1, 'domoticzUI')");
		safe_query("INSERT INTO Applications (Active, Public, Applicationname) VALUES (0, 0, 'domoticzMobileApp')");
		// Same default as the upgrade path (DB_VERSION 179), so the Settings page
		// shows the family that is actually in use rather than an empty selection.
		UpdatePreferencesVar("WebProxyHeaderFamily", static_cast<int>(http::server::ProxyHeaderFamily::XForwardedFor));
	}
	UpdatePreferencesVar("DB_Version", DB_VERSION);

	// Check for Docker environment variable provisioning
	// Only applies when no admin user exists (fresh install or admin was deleted)
	{
		auto adminResult = safe_query("SELECT ID FROM Users WHERE Rights=%d", http::server::URIGHTS_ADMIN);
		if (adminResult.empty())
		{
			const char *envPassword = std::getenv("DOMOTICZ_ADMIN_PASSWORD");
			if (envPassword != nullptr && strlen(envPassword) > 0)
			{
				const char *envUsername = std::getenv("DOMOTICZ_ADMIN_USERNAME");
				std::string username = (envUsername != nullptr && strlen(envUsername) > 0) ? envUsername : DEFAULT_ADMINUSER;
				std::string password = envPassword;
				// "at:<id>" is the session name of access tokens, a user must not look like one
				if (username.compare(0, 3, "at:") == 0)
				{
					_log.Log(LOG_ERROR, "DOMOTICZ_ADMIN_USERNAME cannot start with \"at:\", using \"%s\" instead", DEFAULT_ADMINUSER);
					username = DEFAULT_ADMINUSER;
				}

				safe_query("INSERT INTO Users (Active, Username, Password, Rights, TabsEnabled) VALUES (1, '%q', '%q', %d, 0x1F)",
					base64_encode(username).c_str(), GenerateMD5Hash(password).c_str(), http::server::URIGHTS_ADMIN);

				_log.Log(LOG_STATUS, "Admin user '%s' created from environment variables", username.c_str());
			}
		}
		else
		{
			// Admin already exists - ignore env vars if set
			const char *envPassword = std::getenv("DOMOTICZ_ADMIN_PASSWORD");
			if (envPassword != nullptr && strlen(envPassword) > 0)
			{
				_log.Log(LOG_STATUS, "Admin account already exists, ignoring DOMOTICZ_ADMIN_PASSWORD environment variable");
			}
		}
	}

	//Check preferences table for extreme sized sValues
	result = safe_query("SELECT Key FROM Preferences WHERE LENGTH(sValue) > 2500");
	if (!result.empty())
	{
		for (const auto &sd : result)
		{
			_log.Log(LOG_ERROR, "Preferences: sValue of Key %s has an extreme size. Please report on the forum", sd[0].c_str() );
		}
		_log.Log(LOG_STATUS, "Empty extreme sized sValue(s) in Preferences table to prevent future issues" );
		safe_query("UPDATE Preferences SET sValue ='' WHERE LENGTH(sValue) > 2500");
	}

	// Check if the default admin User password has been changed
	result = safe_query("SELECT Password FROM Users WHERE Username='%s'", base64_encode(DEFAULT_ADMINUSER).c_str());
	if (!result.empty())
	{
		if (result[0][0] == GenerateMD5Hash(DEFAULT_ADMINPWD))
		{
			_log.Log(LOG_ERROR, "Default admin password has NOT been changed! Change it asap!");
		}
	}

	//Make sure we have some default preferences
	int nValue = 10;
	std::string sValue;
	if (!GetPreferencesVar("Title", sValue))
	{
		UpdatePreferencesVar("Title", "Domoticz");
	}
	if (!GetPreferencesVar("Unique_ID", sValue))
	{
		sValue = GenerateUUID();
		UpdatePreferencesVar("Unique_ID", sValue);
	}
	m_UniqueID = sValue;
	if ((!GetPreferencesVar("LightHistoryDays", nValue)) || (nValue == 0))
	{
		UpdatePreferencesVar("LightHistoryDays", 30);
	}
	if ((!GetPreferencesVar("MeterDividerEnergy", nValue)) || (nValue == 0))
	{
		UpdatePreferencesVar("MeterDividerEnergy", 1000);
	}
	else if (nValue == 0)
	{
		//Sanity check!
		UpdatePreferencesVar("MeterDividerEnergy", 1000);
	}
	if ((!GetPreferencesVar("MeterDividerGas", nValue)) || (nValue == 0))
	{
		UpdatePreferencesVar("MeterDividerGas", 100);
	}
	else if (nValue == 0)
	{
		//Sanity check!
		UpdatePreferencesVar("MeterDividerGas", 100);
	}
	if ((!GetPreferencesVar("MeterDividerWater", nValue)) || (nValue == 0))
	{
		UpdatePreferencesVar("MeterDividerWater", 100);
	}
	else if (nValue == 0)
	{
		//Sanity check!
		UpdatePreferencesVar("MeterDividerWater", 100);
	}
	if ((!GetPreferencesVar("RandomTimerFrame", nValue)) || (nValue == 0))
	{
		UpdatePreferencesVar("RandomTimerFrame", 15);
	}
	if ((!GetPreferencesVar("ElectricVoltage", nValue)) || (nValue == 0))
	{
		UpdatePreferencesVar("ElectricVoltage", 230);
	}
	if (!GetPreferencesVar("CM113DisplayType", nValue))
	{
		UpdatePreferencesVar("CM113DisplayType", 0);
	}
	if ((!GetPreferencesVar("5MinuteHistoryDays", nValue)) || (nValue == 0))
	{
		UpdatePreferencesVar("5MinuteHistoryDays", 1);
	}
	if ((!GetPreferencesVar("SensorTimeout", nValue)) || (nValue == 0))
	{
		UpdatePreferencesVar("SensorTimeout", 60);
	}
	if (!GetPreferencesVar("SensorTimeoutNotification", nValue))
	{
		UpdatePreferencesVar("SensorTimeoutNotification", 0); //default disabled
	}

	if (!GetPreferencesVar("UseAutoUpdate", nValue))
	{
		UpdatePreferencesVar("UseAutoUpdate", 1);
	}

	if (!GetPreferencesVar("UseAutoBackup", nValue))
	{
		UpdatePreferencesVar("UseAutoBackup", 0);
	}

	if (GetPreferencesVar("Rego6XXType", nValue))
	{
		// The setting is no longer here. It has moved to the hardware table (Mode1)
		// Copy the setting so no data is lost - if the rego is used. (zero is the default
		// so it's no point copying this value...)
		// THIS SETTING CAN BE REMOVED WHEN ALL CAN BE ASSUMED TO HAVE UPDATED (summer 2013?)
		if (nValue > 0)
		{
			std::stringstream szQuery;

			szQuery.clear();
			szQuery.str("");
			szQuery << "SELECT ID,Mode1 FROM Hardware WHERE (Type=" << HTYPE_Rego6XX << ")";
			result = query(szQuery.str());
			if (!result.empty())
			{
				if (atoi(result[0][1].c_str()) != nValue)
				{
					UpdateRFXCOMHardwareDetails(atoi(result[0][0].c_str()), nValue, 0, 0, 0, 0, 0);
				}
			}
			UpdatePreferencesVar("Rego6XXType", 0); // Set to zero to avoid another copy
		}
	}
	//Costs for Energy/Gas and Water (See your provider, try to include tax and other stuff)
	if ((!GetPreferencesVar("CostEnergy", nValue)) || (nValue == 0))
	{
		UpdatePreferencesVar("CostEnergy", 2149);
	}
	if ((!GetPreferencesVar("CostEnergyT2", nValue)) || (nValue == 0))
	{
		GetPreferencesVar("CostEnergy", nValue);
		UpdatePreferencesVar("CostEnergyT2", nValue);
	}
	if ((!GetPreferencesVar("CostEnergyR1", nValue)) || (nValue == 0))
	{
		UpdatePreferencesVar("CostEnergyR1", 800);
	}
	if ((!GetPreferencesVar("CostEnergyR2", nValue)) || (nValue == 0))
	{
		GetPreferencesVar("CostEnergyR1", nValue);
		UpdatePreferencesVar("CostEnergyR2", nValue);
	}

	if ((!GetPreferencesVar("CostGas", nValue)) || (nValue == 0))
	{
		UpdatePreferencesVar("CostGas", 6218);
	}
	if ((!GetPreferencesVar("CostWater", nValue)) || (nValue == 0))
	{
		UpdatePreferencesVar("CostWater", 16473);
	}
	if (!GetPreferencesVar("UseEmailInNotifications", nValue))
	{
		UpdatePreferencesVar("UseEmailInNotifications", 1);
	}
	if (!GetPreferencesVar("SendErrorNotifications", nValue))
	{
		UpdatePreferencesVar("SendErrorNotifications", 0);
	}
	if ((!GetPreferencesVar("EmailPort", nValue)) || (nValue == 0))
	{
		UpdatePreferencesVar("EmailPort", 25);
	}
	if (!GetPreferencesVar("EmailAsAttachment", nValue))
	{
		UpdatePreferencesVar("EmailAsAttachment", 0);
	}
	if (!GetPreferencesVar("DoorbellCommand", nValue))
	{
		UpdatePreferencesVar("DoorbellCommand", 0);
	}
	if (!GetPreferencesVar("NotificationSensorInterval", nValue))
	{
		UpdatePreferencesVar("NotificationSensorInterval", 12 * 60 * 60);
	}
	else
	{
		if (nValue < 60)
			UpdatePreferencesVar("NotificationSensorInterval", 60);
	}
	if (!GetPreferencesVar("NotificationSwitchInterval", nValue))
	{
		UpdatePreferencesVar("NotificationSwitchInterval", 0);
	}
	if (!GetPreferencesVar("RemoteSharedPort", nValue))
	{
		UpdatePreferencesVar("RemoteSharedPort", 6144);
	}
	if ((!GetPreferencesVar("Language", sValue)) || (sValue.empty()))
	{
		UpdatePreferencesVar("Language", "en");
	}
	if (!GetPreferencesVar("DashboardType", nValue))
	{
		UpdatePreferencesVar("DashboardType", 0);
	}
	if (!GetPreferencesVar("MobileType", nValue))
	{
		UpdatePreferencesVar("MobileType", 0);
	}
	if (!GetPreferencesVar("WindUnit", nValue))
	{
		UpdatePreferencesVar("WindUnit", (int)WINDUNIT_MS);
	}
	else
	{
		m_windunit = (_eWindUnit)nValue;
	}
	if (!GetPreferencesVar("TempUnit", nValue))
	{
		UpdatePreferencesVar("TempUnit", (int)TEMPUNIT_C);
	}
	else
	{
		m_tempunit = (_eTempUnit)nValue;

	}
	if (!GetPreferencesVar("WeightUnit", nValue))
	{
		UpdatePreferencesVar("WeightUnit", (int)WEIGHTUNIT_KG);
	}
	else
	{
		m_weightunit = (_eWeightUnit)nValue;

	}
	if (!GetPreferencesVar("SecStatus", nValue))
	{
		UpdatePreferencesVar("SecStatus", 0);
	}
	if (!GetPreferencesVar("SecOnDelay", nValue))
	{
		UpdatePreferencesVar("SecOnDelay", 30);
	}
	if (!GetPreferencesVar("ReleaseChannel", nValue))
	{
		UpdatePreferencesVar("ReleaseChannel", 0);//Stable=0, Beta=1
	}
	if ((!GetPreferencesVar("RaspCamParams", sValue)) || (sValue.empty()))
	{
		UpdatePreferencesVar("RaspCamParams", "-w 800 -h 600 -t 1"); //width/height/time2wait
	}
	if ((!GetPreferencesVar("UVCParams", sValue)) || (sValue.empty()))
	{
		UpdatePreferencesVar("UVCParams", "-S80 -B128 -C128 -G80 -x800 -y600 -q100"); //width/height/time2wait
	}
	if (sValue == "- -S80 -B128 -C128 -G80 -x800 -y600 -q100")
	{
		UpdatePreferencesVar("UVCParams", "-S80 -B128 -C128 -G80 -x800 -y600 -q100"); //fix a bug
	}

	nValue = 1;
	if (!GetPreferencesVar("AcceptNewHardware", nValue))
	{
		UpdatePreferencesVar("AcceptNewHardware", 1);
		nValue = 1;
	}
	m_bAcceptNewHardware = (nValue == 1);

	if (!GetPreferencesVar("BatteryLowNotification", nValue))
	{
		UpdatePreferencesVar("BatteryLowNotification", 0); //default disabled
	}
	nValue = 1;
	if (!GetPreferencesVar("AllowWidgetOrdering", nValue))
	{
		UpdatePreferencesVar("AllowWidgetOrdering", 1); //default enabled
		nValue = 1;
	}
	m_bAllowWidgetOrdering = (nValue == 1);
	nValue = 0;
	if (!GetPreferencesVar("ActiveTimerPlan", nValue))
	{
		UpdatePreferencesVar("ActiveTimerPlan", 0); //default
		nValue = 0;
	}
	m_ActiveTimerPlan = nValue;
	if (!GetPreferencesVar("HideDisabledHardwareSensors", nValue))
	{
		UpdatePreferencesVar("HideDisabledHardwareSensors", 1);
	}
	nValue = 0;
	if (!GetPreferencesVar("EnableEventScriptSystem", nValue))
	{
		UpdatePreferencesVar("EnableEventScriptSystem", 1);
		nValue = 1;
	}
	m_bEnableEventSystem = (nValue == 1);

	nValue = 0;
	if (!GetPreferencesVar("EventSystemLogFullURL", nValue))
	{
		UpdatePreferencesVar("EventSystemLogFullURL", 1);
		nValue = 1;
	}
	m_bEnableEventSystemFullURLLog = (nValue == 1);

	nValue = 0;
	if (!GetPreferencesVar("DisableDzVentsSystem", nValue))
	{
		UpdatePreferencesVar("DisableDzVentsSystem", 0);
		nValue = 0;
	}
	m_bDisableDzVentsSystem = (nValue == 1);

	if (!GetPreferencesVar("DzVentsLogLevel", nValue))
	{
		UpdatePreferencesVar("DzVentsLogLevel", 3);
	}

	nValue = 1;
	if (!GetPreferencesVar("LogEventScriptTrigger", nValue))
	{
		UpdatePreferencesVar("LogEventScriptTrigger", 1);
		nValue = 1;
	}
	m_bLogEventScriptTrigger = (nValue != 0);

	if ((!GetPreferencesVar("WebTheme", sValue)) || (sValue.empty()))
	{
		UpdatePreferencesVar("WebTheme", "default");
	}

	if ((!GetPreferencesVar("FloorplanPopupDelay", nValue)) || (nValue == 0))
	{
		UpdatePreferencesVar("FloorplanPopupDelay", 750);
	}
	if (!GetPreferencesVar("FloorplanFullscreenMode", nValue))
	{
		UpdatePreferencesVar("FloorplanFullscreenMode", 0);
	}
	if (!GetPreferencesVar("FloorplanAnimateZoom", nValue))
	{
		UpdatePreferencesVar("FloorplanAnimateZoom", 1);
	}
	if (!GetPreferencesVar("FloorplanShowSensorValues", nValue))
	{
		UpdatePreferencesVar("FloorplanShowSensorValues", 1);
	}
	if (!GetPreferencesVar("FloorplanShowSwitchValues", nValue))
	{
		UpdatePreferencesVar("FloorplanShowSwitchValues", 0);
	}
	if (!GetPreferencesVar("FloorplanShowSceneNames", nValue))
	{
		UpdatePreferencesVar("FloorplanShowSceneNames", 1);
	}
	if ((!GetPreferencesVar("FloorplanRoomColour", sValue)) || (sValue.empty()))
	{
		UpdatePreferencesVar("FloorplanRoomColour", "Blue");
	}
	if (!GetPreferencesVar("FloorplanActiveOpacity", nValue))
	{
		UpdatePreferencesVar("FloorplanActiveOpacity", 25);
	}
	if (!GetPreferencesVar("FloorplanInactiveOpacity", nValue))
	{
		UpdatePreferencesVar("FloorplanInactiveOpacity", 5);
	}
	if ((!GetPreferencesVar("TempHome", sValue)) || (sValue.empty()))
	{
		UpdatePreferencesVar("TempHome", "20");
	}
	if ((!GetPreferencesVar("TempAway", sValue)) || (sValue.empty()))
	{
		UpdatePreferencesVar("TempAway", "15");
	}
	if ((!GetPreferencesVar("TempComfort", sValue)) || (sValue.empty()))
	{
		UpdatePreferencesVar("TempComfort", "22.0");
	}
	if ((!GetPreferencesVar("DegreeDaysBaseTemperature", sValue)) || (sValue.empty()))
	{
		UpdatePreferencesVar("DegreeDaysBaseTemperature", "18.0");
	}
	if ((!GetPreferencesVar("CoolingDegreeDaysBaseTemperature", sValue)) || (sValue.empty()))
	{
		UpdatePreferencesVar("CoolingDegreeDaysBaseTemperature", "22.0");
	}
	if ((!GetPreferencesVar("HTTPURL", sValue)) || (sValue.empty()))
	{
		sValue = "https://www.somegateway.com/pushurl.php?username=#FIELD1&password=#FIELD2&apikey=#FIELD3&from=#FIELD4&to=#TO&message=#MESSAGE";
		std::string sencoded = base64_encode(sValue);
		UpdatePreferencesVar("HTTPURL", sencoded);
	}
	if ((!GetPreferencesVar("HTTPPostContentType", sValue)) || (sValue.empty()))
	{
		sValue = "application/json";
		std::string sencoded = base64_encode(sValue);
		UpdatePreferencesVar("HTTPPostContentType", sencoded);
	}
	if (!GetPreferencesVar("ShowUpdateEffect", nValue))
	{
		UpdatePreferencesVar("ShowUpdateEffect", 0);
	}
	nValue = 5;
	if (!GetPreferencesVar("ShortLogInterval", nValue))
	{
		UpdatePreferencesVar("ShortLogInterval", nValue);
	}
	if (nValue < 1)
		nValue = 5;
	m_ShortLogInterval = nValue;
	nValue = 0;
	if (!GetPreferencesVar("ShortLogAddOnlyNewValues", nValue))
	{
		UpdatePreferencesVar("ShortLogAddOnlyNewValues", nValue);
	}
	m_bShortLogAddOnlyNewValues = (nValue != 0);

	nValue = 1;
	if (!GetPreferencesVar("LogUnusedSensors", nValue))
	{
		UpdatePreferencesVar("LogUnusedSensors", nValue);
	}
	m_bLogUnusedSensors = (nValue != 0);

	nValue = 60;
	if (!GetPreferencesVar("PriceResolution", nValue))
	{
		UpdatePreferencesVar("PriceResolution", 60);
	}
	if (nValue != 15 && nValue != 30 && nValue != 60)
	{
		nValue = 60;
		UpdatePreferencesVar("PriceResolution", 60);
	}
	m_PriceResolution = nValue;

	if (!GetPreferencesVar("SendErrorsAsNotification", nValue))
	{
		UpdatePreferencesVar("SendErrorsAsNotification", 0);
		nValue = 0;
	}
	_log.ForwardErrorsToNotificationSystem(nValue != 0);

	if (!GetPreferencesVar("IFTTTEnabled", nValue))
	{
		UpdatePreferencesVar("IFTTTEnabled", 0);
	}
	if (!GetPreferencesVar("EmailEnabled", nValue))
	{
		UpdatePreferencesVar("EmailEnabled", 1);
	}
	nValue = 6000;
	if (!GetPreferencesVar("MaxElectricPower", nValue))
	{
		UpdatePreferencesVar("MaxElectricPower", nValue);
	}
	if (nValue < 1)
		nValue = 6000;
	m_max_kwh_usage = nValue;


	if (!GetPreferencesVar("HourIdxElectricityDevice", nValue))
	{
		UpdatePreferencesVar("HourIdxElectricityDevice", 0);
	}
	if (!GetPreferencesVar("HourIdxGasDevice", nValue))
	{
		UpdatePreferencesVar("HourIdxGasDevice", 0);
	}
	if ((!GetPreferencesVar("Currency", sValue)) || (sValue.empty()))
	{
		std::string sstring = "€"; //�
		UpdatePreferencesVar("Currency", sstring);
	}
	if (!GetPreferencesVar("P1DisplayType", nValue))
	{
		UpdatePreferencesVar("P1DisplayType", 0);
	}

	SetUnitsAndScale();

	//Update version in database
	UpdatePreferencesVar("Domoticz_Version", szAppVersion);

	CorrectOffDelaySwitchStates();

	RefreshActualPrices();

	//Start background thread
	if (!StartThread())
		return false;
	return true;
}

void CSQLHelper::CloseDatabase()
{
	std::lock_guard<std::timed_mutex> l(m_sqlQueryMutex);
	if (m_dbase != nullptr)
	{
		OptimizeDatabase(m_dbase);
		sqlite3_close(m_dbase);
		m_dbase = nullptr;
	}
}

void CSQLHelper::StopThread()
{
	if (m_thread)
	{
		RequestStop();
		m_thread->join();
		m_thread.reset();
	}
}

bool CSQLHelper::StartThread()
{
	RequestStart();
	m_thread = std::make_shared<std::thread>([this] { Do_Work(); });
	SetThreadName(m_thread->native_handle(), "SQLHelper");
	return (m_thread != nullptr);
}

bool CSQLHelper::SwitchLightFromTasker(const std::string& idx, const std::string& switchcmd, const std::string& level, const std::string& color, const std::string& User)
{
	_tColor ocolor(color);
	return SwitchLightFromTasker(std::stoull(idx), switchcmd, atoi(level.c_str()), ocolor, User);
}

bool CSQLHelper::SwitchLightFromTasker(uint64_t idx, const std::string& switchcmd, int level, _tColor color, const std::string& User)
{
	//Get Device details
	std::vector<std::vector<std::string> > result;
	result = safe_query("SELECT HardwareID, DeviceID,Unit,Type,SubType,SwitchType,AddjValue2,nValue,sValue,Name,Options FROM DeviceStatus WHERE (ID == %" PRIu64 ")", idx);
	if (result.empty())
		return false;

	std::vector<std::string> sd = result[0];
	int HardwareID = atoi(sd[0].c_str());

	int hindex = m_mainworker.FindDomoticzHardware(HardwareID);
	if (hindex == -1)
	{
		_log.Log(LOG_ERROR, "Switch command not send!, Hardware device disabled or not found!");
		return false;
	}
	CDomoticzHardwareBase* pHardware = m_mainworker.GetHardware(HardwareID);
	if (pHardware == nullptr)
		return false;
	if (pHardware->HwdType == HTYPE_Domoticz)
	{
		DomoticzTCP* pDomoticz = static_cast<DomoticzTCP*>(pHardware);
		bool bret = pDomoticz->SwitchLight(idx, switchcmd, level, color, false, User);
		return (bret) ? MainWorker::SL_OK : MainWorker::SL_ERROR;
	}

	_eSwitchType switchtype = (_eSwitchType)atoi(sd[5].c_str());

	std::string switchCommand = switchcmd;
	bool bret = m_mainworker.SwitchLightInt(sd, switchCommand, level, color, false, User);
	return (bret) ? MainWorker::SL_OK : MainWorker::SL_ERROR;
}

#ifndef WIN32
void CSQLHelper::ManageExecuteScriptTimeout(std::string szCommand, int pid, int timeout, bool *stillRunning, bool *timeoutOccurred)
{	

	auto start = std::chrono::system_clock::now();

	while ( std::chrono::system_clock::now()-start<std::chrono::seconds(timeout) && *stillRunning) // check every second if we have to wait another second
	{
		std::this_thread::sleep_for(std::chrono::milliseconds(1000));
	}

	if (*stillRunning)
	{
		_log.Log(LOG_ERROR,"dzVents script command running longer than specified timeout(%d seconds), cancelling...(%s)", timeout, szCommand.c_str());
		kill (pid,SIGKILL);
		*timeoutOccurred=true;
	}
}
#endif

void CSQLHelper::PerformThreadedAction(const _tTaskItem &tItem)
{
	if (tItem._ItemType == TITEM_EXECUTESHELLCOMMAND)
	{
		std::string command = tItem._sValue;
		std::string callback = tItem._ID;
		std::string path = tItem._sUser;
		int timeout = tItem._nValue;

		std::ifstream infile;
		std::string sLine;
		std::string filename;
		std::string filenamestderr;
		std::string scriptoutput;
		std::string scriptstderr;
		bool commmandExecutedSuccesfully = false;
		int exitcode = 0;
#ifndef WIN32
		int pid;
		bool stillRunning = true;
		std::shared_ptr<std::thread> T;
#endif
		bool timeoutOccurred = false;

		// make sure we have unique filenames
		std::stringstream ss;
		ss << std::this_thread::get_id();
		std::string scriptoutputindextext = ss.str();

		// create filenames for stderr and stdout  ("path+domscript+index+<.out|.err>")
		filename = path;
		filename.append("domscript");
		filename.append(scriptoutputindextext);
		filenamestderr = filename;
		filename.append(".out");       // stdout
		filenamestderr.append(".err"); // stderr

		// Remove temp file if they exist
		if (!remove(filename.c_str()))
			_log.Log(LOG_ERROR, "old temp file (%s) was still there, removing...", filename.c_str());
		if (!remove(filenamestderr.c_str()))
			_log.Log(LOG_ERROR, "old temp file (%s) was still there, removing...", filenamestderr.c_str());

		if (timeout > 0)
		{
			_log.Debug(DEBUG_NORM, "dzVents: Executing shellcommmand %s for max %d seconds", command.c_str(), timeout);
		}
		else
		{
			_log.Debug(DEBUG_NORM, "dzVents: Executing shellcommmand %s", command.c_str());
		}

#ifdef WIN32
		SECURITY_ATTRIBUTES sa;
		sa.nLength = sizeof(sa);
		sa.lpSecurityDescriptor = NULL;
		sa.bInheritHandle = TRUE;

		HANDLE hstdout = CreateFile(_T(filename.c_str()), FILE_APPEND_DATA, FILE_SHARE_WRITE | FILE_SHARE_READ, &sa, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
		HANDLE hstderr = CreateFile(_T(filenamestderr.c_str()), FILE_APPEND_DATA, FILE_SHARE_WRITE | FILE_SHARE_READ, &sa, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);

		PROCESS_INFORMATION pi;
		STARTUPINFO si;
		BOOL ret = FALSE;
		DWORD flags = CREATE_NO_WINDOW;

		ZeroMemory(&pi, sizeof(PROCESS_INFORMATION));
		ZeroMemory(&si, sizeof(STARTUPINFO));
		si.cb = sizeof(STARTUPINFO);
		si.dwFlags |= STARTF_USESTDHANDLES;
		si.hStdInput = NULL;
		si.hStdError = hstderr;
		si.hStdOutput = hstdout;

		ret = CreateProcess(NULL, const_cast<char *>(command.c_str()), NULL, NULL, TRUE, flags, NULL, NULL, &si, &pi);
		if (!ret) // the above command will fail if the executable cannot be found (e.g. a "dir" command). So try again using the command shell
		{
			std::string cmd = "cmd /c ";
			cmd.append(command.c_str());
			_log.Debug(DEBUG_NORM, "Could not execute command, trying again using %s", cmd.c_str());
			ret = CreateProcess(NULL, const_cast<char *>(cmd.c_str()), NULL, NULL, TRUE, flags, NULL, NULL, &si, &pi);
		}

		if (ret)
		{
			// Successfully created the process.  Wait for it to finish.
			DWORD waitstatus;
			if (timeout > 0)
			{
				waitstatus = WaitForSingleObject(pi.hProcess, timeout * 1000);
			}
			else
			{
				waitstatus = WaitForSingleObject(pi.hProcess, INFINITE);
			}

			if (waitstatus == WAIT_TIMEOUT)
			{
				_log.Log(LOG_ERROR, "dzVents: %s has been running longer than specified timeout (%d seconds), cancelling command", command.c_str(), timeout);
				timeoutOccurred = true;
				exitcode = 9; // Analog to error on unix
				commmandExecutedSuccesfully = true;

				if (!TerminateProcess(pi.hProcess, 1))
				{
					_log.Log(LOG_ERROR, "terminate failed");
				}
			}
			else if (waitstatus == WAIT_FAILED)
			{
				_log.Log(LOG_ERROR, "something went wrong while executing %s waiting", command.c_str());
			}
			else
			{

				// all went fine
				// Get the exit code.

				DWORD exitCode;
				GetExitCodeProcess(pi.hProcess, &exitCode);
				_log.Debug(DEBUG_NORM, "Exit code %ld", exitCode);
				exitcode = exitCode;
				commmandExecutedSuccesfully = true;
			}
		}
		else
		{
			_log.Log(LOG_ERROR, "Unable to execute %s", command.c_str());
		}

		// Clear up everything
		CloseHandle(pi.hProcess);
		CloseHandle(pi.hThread);
		CloseHandle(hstdout);
		CloseHandle(hstderr);

#else
		// Start process,  using command on stdin
		pid = fork();
		if (pid == 0)
		{
			// child process
			int fdout = open(filename.c_str(), O_RDWR | O_CREAT, S_IRUSR | S_IWUSR);
			int fderr = open(filenamestderr.c_str(), O_RDWR | O_CREAT, S_IRUSR | S_IWUSR);
			dup2(fdout, 1); // reroute stdout
			dup2(fderr, 2); // reroute srderr
			close(fdout);
			close(fderr);
			exitcode = execl("/bin/sh", "/bin/sh", "-c", command.c_str(), NULL);
			exit(exitcode);
		}

		if (pid == -1)
		{
			_log.Log(LOG_ERROR, "Unable to spawn process");
		}
		else
		{
			if (timeout > 0)
			{
				T = std::make_shared<std::thread>(&CSQLHelper::ManageExecuteScriptTimeout, this, command, pid, timeout, &stillRunning, &timeoutOccurred);
			}
			waitpid(pid, &exitcode, 0);
			stillRunning = false;
			commmandExecutedSuccesfully = true;
		}
#endif

		if (commmandExecutedSuccesfully)
		{

			// get stdout
			infile.open(filename.c_str());
			if (infile.is_open())
			{
				getline(infile, sLine);
				do
				{
					scriptoutput.append(sLine);
					getline(infile, sLine);
					if (!infile.eof())
					{
						scriptoutput.append("\n");
					}
				} while (!infile.eof());

				infile.close();
			}
			else
			{
				_log.Log(LOG_ERROR, "Unable to read file %s", filename.c_str());
			}

			// get stderr
			infile.open(filenamestderr.c_str());
			if (infile.is_open())
			{
				getline(infile, sLine);
				do
				{
					if (!sLine.empty())
						_log.Debug(DEBUG_NORM, "ExecuteScriptError: %s", sLine.c_str());
					scriptstderr.append(sLine);
					getline(infile, sLine);
					if (!infile.eof())
					{
						scriptstderr.append("\n");
					}
				} while (!infile.eof());
				infile.close();
			}
			else
			{
				_log.Log(LOG_ERROR, "Unable to read file %s", filenamestderr.c_str());
			}

			// start callback if applicable
			if (m_bEnableEventSystem && !callback.empty())
			{
				m_mainworker.m_eventsystem.TriggerShellCommand(scriptoutput, scriptstderr, callback, exitcode, timeoutOccurred);
			}
#ifndef WIN32
			if (timeout > 0)
			{
				T->join();
				T.reset();
			}
#endif
			// delete temporary file
			std::this_thread::sleep_for(std::chrono::milliseconds(3000)); // give the time to finish all io from the child processes
			if (remove(filename.c_str()))
			{
				_log.Log(LOG_ERROR, "unable to remove file %s", filename.c_str());
			}
			if (remove(filenamestderr.c_str()))
			{
				_log.Log(LOG_ERROR, " unable to remove file %s", filenamestderr.c_str());
			}
		}
	}
	else if (tItem._ItemType == TITEM_GETURL)
	{
		std::vector<std::string> extraHeaders;
		std::string postData = tItem._command;
		std::string callback = tItem._ID;
		std::string url = tItem._sValue;
		int method = tItem._switchtype;

		if (!tItem._relatedEvent.empty())
			StringSplit(tItem._relatedEvent, "!#", extraHeaders);
		std::string response;
		std::vector<std::string> headerData;

		HTTPClient::_eHTTPmethod tmethod = static_cast<HTTPClient::_eHTTPmethod>(method);

		bool ret = false;
		if (tmethod == HTTPClient::HTTP_METHOD_GET)
		{
			ret = HTTPClient::GET(url, extraHeaders, response, headerData);
		}
		else if (tmethod == HTTPClient::HTTP_METHOD_POST)
		{
			ret = HTTPClient::POST(url, postData, extraHeaders, response, headerData, true, true);
		}
		else if (tmethod == HTTPClient::HTTP_METHOD_PUT)
		{
			ret = HTTPClient::PUT(url, postData, extraHeaders, response, headerData, true);
		}
		else if (tmethod == HTTPClient::HTTP_METHOD_DELETE)
		{
			ret = HTTPClient::Delete(url, postData, extraHeaders, response, headerData, true);
		}
		else if (tmethod == HTTPClient::HTTP_METHOD_PATCH)
		{
			ret = HTTPClient::Patch(url, postData, extraHeaders, response, headerData, true);
		}
		else
			return; // unsupported method

		if (m_bEnableEventSystem && !callback.empty())
		{
			m_mainworker.m_eventsystem.TriggerURL(response, headerData, callback);
		}

		if (!ret)
		{
			_log.Log(LOG_ERROR, "Error opening url: %s", url.c_str());
		}
	}
	else if ((tItem._ItemType == TITEM_SEND_EMAIL) || (tItem._ItemType == TITEM_SEND_EMAIL_TO))
	{
		int nValue;
		if (GetPreferencesVar("EmailEnabled", nValue))
		{
			if (nValue)
			{
				std::string sValue;
				if (GetPreferencesVar("EmailServer", sValue))
				{
					if (!sValue.empty())
					{
						std::string EmailFrom;
						std::string EmailTo;
						const std::string &EmailServer = sValue;
						int EmailPort = 25;
						std::string EmailUsername;
						std::string EmailPassword;
						GetPreferencesVar("EmailFrom", EmailFrom);
						if (tItem._ItemType != TITEM_SEND_EMAIL_TO)
						{
							GetPreferencesVar("EmailTo", EmailTo);
						}
						else
						{
							EmailTo = tItem._command;
						}
						GetPreferencesVar("EmailUsername", EmailUsername);
						GetPreferencesVar("EmailPassword", EmailPassword);

						GetPreferencesVar("EmailPort", EmailPort);

						SMTPClient sclient;
						sclient.SetFrom(CURLEncode::URLDecode(EmailFrom));
						sclient.SetTo(CURLEncode::URLDecode(EmailTo));
						sclient.SetCredentials(base64_decode(EmailUsername), base64_decode(EmailPassword));
						sclient.SetServer(CURLEncode::URLDecode(EmailServer), EmailPort);
						sclient.SetSubject(CURLEncode::URLDecode(tItem._ID));
						sclient.SetHTMLBody(tItem._sValue);
						bool bRet = sclient.SendEmail();

						if (bRet)
							_log.Log(LOG_STATUS, "Notification sent (Email)");
						else
							_log.Log(LOG_ERROR, "Notification failed (Email)");
					}
				}
			}
		}
	}
	else if (tItem._ItemType == TITEM_SEND_SMS)
	{
		m_notifications.SendMessage(0, std::string(""), "clickatell", std::string(""), tItem._ID, tItem._ID, std::string(""), 1, std::string(""), false);
	}
	else if (tItem._ItemType == TITEM_EMAIL_CAMERA_SNAPSHOT)
	{
		m_mainworker.m_cameras.EmailCameraSnapshot(tItem._ID, tItem._sValue);
	}
}

void CSQLHelper::Do_Work()
{
	while (!IsStopRequested(static_cast<const long>(1000.0F / timer_resolution_hz)))
	{
		std::vector<_tTaskItem> _items2do;

		if (m_bAcceptHardwareTimerActive)
		{
			m_iAcceptHardwareTimerCounter -= static_cast<float>(1. / timer_resolution_hz);
			if (m_iAcceptHardwareTimerCounter <= (1.0F / timer_resolution_hz / 2))
			{
				m_bAcceptHardwareTimerActive = false;
				m_bAcceptNewHardware = m_bPreviousAcceptNewHardware;
				UpdatePreferencesVar("AcceptNewHardware", (m_bAcceptNewHardware == true) ? 1 : 0);
				if (!m_bAcceptNewHardware)
				{
					_log.Log(LOG_STATUS, "Receiving of new sensors disabled!...");
				}
			}
		}

		{ // additional scope for lock (accessing size should be within lock too)
			std::lock_guard<std::mutex> l(m_background_task_mutex);
			if (!m_background_task_queue.empty())
			{
				auto itt = m_background_task_queue.begin();
				while (itt != m_background_task_queue.end())
				{
					if (itt->_DelayTime)
					{
						struct timeval tvDiff, DelayTimeEnd;
						getclock(&DelayTimeEnd);
						if (timeval_subtract(&tvDiff, &DelayTimeEnd, &itt->_DelayTimeBegin)) {
							tvDiff.tv_sec = 0;
							tvDiff.tv_usec = 0;
						}
						float diff = ((tvDiff.tv_usec / 1000000.0F) + tvDiff.tv_sec);
						if ((itt->_DelayTime) <= diff)
						{
							_items2do.push_back(*itt);
							itt = m_background_task_queue.erase(itt);
						}
						else
							++itt;
					}
					else
					{
						_items2do.push_back(*itt);
						itt = m_background_task_queue.erase(itt);
					}
				}
			}
		}

		if (_items2do.empty())
		{
			continue;
		}

		for (const auto &itt : _items2do)
		{
			_log.Debug(DEBUG_SQL, "SQLH: Do Task ItemType: %d Cmd: %s Value: %s", itt._ItemType, itt._command.c_str(), itt._sValue.c_str());

			if (itt._ItemType == TITEM_SWITCHCMD)
			{
				if (itt._switchtype == STYPE_Motion)
				{
					std::string devname;
					switch (itt._devType)
					{
					case pTypeLighting1:
					case pTypeLighting2:
					case pTypeLighting3:
					case pTypeLighting5:
					case pTypeLighting6:
					case pTypeColorSwitch:
					case pTypeGeneralSwitch:
					case pTypeHomeConfort:
					case pTypeFS20:
						SwitchLightFromTasker(itt._idx, "Off", 0, NoColor, itt._sUser);
						break;
					case pTypeSecurity1:
						switch (itt._subType)
						{
						case sTypeSecX10M:
							SwitchLightFromTasker(itt._idx, "No Motion", 0, NoColor, itt._sUser);
							break;
						default:
							//just update internally
							UpdateValueInt(itt._HardwareID, itt._OrgHardwareID, itt._ID.c_str(), itt._unit, itt._devType, itt._subType, itt._signallevel, itt._batterylevel,
								itt._nValue, itt._sValue.c_str(), devname, true, itt._sUser.c_str());
							break;
						}
						break;
					case pTypeLighting4:
						//only update internally
						UpdateValueInt(itt._HardwareID, itt._OrgHardwareID, itt._ID.c_str(), itt._unit, itt._devType, itt._subType, itt._signallevel, itt._batterylevel,
							itt._nValue, itt._sValue.c_str(), devname, true, itt._sUser.c_str());
						break;
					default:
						//unknown hardware type, sensor will only be updated internally
						UpdateValueInt(itt._HardwareID, itt._OrgHardwareID, itt._ID.c_str(), itt._unit, itt._devType, itt._subType, itt._signallevel, itt._batterylevel,
							itt._nValue, itt._sValue.c_str(), devname, true, itt._sUser.c_str());
						break;
					}
				}
				else
				{
					if (itt._devType == pTypeLighting4)
					{
						//only update internally
						std::string devname;
						UpdateValueInt(itt._HardwareID, itt._OrgHardwareID, itt._ID.c_str(), itt._unit, itt._devType, itt._subType, itt._signallevel, itt._batterylevel,
							itt._nValue, itt._sValue.c_str(), devname, true, itt._sUser.c_str());
					}
					else
						SwitchLightFromTasker(itt._idx, "Off", 0, NoColor, itt._sUser);
				}
			}
			else if (itt._ItemType == TITEM_EXECUTE_SCRIPT)
			{
				_log.Log(LOG_STATUS, "Executing script: %s", itt._ID.c_str() );

				//start script
#ifdef WIN32
				ShellExecute(NULL, "open", itt._ID.c_str(), itt._sValue.c_str(), NULL, SW_SHOWNORMAL);
#else
				std::string lscript = itt._ID + " " + itt._sValue;
				int ret = system(lscript.c_str());
				if (ret != 0)
				{
					_log.Log(LOG_ERROR, "Error executing script command (%s). returned: %d", itt._ID.c_str(), ret);
				}
#endif
			}
			else if (itt._ItemType == TITEM_SWITCHCMD_EVENT)
			{
				SwitchLightFromTasker(itt._idx, itt._command, itt._level, itt._Color, itt._sUser);
			}

			else if (itt._ItemType == TITEM_SWITCHCMD_SCENE)
			{
				m_mainworker.SwitchScene(itt._idx, itt._command, itt._sUser);
			}
			else if (itt._ItemType == TITEM_SET_VARIABLE)
			{
				std::vector<std::vector<std::string> > result;
				std::stringstream s_str;
				result = safe_query("SELECT Name, ValueType FROM UserVariables WHERE (ID == %" PRIu64 ")", itt._idx);
				if (!result.empty())
				{
					std::vector<std::string> sd = result[0];
					s_str.clear();
					s_str.str("");
					s_str << itt._idx;
					std::string errorMessage;
					if (!UpdateUserVariable(s_str.str(), sd[0], (const _eUsrVariableType)atoi(sd[1].c_str()), itt._sValue, (itt._nValue == 0) ? false : true, errorMessage))
					{
						_log.Log(LOG_ERROR, "Error updating variable %s: %s", sd[0].c_str(), errorMessage.c_str());
					}
					else
					{
						_log.Log(LOG_STATUS, "Set UserVariable %s = %s", sd[0].c_str(), CURLEncode::URLDecode(itt._sValue).c_str());
					}
				}
				else
				{
					_log.Log(LOG_ERROR, "Variable not found!");
				}
			}
			else if (itt._ItemType == TITEM_SET_SETPOINT)
			{
				std::stringstream sstr;
				sstr << itt._idx;
				std::string idx = sstr.str();
				float fValue = (float)atof(itt._sValue.c_str());

				auto result = safe_query("SELECT a.[Type] FROM Hardware as a, DeviceStatus as b WHERE (b.ID == %" PRIu64 ") AND (a.ID == b.HardwareID)", itt._idx);
				if (!result.empty())
				{
					_eHardwareTypes HwdType = (_eHardwareTypes)atoi(result[0][0].c_str());
					if (HwdType == HTYPE_EVOHOME_SCRIPT || HwdType == HTYPE_EVOHOME_SERIAL || HwdType == HTYPE_EVOHOME_WEB || HwdType == HTYPE_EVOHOME_TCP)
						m_mainworker.SetSetPointEvo(idx, fValue, itt._command, itt._sUntil, itt._sUser);
					else
						m_mainworker.SetSetPoint(idx, fValue, itt._sUser);
				}
			}
			else if (itt._ItemType == TITEM_SEND_NOTIFICATION)
			{
				std::vector<std::string> splitresults;
				StringSplit(itt._command, "!#", splitresults);
				if (splitresults.size() >= 4) {
					std::string subsystem;
					if (splitresults.size() > 4)
						subsystem = splitresults[4];
					if (subsystem.empty()) {
						subsystem = NOTIFYALL;
					}
					if (subsystem == "gcm") {
						_log.Log(LOG_STATUS, "Deprecated Notification system specified (gcm), change this to 'fcm'!");
						subsystem = "fcm";
					}
					m_notifications.SendMessageEx(0, std::string(""), subsystem, std::string(""), splitresults[0], splitresults[1], splitresults[2], static_cast<int>(itt._idx), splitresults[3], true);
				}
			}
			else if (itt._ItemType == TITEM_SEND_IFTTT_TRIGGER)
			{
				std::vector<std::string> splitresults;
				StringSplit(itt._command, "!#", splitresults);
				if (!splitresults.empty())
				{
					std::string sValue1, sValue2, sValue3;
					if (!splitresults.empty())
						sValue1 = splitresults[0];
					if (splitresults.size() > 1)
						sValue2 = splitresults[1];
					if (splitresults.size() > 2)
						sValue3 = splitresults[2];
					IFTTT::Send_IFTTT_Trigger(itt._ID, sValue1, sValue2, sValue3);
				}
			}
			else if (itt._ItemType == TITEM_UPDATEDEVICE)
			{
				m_mainworker.UpdateDevice(static_cast<int>(itt._idx), itt._nValue, itt._sValue, itt._sUser, 12, 255, (itt._switchtype ? true : false));
			}
			else if (itt._ItemType == TITEM_CUSTOM_COMMAND)
			{
				m_mainworker.m_eventsystem.CustomCommand(itt._idx, itt._command);
			}
			else if (itt._ItemType == TITEM_CUSTOM_EVENT)
			{
				Json::Value eventInfo;
				eventInfo["name"] = itt._ID;
				eventInfo["data"] = itt._sValue;
				m_mainworker.m_notificationsystem.Notify(Notification::DZ_CUSTOM, Notification::STATUS_INFO, JSonToRawString(eventInfo));
			}
			else if (itt._ItemType == TITEM_EXECUTESHELLCOMMAND || itt._ItemType == TITEM_GETURL || itt._ItemType == TITEM_SEND_EMAIL || itt._ItemType == TITEM_SEND_EMAIL_TO ||
				 itt._ItemType == TITEM_SEND_SMS || itt._ItemType == TITEM_EMAIL_CAMERA_SNAPSHOT)
			{
				// All actions which should not be on the main SQL Helper thread will get their own thread
				std::thread ActionThread([this, itt] { PerformThreadedAction(itt); });
				ActionThread.detach();
			}
		}
	}
}

void CSQLHelper::SetDatabaseName(const std::string& DBName)
{
	m_dbase_name = DBName;
}

void CSQLHelper::SetJournalMode(const std::string& mode)
{
	m_journal_mode = mode;
}

bool CSQLHelper::DoesColumnExistsInTable(const std::string& columnname, const std::string& tablename)
{
	if (!m_dbase)
	{
		_log.Log(LOG_ERROR, "Database not open!!...Check your user rights!..");
		return false;
	}
	bool columnExists = false;

	sqlite3_stmt* statement;
	std::string szQuery = "SELECT [" + columnname + "] FROM " + tablename;
	if (sqlite3_prepare_v2(m_dbase, szQuery.c_str(), -1, &statement, nullptr) == SQLITE_OK)
	{
		columnExists = true;
		sqlite3_finalize(statement);
	}
	return columnExists;
}

void CSQLHelper::safe_exec_no_return(const char* fmt, ...)
{
	if (!m_dbase)
		return;

	va_list args;
	va_start(args, fmt);
	char* zQuery = sqlite3_vmprintf(fmt, args);
	va_end(args);
	if (!zQuery)
		return;
	sqlite3_exec(m_dbase, zQuery, nullptr, nullptr, nullptr);
	sqlite3_free(zQuery);
}

int CSQLHelper::safe_exec_changes(const char* fmt, ...)
{
	if (!m_dbase)
		return -1;

	va_list args;
	va_start(args, fmt);
	char* zQuery = sqlite3_vmprintf(fmt, args);
	va_end(args);
	if (!zQuery)
		return -1;
	std::string szQuery = zQuery;
	sqlite3_free(zQuery);

	std::unique_lock<std::timed_mutex> l(m_sqlQueryMutex, std::defer_lock);
	if (!l.try_lock_for(std::chrono::minutes(5)))
	{
		_log.Log(LOG_ERROR, "SQL exec mutex timeout (>5min, possible query backlog). Query: %.200s", szQuery.c_str());
		return -1;
	}
	char* errMsg = nullptr;
	_log.Debug(DEBUG_SQL, "Exec:%s", szQuery.c_str());
	if (sqlite3_exec(m_dbase, szQuery.c_str(), nullptr, nullptr, &errMsg) != SQLITE_OK)
	{
		_log.Log(LOG_ERROR, "SQL exec failed: %s (%.200s)", errMsg ? errMsg : "unknown error", szQuery.c_str());
		sqlite3_free(errMsg);
		return -1;
	}
	return sqlite3_changes(m_dbase);
}

bool CSQLHelper::safe_UpdateBlobInTableWithID(const std::string& Table, const std::string& Column, const std::string& sID, const std::string& BlobData)
{
	if (!m_dbase)
		return false;

	std::unique_lock<std::timed_mutex> l(m_sqlQueryMutex, std::defer_lock);
	if (!l.try_lock_for(std::chrono::minutes(5)))
	{
		_log.Log(LOG_ERROR, "SQL blob-update mutex timeout (Table=%s, ID=%s)", Table.c_str(), sID.c_str());
		return false;
	}

	sqlite3_stmt *stmt = nullptr;
	char* zQuery = sqlite3_mprintf("UPDATE %q SET %q = ? WHERE ID=%q", Table.c_str(), Column.c_str(), sID.c_str());
	if (!zQuery)
	{
		_log.Log(LOG_ERROR, "SQL: Out of memory, or invalid printf!....");
		return false;
	}
	int rc = sqlite3_prepare_v2(m_dbase, zQuery, -1, &stmt, nullptr);
	sqlite3_free(zQuery);
	if (rc != SQLITE_OK)
		return false;
	rc = sqlite3_bind_blob(stmt, 1, BlobData.c_str(), static_cast<int>(BlobData.size()), SQLITE_STATIC);
	if (rc != SQLITE_OK)
	{
		sqlite3_finalize(stmt);
		return false;
	}
	rc = sqlite3_step(stmt);
	sqlite3_finalize(stmt);
	return (rc == SQLITE_DONE);
}

std::vector<std::vector<std::string>> CSQLHelper::safe_query(const char *fmt, ...)
{
	std::vector<std::vector<std::string> > results;
	try
	{
		va_list args;
		va_start(args, fmt);
		char* zQuery = sqlite3_vmprintf(fmt, args);
		va_end(args);
		if (!zQuery)
		{
			_log.Log(LOG_ERROR, "SQL: Out of memory, or invalid printf!....");
			std::vector<std::vector<std::string> > results;
			return results;
		}
		results = query(zQuery);
		sqlite3_free(zQuery);
	}
	catch (const std::exception& e)
	{
		_log.Log(LOG_ERROR, "SQL query error!");
#ifdef _DEBUG
		_log.Log(LOG_ERROR, "-----------------\n%s\n----------------", boost::diagnostic_information(e).c_str());
#else
		(void)e;
#endif
	}
	return results;
}

std::vector<std::vector<std::string>> CSQLHelper::unsafe_query(const std::string& szQuery)
{
	return query(szQuery);
}

std::vector<std::vector<std::string> > CSQLHelper::query(const std::string& szQuery)
{
	if (!m_dbase)
	{
		_log.Log(LOG_ERROR, "Database not open!!...Check your user rights!..");
		std::vector<std::vector<std::string> > results;
		return results;
	}
	std::unique_lock<std::timed_mutex> l(m_sqlQueryMutex, std::defer_lock);
	if (!l.try_lock_for(std::chrono::minutes(5)))
	{
		_log.Log(LOG_ERROR, "SQL query mutex timeout (>5min, possible query backlog). Query: %.200s", szQuery.c_str());
		return {};
	}

	sqlite3_stmt* statement;
	std::vector<std::vector<std::string> > results;
	_log.Debug(DEBUG_SQL, "Query:%s", szQuery.c_str());
	if (sqlite3_prepare_v2(m_dbase, szQuery.c_str(), -1, &statement, nullptr) == SQLITE_OK)
	{
		int cols = sqlite3_column_count(statement);
		while (true)
		{
			int result = sqlite3_step(statement);
			if (result == SQLITE_ROW)
			{
				std::vector<std::string> values;
				for (int col = 0; col < cols; col++)
				{
					char* value = (char*)sqlite3_column_text(statement, col);
					if ((value == nullptr) && (col == 0))
						break;
					if (value == nullptr)
						values.push_back(std::string("")); //insert empty string
					else
						values.push_back(value);
				}
				if (!values.empty())
					results.push_back(values);
			}
			else
			{
				break;
			}
		}
		sqlite3_finalize(statement);
	}

	std::string error = sqlite3_errmsg(m_dbase);
	if (error != "not an error")
		_log.Log(LOG_ERROR, "SQL Query(\"%s\") : %s", szQuery.c_str(), error.c_str());
	return results;
}

std::vector<std::vector<std::string> > CSQLHelper::safe_queryBlob(const char* fmt, ...)
{
	va_list args;
	std::vector<std::vector<std::string> > results;
	va_start(args, fmt);
	char* zQuery = sqlite3_vmprintf(fmt, args);
	va_end(args);
	if (!zQuery)
	{
		_log.Log(LOG_ERROR, "SQL: Out of memory, or invalid printf!....");
		std::vector<std::vector<std::string> > results;
		return results;
	}
	results = queryBlob(zQuery);
	sqlite3_free(zQuery);
	return results;
}

std::vector<std::vector<std::string> > CSQLHelper::queryBlob(const std::string& szQuery)
{
	if (!m_dbase)
	{
		_log.Log(LOG_ERROR, "Database not open!!...Check your user rights!..");
		std::vector<std::vector<std::string> > results;
		return results;
	}
	std::lock_guard<std::timed_mutex> l(m_sqlQueryMutex);

	sqlite3_stmt* statement;
	std::vector<std::vector<std::string> > results;

	if (sqlite3_prepare_v2(m_dbase, szQuery.c_str(), -1, &statement, nullptr) == SQLITE_OK)
	{
		int cols = sqlite3_column_count(statement);
		while (true)
		{
			int result = sqlite3_step(statement);
			if (result == SQLITE_ROW)
			{
				std::vector<std::string> values;
				for (int col = 0; col < cols; col++)
				{
					int blobSize = sqlite3_column_bytes(statement, col);
					char* value = (char*)sqlite3_column_blob(statement, col);
					if ((blobSize == 0) && (col == 0))
						break;
					if (value == nullptr)
						values.push_back(std::string("")); //insert empty string
					else
						values.push_back(std::string(value, value + blobSize));
				}
				if (!values.empty())
					results.push_back(values);
			}
			else
			{
				break;
			}
		}
		sqlite3_finalize(statement);
	}

	std::string error = sqlite3_errmsg(m_dbase);
	if (error != "not an error")
		_log.Log(LOG_ERROR, "SQL Query(\"%s\") : %s", szQuery.c_str(), error.c_str());
	return results;
}

uint64_t CSQLHelper::CreateDevice(const int HardwareID, const int SensorType, const int SensorSubType, std::string &devname, const unsigned long nid, const std::string &soptions,
				  const std::string &userName)
{
	uint64_t DeviceRowIdx = (uint64_t)-1;
	char ID[20];
	sprintf(ID, "%lu", nid);

#ifdef ENABLE_PYTHON
	{
		std::vector<std::vector<std::string> > result;
		result = safe_query("SELECT Type FROM Hardware WHERE (ID == %d)", HardwareID);
		if (!result.empty())
		{
			std::vector<std::string> sd = result[0];
			_eHardwareTypes Type = (_eHardwareTypes)atoi(sd[0].c_str());
			if (Type == HTYPE_PythonPlugin)
			{
				// Not allowed to add device to plugin HW (plugin framework does not use key column "ID" but instead uses column "unit" as key)
				_log.Log(LOG_ERROR, "CSQLHelper::CreateDevice: Not allowed to add device owned by plugin %u!", HardwareID);
				return DeviceRowIdx;
			}
		}
	}
#endif

	switch (SensorType)
	{
	case pTypeTEMP:
	case pTypeWEIGHT:
		DeviceRowIdx = UpdateValue(HardwareID, 0, ID, 1, SensorType, SensorSubType, 12, 255, 0, "0.0", devname, true, userName.c_str());
		break;
	case pTypeUV:
		DeviceRowIdx = UpdateValue(HardwareID, 0, ID, 1, SensorType, SensorSubType, 12, 255, 0, "0.0;0.0", devname, true, userName.c_str());
		break;
	case pTypeRAIN:
		DeviceRowIdx = UpdateValue(HardwareID, 0, ID, 1, SensorType, SensorSubType, 12, 255, 0, "0;0", devname, true, userName.c_str());
		break;
	case pTypeTEMP_BARO:
		DeviceRowIdx = UpdateValue(HardwareID, 0, ID, 1, SensorType, SensorSubType, 12, 255, 0, "0.0;1038.0;0;188.0", devname, true, userName.c_str());
		break;
	case pTypeHUM:
		DeviceRowIdx = UpdateValue(HardwareID, 0, ID, 1, SensorType, SensorSubType, 12, 255, 50, "1", devname, true, userName.c_str());
		break;
	case pTypeTEMP_HUM:
		DeviceRowIdx = UpdateValue(HardwareID, 0, ID, 1, SensorType, SensorSubType, 12, 255, 0, "0.0;50;1", devname, true, userName.c_str());
		break;
	case pTypeTEMP_HUM_BARO:
		DeviceRowIdx = UpdateValue(HardwareID, 0, ID, 1, SensorType, SensorSubType, 12, 255, 0, "0.0;50;1;1010;1", devname, true, userName.c_str());
		break;
	case pTypeRFXMeter:
		DeviceRowIdx = UpdateValue(HardwareID, 0, ID, 1, SensorType, SensorSubType, 10, 255, 0, "0", devname, true, userName.c_str());
		break;
	case pTypeUsage:
	case pTypeLux:
	case pTypeP1Gas:
		DeviceRowIdx = UpdateValue(HardwareID, 0, ID, 1, SensorType, SensorSubType, 12, 255, 0, "0", devname, true, userName.c_str());
		break;
	case pTypeP1Power:
		DeviceRowIdx = UpdateValue(HardwareID, 0, ID, 1, SensorType, SensorSubType, 12, 255, 0, "0;0;0;0;0;0", devname, true, userName.c_str());
		break;
	case pTypeAirQuality:
		DeviceRowIdx = UpdateValue(HardwareID, 0, ID, 1, SensorType, SensorSubType, 12, 255, 0, devname, true, userName.c_str());
		break;
	case pTypeCURRENT:
		//Current/Ampere
		DeviceRowIdx = UpdateValue(HardwareID, 0, ID, 1, SensorType, SensorSubType, 12, 255, 0, "0.0;0.0;0.0", devname, true, userName.c_str());
		break;
	case pTypeSetpoint: //Thermostat Setpoint
	{
		unsigned char ID1 = (unsigned char)((nid & 0xFF000000) >> 24);
		unsigned char ID2 = (unsigned char)((nid & 0x00FF0000) >> 16);
		unsigned char ID3 = (unsigned char)((nid & 0x0000FF00) >> 8);
		unsigned char ID4 = (unsigned char)((nid & 0x000000FF));
		sprintf(ID, "%X%02X%02X%02X", ID1, ID2, ID3, ID4);

		DeviceRowIdx = UpdateValue(HardwareID, 0, ID, 1, SensorType, SensorSubType, 12, 255, 0, "20.5", devname, true, userName.c_str());
		break;
	}


	case pTypeThermostat6:
	{
		unsigned char ID1 = (unsigned char)((nid & 0xFF000000) >> 24);
		unsigned char ID2 = (unsigned char)((nid & 0x00FF0000) >> 16);
		unsigned char ID3 = (unsigned char)((nid & 0x0000FF00) >> 8);
		unsigned char ID4 = (unsigned char)((nid & 0x000000FF));
		sprintf(ID, "%X%02X%02X%02X", ID1, ID2, ID3, ID4);

		std::string sValue;
		if (SensorSubType == sTypeThermostat6Temp)
			sValue = "20.0;20.0";
		else if (SensorSubType == sTypeThermostat6TempHum)
			sValue = "20.0;20.0;50;1";
		else if (SensorSubType == sTypeThermostat6TempBaro)
			sValue = "20.0;20.0;1013;0";
		else if (SensorSubType == sTypeThermostat6TempHumBaro)
			sValue = "20.0;20.0;50;1;1013;0";

		DeviceRowIdx = UpdateValue(HardwareID, 0, ID, 1, SensorType, SensorSubType, 12, 255, 0, sValue.c_str(), devname, true, userName.c_str());
		break;
	}

	case pTypeGeneral:
	{
		switch (SensorSubType)
		{
		case sTypePressure: //Pressure (Bar)
		case sTypePercentage: //Percentage
		case sTypeWaterflow: //Waterflow
		{
			std::string rID = std::string(ID);
			padLeft(rID, 8, '0');
			DeviceRowIdx = UpdateValue(HardwareID, 0, rID.c_str(), 1, SensorType, SensorSubType, 12, 255, 0, "0.0", devname, true, userName.c_str());
		}
		break;
		case sTypeCounterIncremental:
			DeviceRowIdx = UpdateValue(HardwareID, 0, ID, 1, SensorType, SensorSubType, 12, 255, 0, "0", devname, true, userName.c_str());
			break;
		case sTypeManagedCounter:
			DeviceRowIdx = UpdateValue(HardwareID, 0, ID, 1, SensorType, SensorSubType, 12, 255, 0, "-1;0", devname, true, userName.c_str());
			break;
		case sTypeVoltage:		//Voltage
		{
			std::string rID = std::string(ID);
			padLeft(rID, 8, '0');
			DeviceRowIdx = UpdateValue(HardwareID, 0, rID.c_str(), 1, SensorType, SensorSubType, 12, 255, 0, "0.000", devname, true, userName.c_str());
		}
		break;
		case sTypeTextStatus:		//Text
		{
			std::string rID = std::string(ID);
			padLeft(rID, 8, '0');
			DeviceRowIdx = UpdateValue(HardwareID, 0, rID.c_str(), 1, SensorType, SensorSubType, 12, 255, 0, "Hello World", devname, true, userName.c_str());
		}
		break;
		case sTypeAlert:		//Alert
			DeviceRowIdx = UpdateValue(HardwareID, 0, ID, 1, SensorType, SensorSubType, 12, 255, 0, "No Alert!", devname, true, userName.c_str());
			break;
		case sTypeSoundLevel:		//Sound Level
		{
			std::string rID = std::string(ID);
			padLeft(rID, 8, '0');
			DeviceRowIdx = UpdateValue(HardwareID, 0, rID.c_str(), 1, SensorType, SensorSubType, 12, 255, 0, "65", devname, true, userName.c_str());
		}
		break;
		case sTypeBaro:		//Barometer (hPa)
		{
			std::string rID = std::string(ID);
			padLeft(rID, 8, '0');
			DeviceRowIdx = UpdateValue(HardwareID, 0, rID.c_str(), 1, SensorType, SensorSubType, 12, 255, 0, "1021.34;0", devname, true, userName.c_str());
		}
		break;
		case sTypeVisibility:		//Visibility (km)
			DeviceRowIdx = UpdateValue(HardwareID, 0, ID, 1, SensorType, SensorSubType, 12, 255, 0, "10.3", devname, true, userName.c_str());
			break;
		case sTypeDistance:		//Distance (cm)
		{
			std::string rID = std::string(ID);
			padLeft(rID, 8, '0');
			DeviceRowIdx = UpdateValue(HardwareID, 0, rID.c_str(), 1, SensorType, SensorSubType, 12, 255, 0, "123.4", devname, true, userName.c_str());
		}
		break;
		case sTypeSoilMoisture:		//Soil Moisture
		{
			std::string rID = std::string(ID);
			padLeft(rID, 8, '0');
			DeviceRowIdx = UpdateValue(HardwareID, 0, rID.c_str(), 1, SensorType, SensorSubType, 12, 255, 3, devname, true, userName.c_str());
		}
		break;
		case sTypeLeafWetness:		//Leaf Wetness
		{
			std::string rID = std::string(ID);
			padLeft(rID, 8, '0');
			DeviceRowIdx = UpdateValue(HardwareID, 0, rID.c_str(), 1, SensorType, SensorSubType, 12, 255, 2, devname, true, userName.c_str());
		}
		break;
		case sTypeKwh:		//kWh
		{
			std::string rID = std::string(ID);
			padLeft(rID, 8, '0');
			DeviceRowIdx = UpdateValue(HardwareID, 0, rID.c_str(), 1, SensorType, SensorSubType, 12, 255, 0, "0;0.0", devname, true, userName.c_str());
		}
		break;
		case sTypeCurrent:		//Current (Single)
		{
			std::string rID = std::string(ID);
			padLeft(rID, 8, '0');
			DeviceRowIdx = UpdateValue(HardwareID, 0, rID.c_str(), 1, SensorType, SensorSubType, 12, 255, 0, "0.0", devname, true, userName.c_str());
		}
		break;
		case sTypeSolarRadiation:		//Solar Radiation
		{
			std::string rID = std::string(ID);
			padLeft(rID, 8, '0');
			DeviceRowIdx = UpdateValue(HardwareID, 0, rID.c_str(), 1, SensorType, SensorSubType, 12, 255, 0, "1.0", devname, true, userName.c_str());
		}
		break;
		case sTypeCustom:			//Custom
		{
			if (!soptions.empty())
			{
				std::string rID = std::string(ID);
				padLeft(rID, 8, '0');
				DeviceRowIdx = UpdateValue(HardwareID, 0, rID.c_str(), 1, SensorType, SensorSubType, 12, 255, 0, "0.0", devname, true, userName.c_str());
				if (DeviceRowIdx != (uint64_t)-1)
				{
					//Set the Label
					safe_query("UPDATE DeviceStatus SET Options='%q' WHERE (ID==%" PRIu64 ")", soptions.c_str(), DeviceRowIdx);
				}
			}
			break;
		}
		}
		break;
	}

	case pTypeWIND:
	{
		switch (SensorSubType)
		{
		case sTypeWIND1:			// sTypeWIND1
		case sTypeWIND4:			//Wind + Temp + Chill
			DeviceRowIdx = UpdateValue(HardwareID, 0, ID, 1, SensorType, SensorSubType, 12, 255, 0, "0;N;0;0;0;0", devname, true, userName.c_str());
			break;
		}
		break;
	}

	case pTypeGeneralSwitch:
	{
		switch (SensorSubType)
		{
		case sSwitchGeneralSwitch:		//Switch
		{
			sprintf(ID, "%08lX", nid);
			DeviceRowIdx = UpdateValue(HardwareID, 0, ID, 1, SensorType, SensorSubType, 12, 255, 0, "100", devname, true, userName.c_str());
		}
		break;
		case sSwitchTypeSelector:		//Selector Switch
		{
			unsigned char ID1 = (unsigned char)((nid & 0xFF000000) >> 24);
			unsigned char ID2 = (unsigned char)((nid & 0x00FF0000) >> 16);
			unsigned char ID3 = (unsigned char)((nid & 0x0000FF00) >> 8);
			unsigned char ID4 = (unsigned char)((nid & 0x000000FF));
			sprintf(ID, "%02X%02X%02X%02X", ID1, ID2, ID3, ID4);
			DeviceRowIdx = UpdateValue(HardwareID, 0, ID, 1, SensorType, SensorSubType, 12, 255, 0, "0", devname, true, userName.c_str());
			if (DeviceRowIdx != (uint64_t)-1)
			{
				//Set switch type to selector
				safe_query("UPDATE DeviceStatus SET SwitchType=%d WHERE (ID==%" PRIu64 ")", STYPE_Selector, DeviceRowIdx);
				//Set default device options
				SetDeviceOptions(DeviceRowIdx, BuildDeviceOptions("SelectorStyle:0;LevelNames:Off|Level1|Level2|Level3", false));
			}
		}
		break;
		}
		break;
	}

	case pTypeColorSwitch:
	{
		switch (SensorSubType)
		{
		case sTypeColor_RGB:		 //RGB switch
		case sTypeColor_RGB_W:	   //RGBW switch
		case sTypeColor_RGB_CW_WW:   //RGBWW switch
		case sTypeColor_RGB_W_Z:	 //RGBWZ switch
		case sTypeColor_RGB_CW_WW_Z: //RGBWWZ switch
		case sTypeColor_White:	   //Monochrome white switch
		case sTypeColor_CW_WW:	   //Adjustable color temperature white switch
		{
			std::string rID = std::string(ID);
			padLeft(rID, 8, '0');
			DeviceRowIdx = UpdateValue(HardwareID, 0, rID.c_str(), 1, SensorType, SensorSubType, 12, 255, 1, devname, true, userName.c_str());
			if (DeviceRowIdx != (uint64_t)-1)
			{
				//Set switch type to dimmer
				safe_query("UPDATE DeviceStatus SET SwitchType=%d WHERE (ID==%" PRIu64 ")", STYPE_Dimmer, DeviceRowIdx);
			}
		}
		break;
		}
		break;
	}
	}

	if (DeviceRowIdx != (uint64_t)-1)
	{
		safe_query("UPDATE DeviceStatus SET Used=1 WHERE (ID==%" PRIu64 ")", DeviceRowIdx);
		m_mainworker.m_eventsystem.GetCurrentStates();
	}

	return DeviceRowIdx;
}

uint64_t CSQLHelper::UpdateValue(const int HardwareID, int OrgHardwareID, const char* ID, const unsigned char unit, const unsigned char devType, const unsigned char subType, const unsigned char signallevel, const unsigned char batterylevel, const int nValue, std::string& devname, const bool bUseOnOffAction, const char* User)
{
	return UpdateValue(HardwareID, OrgHardwareID, ID, unit, devType, subType, signallevel, batterylevel, nValue, "", devname, bUseOnOffAction, User);
}

uint64_t CSQLHelper::UpdateValue(const int HardwareID, int OrgHardwareID, const char* ID, const unsigned char unit, const unsigned char devType, const unsigned char subType, const unsigned char signallevel, const unsigned char batterylevel, const char* sValue, std::string& devname, const bool bUseOnOffAction, const char* User)
{
	return UpdateValue(HardwareID, OrgHardwareID, ID, unit, devType, subType, signallevel, batterylevel, 0, sValue, devname, bUseOnOffAction, User);
}

uint64_t CSQLHelper::UpdateValue(const int HardwareID, int OrgHardwareID, const char* ID, const unsigned char unit, const unsigned char devType, const unsigned char subType, const unsigned char signallevel, const unsigned char batterylevel, const int nValue, const char* sValue, std::string& devname, const bool bUseOnOffAction, const char* User)
{
	uint64_t devRowID = UpdateValueInt(HardwareID, OrgHardwareID, ID, unit, devType, subType, signallevel, batterylevel, nValue, sValue, devname, bUseOnOffAction, User);
	if (devRowID == (uint64_t)-1)
		return -1;

	if (!IsLightOrSwitch(devType, subType))
	{
		return devRowID;
	}

	//Get the ID of this device
	std::vector<std::vector<std::string> > result, result2;

	result = safe_query("SELECT ID FROM DeviceStatus WHERE (HardwareID=%d AND DeviceID='%q' AND Unit=%d AND Type=%d AND SubType=%d)", HardwareID, ID, unit, devType, subType);
	if (result.empty())
		return devRowID; //should never happen, because it was previously inserted if non-existent

	std::string idx = result[0][0];
	std::string sLastUpdate = TimeToString(nullptr, TF_DateTime);

	//Check if this switch was a Sub/Slave device for other devices, if so adjust the state of those other devices
	result = safe_query("SELECT A.ParentID, B.Name, B.HardwareID, B.[Type], B.[SubType], B.Unit FROM LightSubDevices as A, DeviceStatus as B WHERE (A.DeviceRowID=='%q') AND (A.DeviceRowID!=A.ParentID) AND (B.[ID] == A.ParentID)", idx.c_str());
	if (!result.empty())
	{
		//This is a sub/slave device for another main device
		//Set the Main Device state to the same state as this device
		for (const auto &sd : result)
		{
			safe_query(
				"UPDATE DeviceStatus SET nValue=%d, sValue='%q', LastUpdate='%q' WHERE (ID == '%q')",
				nValue,
				sValue,
				sLastUpdate.c_str(),
				sd[0].c_str()
			);

			//Call the EventSystem for the main switch
			uint64_t ParentID = (uint64_t)atoll(sd[0].c_str());
			std::string ParentName = sd[1];
			int ParentHardwareID = atoi(sd[2].c_str());
			unsigned char ParentType = (unsigned char)atoi(sd[3].c_str());
			unsigned char ParentSubType = (unsigned char)atoi(sd[4].c_str());
			unsigned char ParentUnit = (unsigned char)atoi(sd[5].c_str());
			m_mainworker.m_eventsystem.ProcessDevice(ParentHardwareID, ParentID, ParentUnit, ParentType, ParentSubType, signallevel, batterylevel, nValue, sValue, sLastUpdate);

			m_mainworker.sOnDeviceUpdate(std::stoi(sd[2]), std::stoll(sd[0]));

			//Set the status of all slave devices from this device (except the one we just received) to off
			//Check if this switch was a Sub/Slave device for other devices, if so adjust the state of those other devices
			result2 = safe_query(
				"SELECT a.DeviceRowID, b.Type, b.HardwareID, b.Unit, b.SubType, b.SignalLevel, b.BatteryLevel FROM LightSubDevices a, DeviceStatus b WHERE (a.ParentID=='%q') AND (a.DeviceRowID!='%q') AND (b.ID == a.DeviceRowID) AND (a.DeviceRowID!=a.ParentID)",
				sd[0].c_str(),
				idx.c_str()
			);
			if (!result2.empty())
			{
				for (const auto &sd : result2)
				{
					int oDevType = atoi(sd[1].c_str());
					int newnValue = 0;
					switch (oDevType)
					{
					case pTypeLighting1:
						newnValue = light1_sOff;
						break;
					case pTypeLighting2:
						newnValue = light2_sOff;
						break;
					case pTypeLighting3:
						newnValue = light3_sOff;
						break;
					case pTypeLighting4:
						newnValue = 0;//light4_sOff;
						break;
					case pTypeLighting5:
						newnValue = light5_sOff;
						break;
					case pTypeLighting6:
						newnValue = light6_sOff;
						break;
					case pTypeColorSwitch:
						newnValue = Color_LedOff;
						break;
					case pTypeSecurity1:
						newnValue = sStatusNormal;
						break;
					case pTypeSecurity2:
						newnValue = 0;// sStatusNormal;
						break;
					case pTypeCurtain:
						newnValue = curtain_sOpen;
						break;
					case pTypeBlinds:
						newnValue = blinds_sOpen;
						break;
					case pTypeRFY:
						newnValue = rfy_sUp;
						break;
					case pTypeThermostat2:
						newnValue = thermostat2_sOff;
						break;
					case pTypeThermostat3:
						newnValue = thermostat3_sOff;
						break;
					case pTypeThermostat4:
						newnValue = thermostat4_sOff;
						break;
					case pTypeRadiator1:
						newnValue = Radiator1_sNight;
						break;
					case pTypeGeneralSwitch:
						newnValue = gswitch_sOff;
						break;
					case pTypeHomeConfort:
						newnValue = HomeConfort_sOff;
						break;
					case pTypeFS20:
						newnValue = fs20_sOff;
						break;
					case pTypeDDxxxx:
						newnValue = DDxxxx_Up;
						break;
					default:
						continue;
					}
					safe_query(
						"UPDATE DeviceStatus SET nValue=%d, sValue='%q', LastUpdate='%q' WHERE (ID == '%q')",
						newnValue,
						"",
						sLastUpdate.c_str(),
						sd[0].c_str()
					);
					m_mainworker.sOnDeviceUpdate(std::stoi(sd[2]), std::stoll(sd[0]));
					// Feed the new state to the event system as well, so scripts and the Python
					// event module see the slave change and not only the web sockets.
					m_mainworker.m_eventsystem.ProcessDevice(std::stoi(sd[2]), std::stoull(sd[0]), (unsigned char)atoi(sd[3].c_str()), (unsigned char)oDevType, (unsigned char)atoi(sd[4].c_str()), (unsigned char)atoi(sd[5].c_str()), (unsigned char)atoi(sd[6].c_str()), newnValue, "", sLastUpdate);
				}
			}
			// TODO: Should plugin be notified?
		}
	}

	//If this is a 'Main' device, and it has Sub/Slave devices,
	//set the status of the Sub/Slave devices to Off, as we might be out of sync then
	result = safe_query(
		"SELECT a.DeviceRowID, b.Type, b.HardwareID, b.Unit, b.SubType, b.SignalLevel, b.BatteryLevel FROM LightSubDevices a, DeviceStatus b WHERE (a.ParentID=='%q') AND (b.ID == a.DeviceRowID) AND (a.DeviceRowID!=a.ParentID)",
		idx.c_str()
	);
	if (!result.empty())
	{
		//set the status to off
		for (const auto &sd : result)
		{
			int oDevType = atoi(sd[1].c_str());
			int newnValue = 0;
			switch (oDevType)
			{
			case pTypeLighting1:
				newnValue = light1_sOff;
				break;
			case pTypeLighting2:
				newnValue = light2_sOff;
				break;
			case pTypeLighting3:
				newnValue = light3_sOff;
				break;
			case pTypeLighting4:
				newnValue = 0;//light4_sOff;
				break;
			case pTypeLighting5:
				newnValue = light5_sOff;
				break;
			case pTypeLighting6:
				newnValue = light6_sOff;
				break;
			case pTypeColorSwitch:
				newnValue = Color_LedOff;
				break;
			case pTypeSecurity1:
				newnValue = sStatusNormal;
				break;
			case pTypeSecurity2:
				newnValue = 0;// sStatusNormal;
				break;
			case pTypeCurtain:
				newnValue = curtain_sOpen;
				break;
			case pTypeBlinds:
				newnValue = blinds_sOpen;
				break;
			case pTypeRFY:
				newnValue = rfy_sUp;
				break;
			case pTypeThermostat2:
				newnValue = thermostat2_sOff;
				break;
			case pTypeThermostat3:
				newnValue = thermostat3_sOff;
				break;
			case pTypeThermostat4:
				newnValue = thermostat4_sOff;
				break;
			case pTypeRadiator1:
				newnValue = Radiator1_sNight;
				break;
			case pTypeGeneralSwitch:
				newnValue = gswitch_sOff;
				break;
			case pTypeHomeConfort:
				newnValue = HomeConfort_sOff;
				break;
			case pTypeFS20:
				newnValue = fs20_sOff;
				break;
			case pTypeDDxxxx:
				newnValue = DDxxxx_Up;
				break;
			default:
				continue;
			}
			safe_query(
				"UPDATE DeviceStatus SET nValue=%d, sValue='%q', LastUpdate='%q' WHERE (ID == '%q')",
				newnValue,
				"",
				sLastUpdate.c_str(),
				sd[0].c_str()
			);
			m_mainworker.sOnDeviceUpdate(std::stoi(sd[2]), std::stoll(sd[0]));
			// Feed the new state to the event system as well, so scripts and the Python
			// event module see the slave change and not only the web sockets.
			m_mainworker.m_eventsystem.ProcessDevice(std::stoi(sd[2]), std::stoull(sd[0]), (unsigned char)atoi(sd[3].c_str()), (unsigned char)oDevType, (unsigned char)atoi(sd[4].c_str()), (unsigned char)atoi(sd[5].c_str()), (unsigned char)atoi(sd[6].c_str()), newnValue, "", sLastUpdate);
		}
		// TODO: Should plugin be notified?
	}
	return devRowID;
}

uint64_t CSQLHelper::InsertDevice(const int HardwareID, const int OrgHardwareID, const char* ID, const unsigned char unit, const unsigned char devType, const unsigned char subType, const int switchType, const int nValue, const char* sValue, const std::string& devname, const unsigned char signallevel, const unsigned char batterylevel, const int used)
{
	//TODO: 'unsigned char unit' only allows 256 devices / plugin
	//DONE: return -1 as error code does not make sense for a function returning an unsigned value
	// -> better checking at receiving end needed (value becomes 0xFFFFFFFFFFFFFFFF)
	std::vector<std::vector<std::string> > result;
	uint64_t ulID = 0;
	std::string name = devname;

	if (!m_bAcceptNewHardware)
	{
		_log.Debug(DEBUG_NORM, "Device creation failed, Domoticz settings prevent accepting new devices.");
		return -1; //We do not allow new devices
	}

	if (devname.empty())
	{
		name = "Unknown";
	}

	safe_query(
		"INSERT INTO DeviceStatus (HardwareID, OrgHardwareID, DeviceID, Unit, Type, SubType, SwitchType, SignalLevel, BatteryLevel, nValue, sValue, Name, Used) "
		"VALUES (%d,%d,'%q',%d,%d,%d,%d,%d,%d,%d,'%q','%q',%d)",
		HardwareID, OrgHardwareID, ID, unit,
		devType, subType, switchType,
		signallevel, batterylevel,
		nValue, sValue, name.c_str(), used);

	//Get new ID
	result = safe_query(
		"SELECT ID FROM DeviceStatus WHERE (HardwareID=%d AND OrgHardwareID=%d AND DeviceID='%q' AND Unit=%d AND Type=%d AND SubType=%d)",
		HardwareID, OrgHardwareID, ID, unit, devType, subType);
	if (result.empty())
	{
		_log.Log(LOG_ERROR, "Serious database error, problem getting ID from DeviceStatus!");
		return -1;
	}
	ulID = std::stoull(result[0][0]);

	return ulID;
}

uint64_t CSQLHelper::GetDeviceIndex(const int HardwareID, const int OrgHardwareID, const std::string& ID, const unsigned char unit, const unsigned char devType, const unsigned char subType, std::string& devname) {
	std::vector<std::vector<std::string> > result;
	result = safe_query("SELECT ID, Name FROM DeviceStatus WHERE (HardwareID=%d AND OrgHardwareID=%d AND DeviceID='%q' AND Unit=%d AND Type=%d AND SubType=%d)", HardwareID, OrgHardwareID, ID.c_str(), unit, devType, subType);
	if (result.empty())
		return -1;
	devname = result[0].at(1);
	return std::stoull(result[0].at(0));
}

uint64_t CSQLHelper::UpdateManagedValueInt(
	const int HardwareID, const int OrgHardwareID, const char* ID, const unsigned char unit, const unsigned char devType, const unsigned char subType,
	const unsigned char signallevel, const unsigned char batterylevel, const int nValue, const char* sValue, std::string& devname,
	const bool bUseOnOffAction,
	const char* User
)
{
	uint64_t ulID = 0;
	bool bDeviceUsed = false;

	std::vector<std::vector<std::string> > result;
	result = safe_query("SELECT ID, Name, Used, SwitchType, nValue, sValue, LastUpdate, Options FROM DeviceStatus WHERE (HardwareID=%d AND OrgHardwareID=%d AND DeviceID='%q' AND Unit=%d AND Type=%d AND SubType=%d)", HardwareID, OrgHardwareID, ID, unit, devType, subType);
	if (result.empty())
	{
		//Device not found, create it
		ulID = InsertDevice(HardwareID, OrgHardwareID, ID, unit, devType, subType, 0, nValue, sValue, devname, signallevel, batterylevel);

		if (ulID == (uint64_t)-1)
		{
			return -1;
		}
	}
	else
	{
		ulID = std::stoull(result[0][0]);
		devname = result[0][1];
		bDeviceUsed = atoi(result[0][2].c_str()) != 0;
	}

	std::string sLastUpdate = TimeToString(nullptr, TF_DateTime);

	std::vector<std::string> parts;
	StringSplit(sValue, ";", parts);
	if (parts.size() == 11)
	{
		// is last part date only, or date with hour with space?
		std::vector<std::string> parts2;
		StringSplit(parts[10], " ", parts2);
		bool shortLog = false;
		if (parts2.size() > 1) {
			shortLog = true;
		}
		// second part is date only, or date with hour with space
		// In DeviceStatus table, index 0 = Usage 1,  1 = Usage 2, 2 = Delivery 1,  3 = Delivery 2, 4 = Usage current, 5 = Delivery current
		// In MultiMeter table, index 0 = Usage 1, 1 = Delivery 1, 2 = Usage current, 3 = Delivery current, 4 = Usage 2, 5 = Delivery 2
		// In MultiMeter_Calendar table, same as Multimeter table + counter1, counter2, counter3 and counter4 when shortlog is False
		UpdateCalendarMeter(HardwareID, ID, unit, devType, subType,
			shortLog,
			true,
			parts[10].c_str(),
			std::stoll(parts[0]),
			std::stoll(parts[2]),
			std::stoll(parts[4]),
			std::stoll(parts[5]),
			std::stoll(parts[1]),
			std::stoll(parts[3]),
			std::stoll(parts[6]),
			std::stoll(parts[7]),
			std::stoll(parts[8]),
			std::stoll(parts[9])
		);
		return ulID;
	}
	else if (parts.size() == 7)
	{
		// is last part date only, or date with hour with space?
		std::vector<std::string> parts2;
		StringSplit(parts[6], " ", parts2);
		bool shortLog = false;
		if (parts2.size() > 1) {
			shortLog = true;
		}
		// In DeviceStatus table, index 0 = Usage 1,  1 = Usage 2, 2 = Delivery 1,  3 = Delivery 2, 4 = Usage current, 5 = Delivery current
		// In MultiMeter table, index 0 = Usage 1, 1 = Delivery 1, 2 = Usage current, 3 = Delivery current, 4 = Usage 2, 5 = Delivery 2
		// In MultiMeter_Calendar table, same as Multimeter table + counter1, counter2, counter3 and counter4 when shortlog is False
		UpdateCalendarMeter(HardwareID, ID, unit, devType, subType,
			shortLog,
			true,
			parts[6].c_str(),
			std::stoll(parts[0]),
			std::stoll(parts[2]),
			std::stoll(parts[4]),
			std::stoll(parts[5]),
			std::stoll(parts[1]),
			std::stoll(parts[3])
		);
		return ulID;
	}
	else if (parts.size() == 3)
	{
		// is last part date only, or date with hour with space?
		std::vector<std::string> parts2;
		StringSplit(parts[2], " ", parts2);
		bool shortLog = false;
		if (parts2.size() > 1) {
			shortLog = true;
		}
		UpdateCalendarMeter(HardwareID, ID, unit, devType, subType,
			shortLog,
			false,
			parts[2].c_str(),
			std::stoll(parts[0]),
			std::stoll(parts[1])
		);
		return ulID;
	}

	safe_query("UPDATE DeviceStatus SET LastUpdate='%q', sValue='%q' WHERE (ID = %" PRIu64 ")", sLastUpdate.c_str(), sValue, ulID);

	if (bDeviceUsed)
	{
		m_mainworker.m_eventsystem.ProcessDevice(HardwareID, ulID, unit, devType, subType, signallevel, batterylevel, nValue, sValue, sLastUpdate);

		if (OrgHardwareID == 0)
		{
			//Send to connected Sharing Users
			m_mainworker.m_sharedserver.SendToAll(HardwareID, ulID, nullptr);
		}
	}

	return ulID;
}

namespace
{
	//Returns the number of digits after the decimal point in a numeric token, or 0 if it has none.
	int CountDecimals(const std::string &token)
	{
		size_t dot = token.find('.');
		if (dot == std::string::npos)
			return 0;
		int count = 0;
		for (size_t i = dot + 1; i < token.size() && (token[i] >= '0') && (token[i] <= '9'); i++)
			count++;
		return count;
	}

	//Formats value with as many decimals as originalToken had (never fewer than minDecimals), so a
	//calibrated field keeps the precision convention of whichever ingest path produced the raw value
	//(e.g. 1 decimal from RFXCom hardware, 2 decimals from the JSON API), instead of a single hardcoded
	//precision that would silently change what already-working paths store.
	std::string FormatWithMatchingPrecision(const float value, const std::string &originalToken, const int minDecimals)
	{
		int decimals = CountDecimals(originalToken);
		if (decimals < minDecimals)
			decimals = minDecimals;
		return std_format("%.*f", decimals, value);
	}
}

std::string CSQLHelper::ApplyDeviceCalibration(const unsigned char devType, const unsigned char subType, const float AddjValue, const float AddjMulti, const float AddjValue2, const float AddjMulti2, const std::string &sValue) const
{
	//Nothing configured on the Calibration tab for this device, leave the value untouched (including its
	//formatting) so uncalibrated devices are never affected by this function.
	if ((AddjValue == 0.0F) && (AddjMulti == 1.0F) && (AddjValue2 == 0.0F) && (AddjMulti2 == 1.0F))
		return sValue;

	std::vector<std::string> parts;
	StringSplit(sValue, ";", parts);

	auto joinParts = [&parts]() -> std::string {
		std::string sResult;
		for (size_t i = 0; i < parts.size(); i++)
		{
			if (i != 0)
				sResult += ";";
			sResult += parts[i];
		}
		return sResult;
	};

	switch (devType)
	{
	case pTypeTEMP:
	{
		//Single temperature value
		if (AddjValue == 0.0F)
			return sValue;
		float temp = static_cast<float>(atof(sValue.c_str())) + AddjValue;
		return FormatWithMatchingPrecision(temp, sValue, 1);
	}
	case pTypeTEMP_HUM:
	{
		//temp;humidity;humidity_status
		//sTypeTH_LC_TC (LaCrosse combined temp+hum) is built up manually in MainWorker from two
		//already calibrated sources and deliberately not touched here again, see decode_Temp/decode_Hum
		if (subType == sTypeTH_LC_TC)
			return sValue;
		if ((AddjValue == 0.0F) || (parts.size() < 3))
			return sValue;
		std::string origTemp = parts[0];
		float temp = static_cast<float>(atof(origTemp.c_str())) + AddjValue;
		parts[0] = FormatWithMatchingPrecision(temp, origTemp, 1);
		return joinParts();
	}
	case pTypeTEMP_HUM_BARO:
	{
		//temp;humidity;humidity_status;barometer;forecast
		if (parts.size() < 5)
			return sValue;
		bool bChanged = false;
		if (AddjValue != 0.0F)
		{
			std::string origTemp = parts[0];
			float temp = static_cast<float>(atof(origTemp.c_str())) + AddjValue;
			parts[0] = FormatWithMatchingPrecision(temp, origTemp, 1);
			bChanged = true;
		}
		if (AddjValue2 != 0.0F)
		{
			std::string origBaro = parts[3];
			float baro = static_cast<float>(atof(origBaro.c_str())) + AddjValue2;
			//Matches decode_TempHumBaro/MainWorker::UpdateDevice: float barometer for THBFloat, rounded int
			//otherwise. Kept explicit (rather than only relying on derived precision) so a non-float
			//barometer is always stored as a whole number even if a caller ever hands in a fractional token.
			if (subType == sTypeTHBFloat)
				parts[3] = FormatWithMatchingPrecision(baro, origBaro, 1);
			else
				parts[3] = std_format("%d", static_cast<int>(rint(baro)));
			bChanged = true;
		}
		if (!bChanged)
			return sValue;
		return joinParts();
	}
	case pTypeTEMP_BARO:
	{
		//temp;barometer;forecast;altitude
		if (parts.size() < 2)
			return sValue;
		bool bChanged = false;
		if (AddjValue != 0.0F)
		{
			std::string origTemp = parts[0];
			float temp = static_cast<float>(atof(origTemp.c_str())) + AddjValue;
			parts[0] = FormatWithMatchingPrecision(temp, origTemp, 1);
			bChanged = true;
		}
		if (AddjValue2 != 0.0F)
		{
			std::string origBaro = parts[1];
			float baro = static_cast<float>(atof(origBaro.c_str())) + AddjValue2;
			parts[1] = FormatWithMatchingPrecision(baro, origBaro, 1);
			bChanged = true;
		}
		if (!bChanged)
			return sValue;
		return joinParts();
	}
	case pTypeUV:
	{
		//UV Level;temp (temp is only meaningful for sTypeUV3, but is always present)
		if (parts.size() < 2)
			return sValue;
		bool bChanged = false;
		if (AddjMulti2 != 1.0F)
		{
			std::string origLevel = parts[0];
			float level = static_cast<float>(atof(origLevel.c_str())) * AddjMulti2;
			parts[0] = FormatWithMatchingPrecision(level, origLevel, 1);
			bChanged = true;
		}
		if ((subType == sTypeUV3) && (AddjValue != 0.0F))
		{
			std::string origTemp = parts[1];
			float temp = static_cast<float>(atof(origTemp.c_str())) + AddjValue;
			parts[1] = FormatWithMatchingPrecision(temp, origTemp, 1);
			bChanged = true;
		}
		if (!bChanged)
			return sValue;
		return joinParts();
	}
	case pTypeWEIGHT:
	{
		if (AddjValue == 0.0F)
			return sValue;
		float weight = static_cast<float>(atof(sValue.c_str())) + AddjValue;
		return FormatWithMatchingPrecision(weight, sValue, 1);
	}
	case pTypeRFXSensor:
	{
		//Only the temperature subtype was ever calibrated
		if ((subType != sTypeRFXSensorTemp) || (AddjValue == 0.0F))
			return sValue;
		float temp = static_cast<float>(atof(sValue.c_str())) + AddjValue;
		return FormatWithMatchingPrecision(temp, sValue, 1);
	}
	case pTypeGeneral:
	{
		if (subType == sTypeVoltage)
		{
			//Single voltage value, an offset to calibrate the sensor
			if (AddjValue == 0.0F)
				return sValue;
			float voltage = static_cast<float>(atof(sValue.c_str())) + AddjValue;
			return FormatWithMatchingPrecision(voltage, sValue, 2);
		}
		//pressure;forecast (used by MQTT Auto Discovery standalone pressure sensors). MQTT builds this
		//field with "%.02f", so floor the precision at 2 decimals to match.
		if ((subType != sTypeBaro) || (AddjValue2 == 0.0F) || (parts.size() < 2))
			return sValue;
		std::string origPressure = parts[0];
		float pressure = static_cast<float>(atof(origPressure.c_str())) + AddjValue2;
		parts[0] = FormatWithMatchingPrecision(pressure, origPressure, 2);
		return joinParts();
	}
	default:
		return sValue;
	}
}

std::string CSQLHelper::GetCalibratedValue(const int HardwareID, const char *ID, const unsigned char unit, const unsigned char devType, const unsigned char subType, const std::string &sValue)
{
	float AddjValue = 0.0F;
	float AddjMulti = 1.0F;
	float AddjValue2 = 0.0F;
	float AddjMulti2 = 1.0F;
	GetAddjustment(HardwareID, ID, unit, devType, subType, AddjValue, AddjMulti);
	GetAddjustment2(HardwareID, ID, unit, devType, subType, AddjValue2, AddjMulti2);
	return ApplyDeviceCalibration(devType, subType, AddjValue, AddjMulti, AddjValue2, AddjMulti2, sValue);
}

uint64_t CSQLHelper::UpdateValueInt(
        const int HardwareID, const int OrgHardwareID, const char *ID, const unsigned char unit, const unsigned char devType, const unsigned char subType,
        const unsigned char signallevel, const unsigned char batterylevel, const int nValue, const char *sValue, std::string &devname,
        const bool bUseOnOffAction,
		const char* User
)
{
	if (!m_dbase)
		return -1;

	CDomoticzHardwareBase* pHardware = m_mainworker.GetHardware(HardwareID);
	if (pHardware != nullptr)
	{
		const_cast<CDomoticzHardwareBase*>(pHardware)->SetHeartbeatReceived();
	}

	uint64_t ulID = 0;
	std::map<std::string, std::string> options;

	bool bIsManagedCounter = (devType == pTypeGeneral && subType == sTypeManagedCounter);

	std::vector<std::vector<std::string> > result;
	result = safe_query("SELECT ID, Name, Used, SwitchType, nValue, sValue, LastUpdate, Options, AddjValue, AddjMulti, AddjValue2, AddjMulti2 FROM DeviceStatus WHERE (HardwareID=%d AND OrgHardwareID=%d AND DeviceID='%q' AND Unit=%d AND Type=%d AND SubType=%d)", HardwareID, OrgHardwareID, ID, unit, devType, subType);

	if (!result.empty())
	{
		std::string sOption = result[0][7];
		options = BuildDeviceOptions(sOption);

		if (options["AddDBLogEntry"] == "true")
		{
			bIsManagedCounter = true;
		}
	}
	if (bIsManagedCounter)
		return UpdateManagedValueInt(HardwareID, OrgHardwareID, ID, unit, devType, subType, signallevel, batterylevel, nValue, sValue, devname, bUseOnOffAction, User);


	bool bDeviceUsed = false;
	bool bSameDeviceStatusValue = false;
	int nValueBeforeUpdate = -1;
	std::string sValueBeforeUpdate;
	_eSwitchType stype = STYPE_OnOff;
	std::string sValueUpdate;

	if (result.empty())
	{
		//Insert
		ulID = InsertDevice(HardwareID, OrgHardwareID, ID, unit, devType, subType, 0, nValue, sValue, devname, signallevel, batterylevel);

		if (ulID == (uint64_t)-1)
		{
			return -1;
		}

#ifdef ENABLE_PYTHON
		//TODO: Plugins should perhaps be blocked from implicitly adding a device by update? It's most likely a bug due to updating a removed device..
		if (pHardware != nullptr && pHardware->HwdType == HTYPE_PythonPlugin)
		{
			_log.Debug(DEBUG_SQL, "CSQLHelper::UpdateValueInt: Notifying plugin %u about creation of device %u", HardwareID, unit);
			Plugins::CPlugin* pPlugin = (Plugins::CPlugin*)pHardware;
			pPlugin->DeviceAdded(ID, unit);
		}
#endif
	}
	else
	{
		//Update
		ulID = std::stoull(result[0][0]);
		devname = result[0][1];
		bDeviceUsed = atoi(result[0][2].c_str()) != 0;
		stype = (_eSwitchType)atoi(result[0][3].c_str());
		nValueBeforeUpdate = atoi(result[0][4].c_str());
		sValueBeforeUpdate = result[0][5];

		//Apply the device Calibration tab (if any) to the incoming value before it is compared, stored or
		//used for notifications, so every ingest path (hardware, MQTT, Python plugins, dzVents, JSON API, ...)
		//is calibrated the same way, instead of only the paths that historically did this by hand.
		//New devices (the Insert branch above) cannot have user set calibration yet, so this only applies here.
		float calAddjValue = static_cast<float>(atof(result[0][8].c_str()));
		float calAddjMulti = static_cast<float>(atof(result[0][9].c_str()));
		float calAddjValue2 = static_cast<float>(atof(result[0][10].c_str()));
		float calAddjMulti2 = static_cast<float>(atof(result[0][11].c_str()));
		sValueUpdate = ApplyDeviceCalibration(devType, subType, calAddjValue, calAddjMulti, calAddjValue2, calAddjMulti2, sValue);
		sValue = sValueUpdate.c_str();

		std::string sLastUpdate = TimeToString(nullptr, TF_DateTime);

		//Commit: If Option 1: energy is computed as usage*time
		//Default is option 0, read from device
		if (options["EnergyMeterMode"] == "1" && devType == pTypeGeneral && subType == sTypeKwh)
		{
            double intervalSeconds;
            struct tm ntime;
			std::string sLastUpdate = result[0][6];

			time_t now = time(nullptr);
			struct tm ltime;
			localtime_r(&now, &ltime);

			time_t lutime;
			ParseSQLdatetime(lutime, ntime, sLastUpdate, ltime.tm_isdst);
			intervalSeconds = difftime(now, lutime);

            std::vector<std::string> powerAndEnergyBeforeUpdate;
			StringSplit(sValueBeforeUpdate, ";", powerAndEnergyBeforeUpdate);
			if (powerAndEnergyBeforeUpdate.size() != 2)
			{
				// Invalid or empty sValue - initialize to safe defaults so the device can recover
				_log.Log(LOG_STATUS, "Device %" PRIu64 " has invalid sValue '%s' for EnergyMeterMode=1, initializing to '0;0.0'", ulID, sValueBeforeUpdate.c_str());
				sValueBeforeUpdate = "0;0.0";
				StringSplit(sValueBeforeUpdate, ";", powerAndEnergyBeforeUpdate);
			}

			//we need to use atof here because some users seem to have a illegal sValue in the database that causes std::stof to crash
			double powerDuringInterval = atof(powerAndEnergyBeforeUpdate[0].c_str());
			double energyUpToInterval = atof(powerAndEnergyBeforeUpdate[1].c_str());
			double energyDuringInterval = powerDuringInterval * intervalSeconds / 3600;
			double energyAfterInterval = energyUpToInterval + energyDuringInterval;
			std::vector<std::string> powerAndEnergyUpdate;
			StringSplit(sValue, ";", powerAndEnergyUpdate);
			if (!powerAndEnergyUpdate.empty())
			{
				const char* powerUpdate = powerAndEnergyUpdate[0].c_str();
				sValueUpdate = std_format("%s;%.4f", powerUpdate, energyAfterInterval);
				sValue = sValueUpdate.c_str();
			}
			else
			{
				sValue = sValueBeforeUpdate.c_str();
			}
		}
		//~ use different update queries based on the device type
		if (devType == pTypeGeneral && subType == sTypeCounterIncremental)
		{
			result = safe_query(
				"UPDATE DeviceStatus SET SignalLevel=%d, BatteryLevel=%d, nValue= nValue + %d, sValue= sValue + '%q', LastUpdate='%q' "
				"WHERE (ID = %" PRIu64 ")",
				signallevel, batterylevel,
				nValue, sValue,
				sLastUpdate.c_str(),
				ulID);
		}
		else
		{
			if (
				(stype == STYPE_DoorContact)
				|| (stype == STYPE_DoorLock)
				|| (stype == STYPE_DoorLockInverted)
				|| (stype == STYPE_Contact)
				|| (stype == STYPE_SMOKEDETECTOR)
				)
			{
				//Check if we received the same state as before, if yes, don't do anything (only update)
				//This is specially handy for devices that send a keep-alive status every xx minutes
				//like professional alarm system equipment
				//.. we should make this an option of course
				bSameDeviceStatusValue = (
					(nValue == nValueBeforeUpdate) &&
					(sValue == sValueBeforeUpdate)
					);
			}

			result = safe_query(
				"UPDATE DeviceStatus SET SignalLevel=%d, BatteryLevel=%d, nValue=%d, sValue='%q', LastUpdate='%q' "
				"WHERE (ID = %" PRIu64 ")",
				signallevel, batterylevel,
				nValue, sValue,
				sLastUpdate.c_str(),
				ulID);
		}
	}

	if (bSameDeviceStatusValue)
		return ulID; //status has not changed, no need to process further

	switch (devType)
	{
	case pTypeRego6XXValue:
		if (subType != sTypeRego6XXStatus)
		{
			break;
		}
	case pTypeGeneral:
		if ((devType == pTypeGeneral) && (subType != sTypeTextStatus) && (subType != sTypeAlert))
		{
			break;
		}
	case pTypeLighting1:
	case pTypeLighting2:
	case pTypeLighting3:
	case pTypeLighting4:
	case pTypeLighting5:
	case pTypeLighting6:
	case pTypeColorSwitch:
	case pTypeSecurity1:
	case pTypeSecurity2:
	case pTypeEvohome:
	case pTypeEvohomeRelay:
	case pTypeCurtain:
	case pTypeBlinds:
	case pTypeFan:
	case pTypeRFY:
	case pTypeChime:
	case pTypeThermostat2:
	case pTypeThermostat3:
	case pTypeThermostat4:
	case pTypeRemote:
	case pTypeGeneralSwitch:
	case pTypeHomeConfort:
	case pTypeFS20:
	case pTypeRadiator1:
	case pTypeHunter:
	case pTypeDDxxxx:
	case pTypeHoneywell_AL:
		if ((devType == pTypeRadiator1) && (subType != sTypeSmartwaresSwitchRadiator))
			break;
		m_LastSwitchID = ID;
		m_LastSwitchRowID = ulID;

		//Add Lighting log (Skip duplicates)
		if (
			(nValue != nValueBeforeUpdate)
			|| (sValue != sValueBeforeUpdate)
			|| (stype == STYPE_Doorbell)
			|| (stype == STYPE_PushOn)
			|| (stype == STYPE_PushOff)
			|| (devType == pTypeSecurity1)
			)
		{
			if (m_bLogUnusedSensors || bDeviceUsed)
			{
				result = safe_query(
					"INSERT INTO LightingLog (DeviceRowID, nValue, sValue, User) "
					"VALUES ('%" PRIu64 "', '%d', '%q', '%q')",
					ulID,
					nValue, sValue,
					(User != nullptr) ? User : ""
				);
			}
		}
		if (!bDeviceUsed)
			return ulID;	//don't process further as the device is not used
		std::string lstatus;

		result = safe_query(
			"SELECT Name,SwitchType,AddjValue,StrParam1,StrParam2,Options,LastLevel FROM DeviceStatus WHERE (ID = %" PRIu64 ")",
			ulID);
		if (!result.empty())
		{
			bool bHaveGroupCmd = false;
			int maxDimLevel = 0;
			int llevel = 0;
			bool bHaveDimmer = false;
			std::vector<std::string> sd = result[0];
			std::string Name = sd[0];
			_eSwitchType switchtype = (_eSwitchType)atoi(sd[1].c_str());
			float AddjValue = static_cast<float>(atof(sd[2].c_str()));
			GetLightStatus(devType, subType, switchtype, nValue, sValue, lstatus, llevel, bHaveDimmer, maxDimLevel, bHaveGroupCmd);

			bool bIsLightSwitchOn = IsLightSwitchOn(lstatus);
			std::string slevel = sd[6];

			_eHardwareTypes HWtype = HTYPE_Domoticz; //just a value
			if (pHardware != nullptr)
				HWtype = pHardware->HwdType;

			bool bIsBlindsPercentage = (
				(switchtype == STYPE_BlindsPercentage)
				|| (switchtype == STYPE_BlindsPercentageWithStop)
				);

			if (
				((bIsLightSwitchOn) && (llevel != 0) && (llevel != 255))
				|| (bIsBlindsPercentage)
				)
			{
				//update level for device
				safe_query(
					"UPDATE DeviceStatus SET LastLevel='%d' WHERE (ID = %" PRIu64 ")",
					llevel,
					ulID);

				if (bUseOnOffAction)
					slevel = std::to_string(llevel);
			}

			if (bUseOnOffAction)
			{
				//Perform any On/Off actions
				std::string OnAction = sd[3];
				std::string OffAction = sd[4];
				std::string Options = sd[5];

				if (devType == pTypeEvohome)
				{
					bIsLightSwitchOn = true;//Force use of OnAction for all actions

				}
				else if (switchtype == STYPE_Selector) {
					bIsLightSwitchOn = (llevel > 0) ? true : false;
					OnAction = GetSelectorSwitchLevelAction(BuildDeviceOptions(Options, true), llevel);
					OffAction = GetSelectorSwitchLevelAction(BuildDeviceOptions(Options, true), 0);
				}
				if (bIsLightSwitchOn) {
					stdreplace(OnAction, "{level}", slevel);
					stdreplace(OnAction, "{status}", lstatus);
					stdreplace(OnAction, "{deviceid}", ID);
				}
				else {
					stdreplace(OffAction, "{level}", slevel);
					stdreplace(OffAction, "{status}", lstatus);
					stdreplace(OffAction, "{deviceid}", ID);
				}
				HandleOnOffAction(bIsLightSwitchOn, OnAction, OffAction);
			}

			//Check if we need to email a snapshot of a Camera
			std::string emailserver;
			int n2Value;
			if (GetPreferencesVar("EmailServer", n2Value, emailserver))
			{
				if (!emailserver.empty())
				{
					result = safe_query(
						"SELECT CameraRowID, DevSceneDelay FROM CamerasActiveDevices WHERE (DevSceneType==0) AND (DevSceneRowID==%" PRIu64 ") AND (DevSceneWhen==%d)",
						ulID,
						(bIsLightSwitchOn == true) ? 0 : 1
					);
					if (!result.empty())
					{
						for (const auto &sd : result)
						{
							std::string camidx = sd[0];
							float delay = static_cast<float>(atof(sd[1].c_str()));
							std::string subject = Name + " Status: " + lstatus;
							AddTaskItem(_tTaskItem::EmailCameraSnapshot(delay + 1, camidx, subject));
						}
					}
				}
			}

			if (m_bEnableEventSystem)
			{
				//Execute possible script
				std::string scriptname;
#ifdef WIN32
				scriptname = szUserDataFolder + "scripts\\domoticz_main.bat";
#else
				scriptname = szUserDataFolder + "scripts/domoticz_main";
#endif
				if (file_exist(scriptname.c_str()))
				{
					//Add parameters
					std::stringstream s_scriptparams;
					std::string nszUserDataFolder = szUserDataFolder;
					if (nszUserDataFolder.empty())
						nszUserDataFolder = ".";
					s_scriptparams << nszUserDataFolder << " " << HardwareID << " " << ulID << " " << (bIsLightSwitchOn ? "On" : "Off") << " \"" << lstatus << "\"" << " \"" << devname << "\"";
					//add script to background worker
					std::lock_guard<std::mutex> l(m_background_task_mutex);
					m_background_task_queue.push_back(_tTaskItem::ExecuteScript(1, scriptname, s_scriptparams.str()));
				}
			}

			//Check for notifications
			if (HWtype != HTYPE_LogitechMediaServer) // Skip notifications for LMS here; is handled by the LMS plug-in
			{
				if (switchtype == STYPE_Selector)
					m_notifications.CheckAndHandleSwitchNotification(ulID, devname, (bIsLightSwitchOn) ? NTYPE_SWITCH_ON : NTYPE_SWITCH_OFF, llevel);
				else
					m_notifications.CheckAndHandleSwitchNotification(ulID, devname, (bIsLightSwitchOn) ? NTYPE_SWITCH_ON : NTYPE_SWITCH_OFF);
			}
			if (bIsLightSwitchOn)
			{
				if ((int)AddjValue != 0) //Off Delay
				{
					bool bAdd2DelayQueue = false;
					int cmd = 0;
					if (
						(switchtype == STYPE_OnOff) ||
						(switchtype == STYPE_Motion) ||
						(switchtype == STYPE_Dimmer) ||
						(switchtype == STYPE_PushOn) ||
						(switchtype == STYPE_DoorContact) ||
						(switchtype == STYPE_DoorLock) ||
						(switchtype == STYPE_DoorLockInverted) ||
						(switchtype == STYPE_Selector)
						)
					{
						switch (devType)
						{
						case pTypeLighting1:
							cmd = light1_sOff;
							bAdd2DelayQueue = true;
							break;
						case pTypeLighting2:
							cmd = light2_sOff;
							bAdd2DelayQueue = true;
							break;
						case pTypeLighting3:
							cmd = light3_sOff;
							bAdd2DelayQueue = true;
							break;
						case pTypeLighting4:
							cmd = light2_sOff;
							bAdd2DelayQueue = true;
							break;
						case pTypeLighting5:
							cmd = light5_sOff;
							bAdd2DelayQueue = true;
							break;
						case pTypeLighting6:
							cmd = light6_sOff;
							bAdd2DelayQueue = true;
							break;
						case pTypeRemote:
							cmd = light2_sOff;
							break;
						case pTypeColorSwitch:
							cmd = Color_LedOff;
							bAdd2DelayQueue = true;
							break;
						case pTypeRFY:
							cmd = rfy_sStop;
							bAdd2DelayQueue = true;
							break;
						case pTypeRadiator1:
							cmd = Radiator1_sNight;
							bAdd2DelayQueue = true;
							break;
						case pTypeGeneralSwitch:
							cmd = gswitch_sOff;
							bAdd2DelayQueue = true;
							break;
						case pTypeHomeConfort:
							cmd = HomeConfort_sOff;
							bAdd2DelayQueue = true;
							break;
						case pTypeFS20:
							cmd = fs20_sOff;
							bAdd2DelayQueue = true;
							break;
						}
					}
					/* Smoke detectors are manually reset!
									else if (
										(devType==pTypeSecurity1)&&
										((subType==sTypeKD101)||(subType==sTypeSA30)||(subType==sTypeRM174RF))
										)
									{
										cmd=sStatusPanicOff;
										bAdd2DelayQueue=true;
									}
					*/
					if (bAdd2DelayQueue == true)
					{
						std::lock_guard<std::mutex> l(m_background_task_mutex);
						_tTaskItem tItem = _tTaskItem::SwitchLight(AddjValue, ulID, HardwareID, ID, unit, devType, subType, switchtype, signallevel, batterylevel, cmd, sValue, (User != nullptr) ? std::string(User) : "");
						//Remove all instances with this device from the queue first
						//otherwise command will be send twice, and first one will be to soon as it is currently counting
						auto itt = m_background_task_queue.begin();
						while (itt != m_background_task_queue.end())
						{
							if (
								(itt->_ItemType == TITEM_SWITCHCMD) &&
								(itt->_idx == ulID) &&
								(itt->_HardwareID == HardwareID) &&
								(itt->_nValue == cmd)
								)
							{
								itt = m_background_task_queue.erase(itt);
							}
							else
								++itt;
						}
						//finally add it to the queue
						m_background_task_queue.push_back(tItem);
					}
				}
			}
		}//end of check for notifications

		//Check Scene Status
		CheckSceneStatusWithDevice(ulID);
		break;
	}

	_log.Debug(DEBUG_SQL, "SQLH UpdateValueInt %s HwID:%d  DevID:%s Type:%d  sType:%d nValue:%d sValue:%s IDX: %" PRIu64, devname.c_str(), HardwareID, ID, devType, subType, nValue, sValue, ulID);

	if (bDeviceUsed)
	{
		m_mainworker.m_eventsystem.ProcessDevice(HardwareID, ulID, unit, devType, subType, signallevel, batterylevel, nValue, sValue, TimeToString(nullptr, TF_DateTime));

		if (OrgHardwareID == 0)
		{
			//Send to connected Sharing Users
			m_mainworker.m_sharedserver.SendToAll(HardwareID, ulID, nullptr);
		}
	}
	return ulID;
}

bool CSQLHelper::UpdateLastUpdate(const std::string& sidx)
{
	return UpdateLastUpdate(std::stoull(sidx));
}

bool CSQLHelper::UpdateLastUpdate(const int64_t idx)
{
	if (!m_dbase)
		return false;

	std::string sLastUpdate = TimeToString(nullptr, TF_DateTime);

	safe_query("UPDATE DeviceStatus SET LastUpdate='%q' WHERE (ID = %" PRIu64 ")", sLastUpdate.c_str(), idx);

	return true;
}


bool CSQLHelper::GetLastValue(const int HardwareID, const char* DeviceID, const unsigned char unit, const unsigned char devType, const unsigned char subType, int& nValue, std::string& sValue, struct tm& LastUpdateTime)
{
	bool result = false;
	std::vector<std::vector<std::string> > sqlresult;
	std::string sLastUpdate;
	//std::string sValue;
	//struct tm LastUpdateTime;
	sqlresult = safe_query(
		"SELECT nValue,sValue,LastUpdate FROM DeviceStatus WHERE (HardwareID=%d AND DeviceID='%q' AND Unit=%d AND Type=%d AND SubType=%d) order by LastUpdate desc limit 1",
		HardwareID, DeviceID, unit, devType, subType);

	if (!sqlresult.empty())
	{
		nValue = (int)atoi(sqlresult[0][0].c_str());
		sValue = sqlresult[0][1];
		sLastUpdate = sqlresult[0][2];

		time_t lutime;
		ParseSQLdatetime(lutime, LastUpdateTime, sLastUpdate);

		result = true;
	}

	return result;
}

void CSQLHelper::GetAddjustment(const int HardwareID, const char* ID, const unsigned char unit, const unsigned char devType, const unsigned char subType, float& AddjValue, float& AddjMulti)
{
	AddjValue = 0.0F;
	AddjMulti = 1.0F;
	std::vector<std::vector<std::string> > result;
	result = safe_query(
		"SELECT AddjValue,AddjMulti FROM DeviceStatus WHERE (HardwareID=%d AND DeviceID='%q' AND Unit=%d AND Type=%d AND SubType=%d)",
		HardwareID, ID, unit, devType, subType);
	if (!result.empty())
	{
		AddjValue = static_cast<float>(atof(result[0][0].c_str()));
		AddjMulti = static_cast<float>(atof(result[0][1].c_str()));
	}
}

void CSQLHelper::GetMeterType(const int HardwareID, const char* ID, const unsigned char unit, const unsigned char devType, const unsigned char subType, int& meterType)
{
	meterType = 0;
	std::vector<std::vector<std::string> > result;
	result = safe_query(
		"SELECT SwitchType FROM DeviceStatus WHERE (HardwareID=%d AND DeviceID='%q' AND Unit=%d AND Type=%d AND SubType=%d)",
		HardwareID, ID, unit, devType, subType);
	if (!result.empty())
	{
		meterType = atoi(result[0][0].c_str());
	}
}

void CSQLHelper::GetAddjustment2(const int HardwareID, const char* ID, const unsigned char unit, const unsigned char devType, const unsigned char subType, float& AddjValue, float& AddjMulti)
{
	AddjValue = 0.0F;
	AddjMulti = 1.0F;
	std::vector<std::vector<std::string> > result;
	result = safe_query(
		"SELECT AddjValue2,AddjMulti2 FROM DeviceStatus WHERE (HardwareID=%d AND DeviceID='%q' AND Unit=%d AND Type=%d AND SubType=%d)",
		HardwareID, ID, unit, devType, subType);
	if (!result.empty())
	{
		AddjValue = static_cast<float>(atof(result[0][0].c_str()));
		AddjMulti = static_cast<float>(atof(result[0][1].c_str()));
	}
}

void CSQLHelper::UpdatePreferencesVar(const std::string& Key, const std::string& sValue)
{
	UpdatePreferencesVar(Key, 0, sValue);
}
void CSQLHelper::UpdatePreferencesVar(const std::string& Key, const double Value)
{
	std::string sValue = std::to_string(Value);
	UpdatePreferencesVar(Key, 0, sValue);
}

void CSQLHelper::UpdatePreferencesVar(const std::string& Key, const int nValue)
{
	UpdatePreferencesVar(Key, nValue, "");
}

void CSQLHelper::UpdatePreferencesVar(const std::string& Key, const int nValue, const std::string& sValue)
{
	if (!m_dbase)
		return;

	std::vector<std::vector<std::string> > result;
	result = safe_query("SELECT ROWID FROM Preferences WHERE (Key='%q')",
		Key.c_str());
	if (result.empty())
	{
		//Insert
		result = safe_query("INSERT INTO Preferences (Key, nValue, sValue) VALUES ('%q', %d,'%q')",
			Key.c_str(), nValue, sValue.c_str());
	}
	else
	{
		//Update
		result = safe_query("UPDATE Preferences SET Key='%q', nValue=%d, sValue='%q' WHERE (ROWID = '%q')",
			Key.c_str(), nValue, sValue.c_str(), result[0][0].c_str());
	}
}

bool CSQLHelper::GetPreferencesVar(const std::string& Key, std::string& sValue)
{
	if (!m_dbase)
		return false;

	std::vector<std::vector<std::string> > result;
	result = safe_query("SELECT sValue FROM Preferences WHERE (Key='%q')",
		Key.c_str());
	if (result.empty())
		return false;
	std::vector<std::string> sd = result[0];
	sValue = sd[0];
	return true;
}

bool CSQLHelper::GetPreferencesVar(const std::string& Key, double& Value)
{
	std::string sValue;
	int nValue;
	Value = 0;
	bool res = GetPreferencesVar(Key, nValue, sValue);
	if (!res)
		return false;
	Value = atof(sValue.c_str());
	return true;
}
bool CSQLHelper::GetPreferencesVar(const std::string& Key, int& nValue, std::string& sValue)
{
	if (!m_dbase)
		return false;

	std::vector<std::vector<std::string> > result;
	result = safe_query("SELECT nValue, sValue FROM Preferences WHERE (Key='%q')",
		Key.c_str());
	if (result.empty())
		return false;
	std::vector<std::string> sd = result[0];
	nValue = atoi(sd[0].c_str());
	sValue = sd[1];
	return true;
}

bool CSQLHelper::GetPreferencesVar(const std::string& Key, int& nValue)
{
	std::string sValue;
	return GetPreferencesVar(Key, nValue, sValue);
}

void CSQLHelper::DeletePreferencesVar(const std::string& Key)
{
	std::string sValue;
	if (!m_dbase)
		return;

	//if found, delete
	if (GetPreferencesVar(Key, sValue) == true)
	{
		safe_query("DELETE FROM Preferences WHERE (Key='%q')", Key.c_str());
	}
}

int CSQLHelper::GetLastBackupNo(const char* Key, int& nValue)
{
	if (!m_dbase)
		return false;

	std::vector<std::vector<std::string> > result;
	result = safe_query("SELECT nValue FROM BackupLog WHERE (Key='%q')", Key);
	if (result.empty())
		return -1;
	std::vector<std::string> sd = result[0];
	nValue = atoi(sd[0].c_str());
	return nValue;
}

void CSQLHelper::SetLastBackupNo(const char* Key, const int nValue)
{
	if (!m_dbase)
		return;

	std::vector<std::vector<std::string> > result;
	result = safe_query("SELECT ROWID FROM BackupLog WHERE (Key='%q')", Key);
	if (result.empty())
	{
		//Insert
		safe_query(
			"INSERT INTO BackupLog (Key, nValue) "
			"VALUES ('%q','%d')",
			Key,
			nValue);
	}
	else
	{
		//Update
		uint64_t ID = std::stoull(result[0][0]);

		safe_query(
			"UPDATE BackupLog SET Key='%q', nValue=%d "
			"WHERE (ROWID = %" PRIu64 ")",
			Key,
			nValue,
			ID);
	}
}

void CSQLHelper::UpdateRFXCOMHardwareDetails(const int HardwareID, const int msg1, const int msg2, const int msg3, const int msg4, const int msg5, const int msg6)
{
	safe_query("UPDATE Hardware SET Mode1=%d, Mode2=%d, Mode3=%d, Mode4=%d, Mode5=%d, Mode6=%d WHERE (ID == %d)",
		msg1, msg2, msg3, msg4, msg5, msg6, HardwareID);
}

bool CSQLHelper::HasTimers(const uint64_t Idx)
{
	if (!m_dbase)
		return false;

	std::vector<std::vector<std::string> > result;

	result = safe_query("SELECT COUNT(*) FROM Timers WHERE (DeviceRowID==%" PRIu64 ") AND (TimerPlan==%d)", Idx, m_ActiveTimerPlan);
	if (!result.empty())
	{
		std::vector<std::string> sd = result[0];
		int totaltimers = atoi(sd[0].c_str());
		if (totaltimers > 0)
			return true;
	}
	result = safe_query("SELECT COUNT(*) FROM SetpointTimers WHERE (DeviceRowID==%" PRIu64 ") AND (TimerPlan==%d)", Idx, m_ActiveTimerPlan);
	if (!result.empty())
	{
		std::vector<std::string> sd = result[0];
		int totaltimers = atoi(sd[0].c_str());
		return (totaltimers > 0);
	}
	return false;
}

bool CSQLHelper::HasTimers(const std::string& Idx)
{
	uint64_t idxll = std::stoull(Idx);
	return HasTimers(idxll);
}

bool CSQLHelper::HasSceneTimers(const uint64_t Idx)
{
	if (!m_dbase)
		return false;

	std::vector<std::vector<std::string> > result;

	result = safe_query("SELECT COUNT(*) FROM SceneTimers WHERE (SceneRowID==%" PRIu64 ") AND ((TimerPlan==%d) OR (TimerPlan==9999))", Idx, m_ActiveTimerPlan);
	if (result.empty())
		return false;
	std::vector<std::string> sd = result[0];
	int totaltimers = atoi(sd[0].c_str());
	return (totaltimers > 0);
}

bool CSQLHelper::HasSceneTimers(const std::string& Idx)
{
	uint64_t idxll = std::stoull(Idx);
	return HasSceneTimers(idxll);
}

void CSQLHelper::ScheduleShortlog()
{
#ifdef _DEBUG
	//return;
#endif
	if (!m_dbase)
		return;

	try
	{
		//Force WAL flush
		sqlite3_wal_checkpoint(m_dbase, nullptr);

		UpdateTemperatureLog();
		UpdateRainLog();
		UpdateWindLog();
		UpdateUVLog();
		UpdateMeter();
		UpdateMultiMeter();
		UpdatePercentageLog();
		UpdateFanLog();
	}
	catch (boost::exception& e)
	{
		_log.Log(LOG_ERROR, "Domoticz: Error running the shortlog schedule script!");
#ifdef _DEBUG
		_log.Log(LOG_ERROR, "-----------------\n%s\n----------------", boost::diagnostic_information(e).c_str());
#else
		(void)e;
#endif
		return;
	}
}

void CSQLHelper::ScheduleDay()
{
	if (!m_dbase)
		return;

	try
	{
		//Force WAL flush
		sqlite3_wal_checkpoint(m_dbase, nullptr);

		AddCalendarTemperature();
		AddCalendarUpdateRain();
		AddCalendarUpdateUV();
		AddCalendarUpdateWind();
		AddCalendarUpdateMeter();
		AddCalendarUpdateMultiMeter();
		AddCalendarUpdatePercentage();
		AddCalendarUpdateFan();
		CleanupLightSceneLog();
	}
	catch (boost::exception& e)
	{
		_log.Log(LOG_ERROR, "Domoticz: Error running the daily schedule script!");
#ifdef _DEBUG
		_log.Log(LOG_ERROR, "-----------------\n%s\n----------------", boost::diagnostic_information(e).c_str());
#else
		(void)e;
#endif
		return;
	}
}

void CSQLHelper::UpdateTemperatureLog()
{
	time_t now = mytime(nullptr);
	if (now == 0)
		return;
	struct tm tm1;
	localtime_r(&now, &tm1);

	int SensorTimeOut = 60;
	GetPreferencesVar("SensorTimeout", SensorTimeOut);

	auto result = safe_query("SELECT ID,Type,SubType,nValue,sValue,LastUpdate FROM DeviceStatus WHERE (Type=%d OR Type=%d OR Type=%d OR Type=%d OR Type=%d OR Type=%d OR Type=%d OR Type=%d OR Type=%d OR Type=%d OR Type=%d OR Type=%d OR Type=%d OR Type=%d OR (Type=%d AND SubType=%d) OR (Type=%d AND SubType=%d) OR (Type=%d AND SubType=%d))",
		pTypeTEMP,
		pTypeHUM,
		pTypeTEMP_HUM,
		pTypeTEMP_HUM_BARO,
		pTypeTEMP_BARO,
		pTypeUV,
		pTypeWIND,
		pTypeThermostat1,
		pTypeRFXSensor,
		pTypeRego6XXTemp,
		pTypeEvohomeZone,
		pTypeEvohomeWater,
		pTypeRadiator1,
		pTypeThermostat6,
		pTypeGeneral, sTypeSystemTemp,
		pTypeSetpoint, sTypeSetpoint,
		pTypeGeneral, sTypeBaro
	);
	if (!result.empty())
	{
		for (const auto &sd : result)
		{
			uint64_t ID = std::stoull(sd[0]);
			if (!m_bLogUnusedSensors)
			{
				auto usedResult = safe_query("SELECT Used FROM DeviceStatus WHERE ID='%" PRIu64 "'", ID);
				if (!usedResult.empty() && atoi(usedResult[0][0].c_str()) == 0)
					continue;
			}
			unsigned char dType = atoi(sd[1].c_str());
			unsigned char dSubType = atoi(sd[2].c_str());
			int nValue = atoi(sd[3].c_str());
			std::string sValue = sd[4];

			if (dType != pTypeRadiator1)
			{
				//do not include sensors that have no reading within an hour (except for devices that do not provide feedback, like the smartware radiator)
				std::string sLastUpdate = sd[5];
				struct tm ntime;
				time_t checktime;
				ParseSQLdatetime(checktime, ntime, sLastUpdate, tm1.tm_isdst);

				if (difftime(now, checktime) >= SensorTimeOut * 60)
					continue;
				if (m_bShortLogAddOnlyNewValues)
				{
					if (difftime(now, checktime) > m_ShortLogInterval * 60)
						continue;
				}
			}

			std::vector<std::string> splitresults;
			StringSplit(sValue, ";", splitresults);
			if (splitresults.empty())
				continue; //impossible

			float temp = 0;
			float chill = 0;
			unsigned char humidity = 0;
			int barometer = 0;
			float dewpoint = 0;
			float setpoint = 0;

			switch (dType)
			{
			case pTypeRego6XXTemp:
			case pTypeTEMP:
			case pTypeSetpoint:
				temp = static_cast<float>(atof(splitresults[0].c_str()));
				break;
			case pTypeThermostat1:
				temp = static_cast<float>(atof(splitresults[0].c_str()));
				break;
			case pTypeRadiator1:
				temp = static_cast<float>(atof(splitresults[0].c_str()));
				break;
			case pTypeEvohomeWater:
				if (splitresults.size() >= 2)
				{
					temp = static_cast<float>(atof(splitresults[0].c_str()));
					if (splitresults[1] == "On")
						setpoint = 60;
					else if (splitresults[1] == "Off")
						setpoint = 0;
					else
						setpoint = static_cast<float>(atof(splitresults[1].c_str()));
				}
				break;
			case pTypeEvohomeZone:
				if (splitresults.size() >= 2)
				{
					temp = static_cast<float>(atof(splitresults[0].c_str()));
					setpoint = static_cast<float>(atof(splitresults[1].c_str()));
				}
				break;
			case pTypeThermostat6:
				if (splitresults.size() >= 2)
				{
					temp = static_cast<float>(atof(splitresults[0].c_str()));
					setpoint = static_cast<float>(atof(splitresults[1].c_str()));
					if (dSubType == sTypeThermostat6TempHum && splitresults.size() >= 3)
					{
						humidity = ground(atof(splitresults[2].c_str()));
						dewpoint = (float)CalculateDewPoint(temp, humidity);
					}
					else if (dSubType == sTypeThermostat6TempBaro && splitresults.size() >= 3)
					{
						barometer = int(atof(splitresults[2].c_str()) * 10.0F);
					}
					else if (dSubType == sTypeThermostat6TempHumBaro && splitresults.size() >= 5)
					{
						humidity = ground(atof(splitresults[2].c_str()));
						dewpoint = (float)CalculateDewPoint(temp, humidity);
						barometer = int(atof(splitresults[4].c_str()) * 10.0F);
					}
				}
				break;
			case pTypeHUM:
				humidity = nValue;
				break;
			case pTypeTEMP_HUM:
				if (splitresults.size() >= 2)
				{
					temp = static_cast<float>(atof(splitresults[0].c_str()));
					humidity = ground(atof(splitresults[1].c_str()));
					dewpoint = (float)CalculateDewPoint(temp, humidity);
				}
				break;
			case pTypeTEMP_HUM_BARO:
				if (splitresults.size() == 5)
				{
					temp = static_cast<float>(atof(splitresults[0].c_str()));
					humidity = ground(atof(splitresults[1].c_str()));
					if (dSubType == sTypeTHBFloat)
						barometer = int(atof(splitresults[3].c_str()) * 10.0F);
					else
						barometer = atoi(splitresults[3].c_str());
					dewpoint = (float)CalculateDewPoint(temp, humidity);
				}
				break;
			case pTypeTEMP_BARO:
				if (splitresults.size() >= 2)
				{
					temp = static_cast<float>(atof(splitresults[0].c_str()));
					barometer = int(atof(splitresults[1].c_str()) * 10.0F);
				}
				break;
			case pTypeUV:
				if (dSubType != sTypeUV3)
					continue;
				if (splitresults.size() >= 2)
				{
					temp = static_cast<float>(atof(splitresults[1].c_str()));
				}
				break;
			case pTypeWIND:
				if (dSubType == sTypeWINDNoTempNoChill)
					continue;
				if (splitresults.size() >= 6)
				{
					if (dSubType != sTypeWINDNoTemp)
					{
						temp = static_cast<float>(atof(splitresults[4].c_str()));
					}
					chill = static_cast<float>(atof(splitresults[5].c_str()));
				}
				break;
			case pTypeRFXSensor:
				if (dSubType != sTypeRFXSensorTemp)
					continue;
				temp = static_cast<float>(atof(splitresults[0].c_str()));
				break;
			case pTypeGeneral:
				if (dSubType == sTypeSystemTemp)
				{
					temp = static_cast<float>(atof(splitresults[0].c_str()));
				}
				else if (dSubType == sTypeBaro)
				{
					if (splitresults.size() != 2)
						continue;
					barometer = int(atof(splitresults[0].c_str()) * 10.0F);
				}
				break;
			}
			//insert record
			safe_query(
				"INSERT INTO Temperature (DeviceRowID, Temperature, Chill, Humidity, Barometer, DewPoint, SetPoint) "
				"VALUES ('%" PRIu64 "', '%.2f', '%.2f', '%d', '%d', '%.2f', '%.2f')",
				ID,
				temp,
				chill,
				humidity,
				barometer,
				dewpoint,
				setpoint
			);
		}
	}
}

void CSQLHelper::UpdateRainLog()
{
	time_t now = mytime(nullptr);
	if (now == 0)
		return;
	struct tm tm1;
	localtime_r(&now, &tm1);

	int SensorTimeOut = 60;
	GetPreferencesVar("SensorTimeout", SensorTimeOut);

	std::vector<std::vector<std::string> > result;
	result = safe_query("SELECT ID,Type,SubType,nValue,sValue,LastUpdate FROM DeviceStatus WHERE (Type=%d)", pTypeRAIN);
	if (!result.empty())
	{
		for (const auto &sd : result)
		{
			uint64_t ID = std::stoull(sd[0]);
			if (!m_bLogUnusedSensors)
			{
				auto usedResult = safe_query("SELECT Used FROM DeviceStatus WHERE ID='%" PRIu64 "'", ID);
				if (!usedResult.empty() && atoi(usedResult[0][0].c_str()) == 0)
					continue;
			}
			//unsigned char dType=atoi(sd[1].c_str());
			//unsigned char dSubType=atoi(sd[2].c_str());
			//int nValue=atoi(sd[3].c_str());
			std::string sValue = sd[4];

			//do not include sensors that have no reading within an hour
			std::string sLastUpdate = sd[5];
			struct tm ntime;
			time_t checktime;
			ParseSQLdatetime(checktime, ntime, sLastUpdate, tm1.tm_isdst);

			if (difftime(now, checktime) >= SensorTimeOut * 60)
				continue;
			if (m_bShortLogAddOnlyNewValues)
			{
				if (difftime(now, checktime) > m_ShortLogInterval * 60)
					continue;
			}

			std::vector<std::string> splitresults;
			StringSplit(sValue, ";", splitresults);
			if (splitresults.size() < 2)
				continue; //impossible

			int rate = atoi(splitresults[0].c_str());
			float total = static_cast<float>(atof(splitresults[1].c_str()));

			//insert record
			safe_query(
				"INSERT INTO Rain (DeviceRowID, Total, Rate) "
				"VALUES ('%" PRIu64 "', '%.2f', '%d')",
				ID,
				total,
				rate
			);
		}
	}
}

void CSQLHelper::UpdateWindLog()
{
	time_t now = mytime(nullptr);
	if (now == 0)
		return;
	struct tm tm1;
	localtime_r(&now, &tm1);

	int SensorTimeOut = 60;
	GetPreferencesVar("SensorTimeout", SensorTimeOut);

	std::vector<std::vector<std::string> > result;
	result = safe_query("SELECT ID,DeviceID, Type,SubType,nValue,sValue,LastUpdate FROM DeviceStatus WHERE (Type=%d)", pTypeWIND);
	if (!result.empty())
	{
		for (const auto &sd : result)
		{
			uint64_t ID = std::stoull(sd[0]);
			if (!m_bLogUnusedSensors)
			{
				auto usedResult = safe_query("SELECT Used FROM DeviceStatus WHERE ID='%" PRIu64 "'", ID);
				if (!usedResult.empty() && atoi(usedResult[0][0].c_str()) == 0)
					continue;
			}

			unsigned short DeviceID;
			std::stringstream s_str2(sd[1]);
			s_str2 >> DeviceID;

			//unsigned char dType=atoi(sd[2].c_str());
			//unsigned char dSubType=atoi(sd[3].c_str());
			//int nValue=atoi(sd[4].c_str());
			std::string sValue = sd[5];

			//do not include sensors that have no reading within an hour
			std::string sLastUpdate = sd[6];
			struct tm ntime;
			time_t checktime;
			ParseSQLdatetime(checktime, ntime, sLastUpdate, tm1.tm_isdst);

			if (difftime(now, checktime) >= SensorTimeOut * 60)
				continue;
			if (m_bShortLogAddOnlyNewValues)
			{
				if (difftime(now, checktime) > m_ShortLogInterval * 60)
					continue;
			}

			std::vector<std::string> splitresults;
			StringSplit(sValue, ";", splitresults);
			if (splitresults.size() < 4)
				continue; //impossible

			float direction = static_cast<float>(atof(splitresults[0].c_str()));

			int speed = atoi(splitresults[2].c_str());
			int gust = atoi(splitresults[3].c_str());

			auto ittWC = m_mainworker.m_wind_calculator.find(DeviceID);
			if (ittWC != m_mainworker.m_wind_calculator.end())
			{
				int speed_max, gust_max, speed_min, gust_min;
				ittWC->second.GetMMSpeedGust(speed_min, speed_max, gust_min, gust_max);
				if (speed_max != -1)
					speed = speed_max;
				if (gust_max != -1)
					gust = gust_max;
			}

			//insert record
			safe_query(
				"INSERT INTO Wind (DeviceRowID, Direction, Speed, Gust) "
				"VALUES ('%" PRIu64 "', '%.2f', '%d', '%d')",
				ID,
				direction,
				speed,
				gust
			);
		}
	}
}

void CSQLHelper::UpdateUVLog()
{
	time_t now = mytime(nullptr);
	if (now == 0)
		return;
	struct tm tm1;
	localtime_r(&now, &tm1);

	int SensorTimeOut = 60;
	GetPreferencesVar("SensorTimeout", SensorTimeOut);

	std::vector<std::vector<std::string> > result;
	result = safe_query("SELECT ID,Type,SubType,nValue,sValue,LastUpdate FROM DeviceStatus WHERE (Type=%d) OR (Type=%d AND SubType=%d)",
		pTypeUV,
		pTypeGeneral, sTypeUV
	);
	if (!result.empty())
	{
		for (const auto &sd : result)
		{
			uint64_t ID = std::stoull(sd[0]);
			if (!m_bLogUnusedSensors)
			{
				auto usedResult = safe_query("SELECT Used FROM DeviceStatus WHERE ID='%" PRIu64 "'", ID);
				if (!usedResult.empty() && atoi(usedResult[0][0].c_str()) == 0)
					continue;
			}
			//unsigned char dType=atoi(sd[1].c_str());
			//unsigned char dSubType=atoi(sd[2].c_str());
			//int nValue=atoi(sd[3].c_str());
			std::string sValue = sd[4];

			//do not include sensors that have no reading within an hour
			std::string sLastUpdate = sd[5];
			struct tm ntime;
			time_t checktime;
			ParseSQLdatetime(checktime, ntime, sLastUpdate, tm1.tm_isdst);

			if (difftime(now, checktime) >= SensorTimeOut * 60)
				continue;
			if (m_bShortLogAddOnlyNewValues)
			{
				if (difftime(now, checktime) > m_ShortLogInterval * 60)
					continue;
			}

			std::vector<std::string> splitresults;
			StringSplit(sValue, ";", splitresults);
			if (splitresults.empty())
				continue; //impossible

			float level = static_cast<float>(atof(splitresults[0].c_str()));

			//insert record
			safe_query(
				"INSERT INTO UV (DeviceRowID, Level) "
				"VALUES ('%" PRIu64 "', '%g')",
				ID,
				level
			);
		}
	}
}

bool CSQLHelper::UpdateCalendarMeter(
	const int HardwareID,
	const char* DeviceID,
	const unsigned char unit,
	const unsigned char devType,
	const unsigned char subType,
	const bool shortLog,
	const bool multiMeter,
	const char* date,
	int64_t value1,
	int64_t value2,
	int64_t value3,
	int64_t value4,
	int64_t value5,
	int64_t value6,
	int64_t counter1,
	int64_t counter2,
	int64_t counter3,
	int64_t counter4)
{
	std::vector<std::vector<std::string> > result;

	bool bIsManagedCounter = (devType == pTypeGeneral && subType == sTypeManagedCounter);

	value1 = (value1 < 0 && !bIsManagedCounter) ? 0 : value1;
	value2 = (value2 < 0 && !bIsManagedCounter) ? 0 : value2;
	value3 = (value3 < 0 && !bIsManagedCounter) ? 0 : value3;
	value4 = (value4 < 0 && !bIsManagedCounter) ? 0 : value4;
	value5 = (value5 < 0 && !bIsManagedCounter) ? 0 : value5;
	value6 = (value6 < 0 && !bIsManagedCounter) ? 0 : value6;
	counter1 = (counter1 < 0 && !bIsManagedCounter) ? 0 : counter1;
	counter2 = (counter2 < 0 && !bIsManagedCounter) ? 0 : counter2;
	counter3 = (counter3 < 0 && !bIsManagedCounter) ? 0 : counter3;
	counter4 = (counter4 < 0 && !bIsManagedCounter) ? 0 : counter4;

	float PriceE = m_mainworker.m_hourPriceElectricity.price;
	float PriceG = m_mainworker.m_hourPriceGas.price;

	float price = 0.0F;

	result = safe_query("SELECT ID, Name, SwitchType FROM DeviceStatus WHERE (HardwareID=%d AND DeviceID='%q' AND Unit=%d AND Type=%d AND SubType=%d)", HardwareID, DeviceID, unit, devType, subType);
	if (result.empty()) {
		return false;
	}

	std::vector<std::string> sd = result[0];
	uint64_t DeviceRowID = std::stoull(sd[0]);
	//std::string devname = sd[1];
	//_eSwitchType switchtype = (_eSwitchType)atoi(sd[2].c_str());

	if (shortLog)
	{
		if (!CheckDateTimeSQL(date)) {
			_log.Log(LOG_ERROR, "UpdateCalendarMeter(): incorrect date time format received, YYYY-MM-DD HH:mm:ss expected!");
			return false;
		}

		//insert or replace record
		if (multiMeter) {
			result = safe_query(
				"SELECT DeviceRowID FROM MultiMeter "
				"WHERE ((DeviceRowID=='%" PRIu64 "') AND (Date=='%q'))",
				DeviceRowID, date
			);
			if (result.empty())
			{
				safe_query(
					"INSERT INTO MultiMeter (DeviceRowID, Value1, Value2, Value3, Value4, Value5, Value6, Price, Date) "
					"VALUES ('%" PRIu64 "', '%" PRId64 "', '%" PRId64 "', '%" PRId64 "', '%" PRId64 "', '%" PRId64 "', '%" PRId64 "', '%.4f', '%q')",
					DeviceRowID,
					value1,
					value2,
					value3,
					value4,
					value5,
					value6,
					price,
					date
				);
			}
			else
			{
				safe_query(
					"UPDATE MultiMeter SET Value1='%" PRId64 "', Value2='%" PRId64 "', Value3='%" PRId64 "', Value4='%" PRId64 "', Value5='%" PRId64 "', Value6='%" PRId64 "', Price='%.4f' "
					"WHERE ((DeviceRowID=='%" PRIu64 "') AND (Date=='%q'))",
					value1,
					value2,
					value3,
					value4,
					value5,
					value6,
					price,
					DeviceRowID,
					date
				);
			}
		}
		else {
			result = safe_query(
				"SELECT DeviceRowID FROM Meter "
				"WHERE ((DeviceRowID=='%" PRIu64 "') AND (Date=='%q'))",
				DeviceRowID, date
			);
			if (result.empty())
			{
				safe_query(
					"INSERT INTO Meter (DeviceRowID, Value, Usage, Price, Date) "
					"VALUES ('%" PRIu64 "','%" PRId64 "','%" PRId64 "', '%.4f', '%q')",
					DeviceRowID, value1, value2, price, date
				);
			}
			else
			{
				safe_query(
					"UPDATE Meter SET DeviceRowID='%" PRIu64 "', Value='%" PRId64 "', Usage='%" PRId64 "', Price='%.4f', Date='%q' "
					"WHERE ((DeviceRowID=='%" PRIu64 "') AND (Date=='%q'))",
					DeviceRowID, value1, value2, price, date,
					DeviceRowID, date
				);
			}
		}
	}
	else
	{
		if (!CheckDateSQL(date)) {
			_log.Log(LOG_ERROR, "UpdateCalendarMeter(): incorrect date format received, YYYY-MM-DD expected!");
			return false;
		}
		if (multiMeter) {
			result = safe_query(
				"SELECT DeviceRowID FROM MultiMeter_Calendar "
				"WHERE (DeviceRowID=='%" PRIu64 "') AND (Date=='%q')",
				DeviceRowID, date
			);
			if (result.empty())
			{
				safe_query(
					"INSERT INTO MultiMeter_Calendar (DeviceRowID, Value1, Value2, Value3, Value4, Value5, Value6, Counter1, Counter2, Counter3, Counter4, Price, Date) "
					"VALUES ('%" PRIu64 "', '%" PRId64 "', '%" PRId64 "', '%" PRId64 "', '%" PRId64 "', '%" PRId64 "', '%" PRId64 "', '%" PRId64 "', '%" PRId64 "', '%" PRId64 "', '%" PRId64 "', '%.4f', '%q')",
					DeviceRowID,
					value1,
					value2,
					value3,
					value4,
					value5,
					value6,
					counter1,
					counter2,
					counter3,
					counter4,
					price,
					date
				);
			}
			else
			{
				safe_query(
					"UPDATE MultiMeter_Calendar SET Value1='%" PRId64 "', Value2='%" PRId64 "', Value3='%" PRId64 "', Value4='%" PRId64 "', Value5='%" PRId64 "', Value6='%" PRId64 "' , Counter1='%" PRId64 "' , Counter2='%" PRId64 "' , Counter3='%" PRId64 "' , Counter4='%" PRId64 "', Price='%.4f' "
					"WHERE ((DeviceRowID=='%" PRIu64 "') AND (Date=='%q'))",
					value1,
					value2,
					value3,
					value4,
					value5,
					value6,
					counter1,
					counter2,
					counter3,
					counter4,
					price,
					DeviceRowID,
					date
				);
			}
		}
		else {
			result = safe_query(
				"SELECT DeviceRowID FROM Meter_Calendar "
				"WHERE (DeviceRowID=='%" PRIu64 "') AND (Date=='%q')",
				DeviceRowID, date
			);
			if (result.empty())
			{
				safe_query(
					"INSERT INTO Meter_Calendar (DeviceRowID, Counter, Value, Price, Date) "
					"VALUES ('%" PRIu64 "', '%" PRId64 "', '%" PRId64 "', '%.4f', '%q')",
					DeviceRowID, value1, value2, price, date
				);
			}
			else
			{
				safe_query(
					"UPDATE Meter_Calendar SET DeviceRowID='%" PRIu64 "', Counter='%" PRId64 "', Value='%" PRId64 "', Price='%.4f', Date='%q' "
					"WHERE (DeviceRowID=='%" PRIu64 "') AND (Date=='%q')",
					DeviceRowID, value1, value2, price, date,
					DeviceRowID, date
				);
			}
		}
	}
	return true;
}

void CSQLHelper::UpdateMeter()
{
	float EnergyDivider = 1000.0F;
	float GasDivider = 100.0F;
	float WaterDivider = 100.0F;
	float musage = 0;
	int tValue;
	if (GetPreferencesVar("MeterDividerEnergy", tValue))
	{
		EnergyDivider = float(tValue);
	}
	if (GetPreferencesVar("MeterDividerGas", tValue))
	{
		GasDivider = float(tValue);
	}
	if (GetPreferencesVar("MeterDividerWater", tValue))
	{
		WaterDivider = float(tValue);
	}

	time_t now = mytime(nullptr);
	if (now == 0)
		return;
	struct tm tm1;
	localtime_r(&now, &tm1);

	char szDateStart[40], szDateEnd[40];
	sprintf(szDateStart, "%04d-%02d-%02d", tm1.tm_year + 1900, tm1.tm_mon + 1, tm1.tm_mday);
	strcpy(szDateEnd, szDateStart);
	strcat(szDateEnd, " 23:59:59");

	int SensorTimeOut = 60;
	GetPreferencesVar("SensorTimeout", SensorTimeOut);

	std::vector<std::vector<std::string> > result;
	std::vector<std::vector<std::string> > result2;

	float PriceE = m_mainworker.m_hourPriceElectricity.price;
	float PriceG = m_mainworker.m_hourPriceGas.price;

	float price = 0.0F;

	result = safe_query(
		"SELECT ID,Name,HardwareID,DeviceID,Unit,Type,SubType,nValue,sValue,LastUpdate,Options,SwitchType,AddjValue2 FROM DeviceStatus WHERE ("
		"Type=%d OR " //pTypeRFXMeter
		"Type=%d OR " //pTypeP1Gas
		"Type=%d OR " //pTypeYouLess
		"Type=%d OR " //pTypeENERGY
		"Type=%d OR " //pTypePOWER
		"Type=%d OR " //pTypeAirQuality
		"Type=%d OR " //pTypeUsage
		"Type=%d OR " //pTypeLux
		"Type=%d OR " //pTypeWEIGHT
		"(Type=%d AND SubType=%d) OR " //pTypeRego6XXValue,sTypeRego6XXCounter
		"(Type=%d AND SubType=%d) OR " //pTypeGeneral,sTypeVisibility
		"(Type=%d AND SubType=%d) OR " //pTypeGeneral,sTypeSolarRadiation
		"(Type=%d AND SubType=%d) OR " //pTypeGeneral,sTypeSoilMoisture
		"(Type=%d AND SubType=%d) OR " //pTypeGeneral,sTypeLeafWetness
		"(Type=%d AND SubType=%d) OR " //pTypeRFXSensor,sTypeRFXSensorAD
		"(Type=%d AND SubType=%d) OR" //pTypeRFXSensor,sTypeRFXSensorVolt
		"(Type=%d AND SubType=%d) OR"  //pTypeGeneral,sTypeVoltage
		"(Type=%d AND SubType=%d) OR"  //pTypeGeneral,sTypeCurrent
		"(Type=%d AND SubType=%d) OR"  //pTypeGeneral,sTypeSoundLevel
		"(Type=%d AND SubType=%d) OR " //pTypeGeneral,sTypeDistance
		"(Type=%d AND SubType=%d) OR " //pTypeGeneral,sTypePressure
		"(Type=%d AND SubType=%d) OR " //pTypeGeneral,sTypeCounterIncremental
		"(Type=%d AND SubType=%d)"	 //pTypeGeneral,sTypeKwh
		")",
		pTypeRFXMeter,
		pTypeP1Gas,
		pTypeYouLess,
		pTypeENERGY,
		pTypePOWER,
		pTypeAirQuality,
		pTypeUsage,
		pTypeLux,
		pTypeWEIGHT,
		pTypeRego6XXValue, sTypeRego6XXCounter,
		pTypeGeneral, sTypeVisibility,
		pTypeGeneral, sTypeSolarRadiation,
		pTypeGeneral, sTypeSoilMoisture,
		pTypeGeneral, sTypeLeafWetness,
		pTypeRFXSensor, sTypeRFXSensorAD,
		pTypeRFXSensor, sTypeRFXSensorVolt,
		pTypeGeneral, sTypeVoltage,
		pTypeGeneral, sTypeCurrent,
		pTypeGeneral, sTypeSoundLevel,
		pTypeGeneral, sTypeDistance,
		pTypeGeneral, sTypePressure,
		pTypeGeneral, sTypeCounterIncremental,
		pTypeGeneral, sTypeKwh
	);
	if (!result.empty())
	{
		for (const auto &sd : result)
		{
			char szTmp[200];

			std::string sOptions = sd[10];
			std::map<std::string, std::string> options = BuildDeviceOptions(sOptions);
			// We don't want to update meter if externally managed
			if (options["DisableLogAutoUpdate"] == "true")
			{
				continue;
			}

			uint64_t ID = std::stoull(sd[0]);
			if (!m_bLogUnusedSensors)
			{
				auto usedResult = safe_query("SELECT Used FROM DeviceStatus WHERE ID='%" PRIu64 "'", ID);
				if (!usedResult.empty() && atoi(usedResult[0][0].c_str()) == 0)
					continue;
			}
			std::string devname = sd[1];
			int hardwareID = atoi(sd[2].c_str());
			std::string DeviceID = sd[3];
			unsigned char Unit = atoi(sd[4].c_str());

			unsigned char dType = atoi(sd[5].c_str());
			unsigned char dSubType = atoi(sd[6].c_str());
			int nValue = atoi(sd[7].c_str());
			std::string sValue = sd[8];
			std::string sLastUpdate = sd[9];


			float divider = 1.0F;

			float tGasDivider = GasDivider;

			_eMeterType metertype = (_eMeterType)atoi(sd[11].c_str());
			float addjvalue2 = static_cast<float>(atof(sd[12].c_str()));

			if (dType == pTypeP1Power)
			{
				metertype = MTYPE_ENERGY;
			}
			else if (dType == pTypeP1Gas)
			{
				metertype = MTYPE_GAS;
				tGasDivider = 1000.0F;
			}
			else if ((dType == pTypeRego6XXValue) && (dSubType == sTypeRego6XXCounter))
			{
				metertype = MTYPE_COUNTER;
			}

			switch (metertype)
			{
			case MTYPE_ENERGY:
			case MTYPE_ENERGY_GENERATED:
				divider = EnergyDivider;
				price = PriceE;
				break;
			case MTYPE_GAS:
				divider = tGasDivider;
				price = PriceG;
				break;
			case MTYPE_WATER:
				divider = WaterDivider;
				price = m_mainworker.m_hourPriceWater.price;
				break;
			case MTYPE_COUNTER:
				divider = addjvalue2;
				break;
			default:
				divider = addjvalue2;
				break;
			}

			std::string sUsage = "0";

			//do not include sensors that have no reading within an hour
			struct tm ntime;
			time_t checktime;
			ParseSQLdatetime(checktime, ntime, sLastUpdate, tm1.tm_isdst);

			//Check for timeout, if timeout then don't add value
			if (dType != pTypeP1Gas)
			{
				if (difftime(now, checktime) >= SensorTimeOut * 60)
					continue;
				if (m_bShortLogAddOnlyNewValues)
				{
					if (difftime(now, checktime) > m_ShortLogInterval * 60)
						continue;
				}
			}
			else
			{
				//(Some) P1 Gas meter transmits results every 1 a 2 hours
				if (difftime(now, checktime) >= 3 * 3600)
					continue;
				price = PriceG;
			}

			if (dType == pTypeYouLess)
			{
				std::vector<std::string> splitresults;
				StringSplit(sValue, ";", splitresults);
				if (splitresults.size() < 2)
					continue;
				sValue = splitresults[0];
				sUsage = splitresults[1];
				price = PriceE;
			}
			else if (dType == pTypeENERGY)
			{
				std::vector<std::string> splitresults;
				StringSplit(sValue, ";", splitresults);
				if (splitresults.size() < 2)
					continue;
				sUsage = splitresults[0];
				double fValue = atof(splitresults[1].c_str()) * 100;
				sprintf(szTmp, "%.0f", fValue);
				sValue = szTmp;
				price = PriceE;
			}
			else if (dType == pTypePOWER)
			{
				std::vector<std::string> splitresults;
				StringSplit(sValue, ";", splitresults);
				if (splitresults.size() < 2)
					continue;
				sUsage = splitresults[0];
				double fValue = atof(splitresults[1].c_str()) * 100;
				sprintf(szTmp, "%.0f", fValue);
				sValue = szTmp;
				price = PriceE;
			}
			else if (dType == pTypeAirQuality)
			{
				sprintf(szTmp, "%d", nValue);
				sValue = szTmp;
				m_notifications.CheckAndHandleNotification(ID, hardwareID, DeviceID, devname, Unit, dType, dSubType, (int)nValue);
			}
			else if ((dType == pTypeGeneral) && ((dSubType == sTypeSoilMoisture) || (dSubType == sTypeLeafWetness)))
			{
				sprintf(szTmp, "%d", nValue);
				sValue = szTmp;
			}
			else if ((dType == pTypeGeneral) && (dSubType == sTypeVisibility))
			{
				double fValue = atof(sValue.c_str()) * 10.0F;
				sprintf(szTmp, "%.0f", fValue);
				sValue = szTmp;
			}
			else if ((dType == pTypeGeneral) && (dSubType == sTypeDistance))
			{
				double fValue = atof(sValue.c_str()) * 10.0F;
				sprintf(szTmp, "%.0f", fValue);
				sValue = szTmp;
			}
			else if ((dType == pTypeGeneral) && (dSubType == sTypeSolarRadiation))
			{
				double fValue = atof(sValue.c_str()) * 10.0F;
				sprintf(szTmp, "%.0f", fValue);
				sValue = szTmp;
			}
			else if ((dType == pTypeGeneral) && (dSubType == sTypeSoundLevel))
			{
				double fValue = atof(sValue.c_str()) * 10.0F;
				sprintf(szTmp, "%.0f", fValue);
				sValue = szTmp;
			}
			else if ((dType == pTypeGeneral) && (dSubType == sTypeKwh))
			{
				std::vector<std::string> splitresults;
				StringSplit(sValue, ";", splitresults);
				if (splitresults.size() < 2)
					continue;

				double fValue = atof(splitresults[0].c_str()) * 10.0F;
				sprintf(szTmp, "%.0f", fValue);
				sUsage = szTmp;

				fValue = atof(splitresults[1].c_str());
				sprintf(szTmp, "%.0f", fValue);
				sValue = szTmp;
				price = PriceE;
			}
			else if (dType == pTypeLux)
			{
				double fValue = atof(sValue.c_str());
				sprintf(szTmp, "%.0f", fValue);
				sValue = szTmp;
			}
			else if (dType == pTypeWEIGHT)
			{
				double fValue = atof(sValue.c_str()) * 10.0F;
				sprintf(szTmp, "%.0f", fValue);
				sValue = szTmp;
			}
			else if (dType == pTypeRFXSensor)
			{
				double fValue = atof(sValue.c_str());
				sprintf(szTmp, "%.0f", fValue);
				sValue = szTmp;
			}
			else if ((dType == pTypeGeneral) && (dSubType == sTypeCounterIncremental))
			{
				double fValue = atof(sValue.c_str());
				sprintf(szTmp, "%.0f", fValue);
				sValue = szTmp;
			}
			else if ((dType == pTypeGeneral) && (dSubType == sTypeVoltage))
			{
				double fValue = atof(sValue.c_str()) * 1000.0F;
				sprintf(szTmp, "%.0f", fValue);
				sValue = szTmp;
			}
			else if ((dType == pTypeGeneral) && (dSubType == sTypeCurrent))
			{
				double fValue = atof(sValue.c_str()) * 1000.0F;
				sprintf(szTmp, "%.0f", fValue);
				sValue = szTmp;
				price = PriceE;
			}
			else if ((dType == pTypeGeneral) && (dSubType == sTypePressure))
			{
				double fValue = atof(sValue.c_str()) * 10.0F;
				sprintf(szTmp, "%.0f", fValue);
				sValue = szTmp;
			}
			else if (dType == pTypeUsage)
			{
				double fValue = atof(sValue.c_str()) * 10.0F;
				sprintf(szTmp, "%.0f", fValue);
				sValue = szTmp;
				price = PriceE;
			}

			int64_t MeterValue = 0;
			int64_t MeterUsage = 0;

			try
			{
				if (!sUsage.empty())
					MeterUsage = std::stoll(sUsage);
				if (!sValue.empty())
					MeterValue = std::stoll(sValue);
			}
			catch (const std::exception&)
			{
				_log.Log(LOG_ERROR, "UpdateMeter: Error converting sValue/sUsage! (IDX: %s, sValue: '%s', sUsage: '%s', dType: %d, sType: %d)", sd[0].c_str(), sValue.c_str(), sUsage.c_str(), dType, dSubType);
				continue;
			}

			//insert record
			safe_query(
				"INSERT INTO Meter (DeviceRowID, Value, [Usage], Price) "
				"VALUES ('%" PRIu64 "', '%" PRId64 "', '%" PRId64 "', '%.4f')",
				ID,
				MeterValue,
				MeterUsage,
				price
			);

			if (
				(dType != pTypeAirQuality) &&
				(dType != pTypeRFXSensor) &&
				(!((dType == pTypeGeneral) && (dSubType == sTypeVisibility))) &&
				(!((dType == pTypeGeneral) && (dSubType == sTypeDistance))) &&
				(!((dType == pTypeGeneral) && (dSubType == sTypeSolarRadiation))) &&
				(!((dType == pTypeGeneral) && (dSubType == sTypeSoilMoisture))) &&
				(!((dType == pTypeGeneral) && (dSubType == sTypeLeafWetness))) &&
				(!((dType == pTypeGeneral) && (dSubType == sTypeVoltage))) &&
				(!((dType == pTypeGeneral) && (dSubType == sTypeCurrent))) &&
				(!((dType == pTypeGeneral) && (dSubType == sTypePressure))) &&
				(!((dType == pTypeGeneral) && (dSubType == sTypeSoundLevel))) &&
				(dType != pTypeLux) &&
				(dType != pTypeWEIGHT) &&
				(dType != pTypeUsage)
				)
			{
				if (CalcMeterPrice(ID, divider, szDateStart, szDateEnd, price))
				{
					m_actual_prices[ID] = price;
				}
			}
		}
	}
}

void CSQLHelper::UpdateMultiMeter()
{
	float EnergyDivider = 1000.0F;
	int tValue;
	if (GetPreferencesVar("MeterDividerEnergy", tValue))
	{
		EnergyDivider = float(tValue);
	}

	time_t now = mytime(nullptr);
	if (now == 0)
		return;
	struct tm tm1;
	localtime_r(&now, &tm1);

	char szDateStart[40], szDateEnd[40];
	sprintf(szDateStart, "%04d-%02d-%02d", tm1.tm_year + 1900, tm1.tm_mon + 1, tm1.tm_mday);
	strcpy(szDateEnd, szDateStart);
	strcat(szDateEnd, " 23:59:59");

	int SensorTimeOut = 60;
	GetPreferencesVar("SensorTimeout", SensorTimeOut);

	float PriceE = m_mainworker.m_hourPriceElectricity.price;
	float PriceG = m_mainworker.m_hourPriceGas.price;

	float price = 0.0F;

	std::vector<std::vector<std::string> > result;
	result = safe_query("SELECT ID,Type,SubType,nValue,sValue,LastUpdate,Options,SwitchType,AddjValue2 FROM DeviceStatus WHERE (Type=%d OR Type=%d OR Type=%d)",
		pTypeP1Power,
		pTypeCURRENT,
		pTypeCURRENTENERGY
	);
	if (!result.empty())
	{
		for (const auto &sd : result)
		{
			std::string sOptions = sd[6];
			std::map<std::string, std::string> options = BuildDeviceOptions(sOptions);
			// We don't want to update meter if externally managed
			if (options["DisableLogAutoUpdate"] == "true")
			{
				continue;
			}

			uint64_t ID = std::stoull(sd[0]);
			if (!m_bLogUnusedSensors)
			{
				auto usedResult = safe_query("SELECT Used FROM DeviceStatus WHERE ID='%" PRIu64 "'", ID);
				if (!usedResult.empty() && atoi(usedResult[0][0].c_str()) == 0)
					continue;
			}
			unsigned char dType = atoi(sd[1].c_str());
			unsigned char dSubType = atoi(sd[2].c_str());
			//int nValue=atoi(sd[3].c_str());
			std::string sValue = sd[4];

			//do not include sensors that have no reading within an hour
			std::string sLastUpdate = sd[5];
			struct tm ntime;
			time_t checktime;
			ParseSQLdatetime(checktime, ntime, sLastUpdate, tm1.tm_isdst);

			if (difftime(now, checktime) >= SensorTimeOut * 60)
				continue;
			if (m_bShortLogAddOnlyNewValues)
			{
				if (difftime(now, checktime) > m_ShortLogInterval * 60)
					continue;
			}

			std::vector<std::string> splitresults;
			StringSplit(sValue, ";", splitresults);

			int64_t value1 = 0;
			int64_t value2 = 0;
			int64_t value3 = 0;
			int64_t value4 = 0;
			int64_t value5 = 0;
			int64_t value6 = 0;

			if (dType == pTypeP1Power)
			{
				if (splitresults.size() != 6)
					continue; //impossible

				int64_t powerusage1 = 0;
				int64_t powerusage2 = 0;
				int64_t powerdeliv1 = 0;
				int64_t powerdeliv2 = 0;
				int64_t usagecurrent = 0;
				int64_t delivcurrent = 0;

				try
				{
					powerusage1 = std::stoull(splitresults[0]);
					powerusage2 = std::stoull(splitresults[1]);
					powerdeliv1 = std::stoull(splitresults[2]);
					powerdeliv2 = std::stoull(splitresults[3]);
					usagecurrent = std::stoull(splitresults[4]);
					delivcurrent = std::stoull(splitresults[5]);
				}
				catch (const std::exception &)
				{
					_log.Log(LOG_ERROR, "UpdateMultiMeter: Error converting sValue values! (IDX: %s, sValue: '%s', dType: %d, sType: %d)", sd[0].c_str(), sValue.c_str(), dType, dSubType);
					continue;
				}

				value1 = powerusage1;
				value2 = powerdeliv1;
				value5 = powerusage2;
				value6 = powerdeliv2;
				value3 = usagecurrent;
				value4 = delivcurrent;
				price = PriceE;
			}
			else if ((dType == pTypeCURRENT) && (dSubType == sTypeELEC1))
			{
				if (splitresults.size() != 3)
					continue; //impossible

				double val1, val2, val3;
				try
				{
					val1 = std::stod(splitresults[0]);
					val2 = std::stod(splitresults[1]);
					val3 = std::stod(splitresults[2]);
				}
				catch (const std::exception &)
				{
					_log.Log(LOG_ERROR, "UpdateMultiMeter: Error converting sValue values! (IDX: %s, sValue: '%s', dType: %d, sType: %d)", sd[0].c_str(), sValue.c_str(), dType, dSubType);
					continue;
				}

				value1 = std::llround(val1 * 10.0);
				value2 = std::llround(val2 * 10.0);
				value3 = std::llround(val3 * 10.0);
				price = PriceE;
			}
			else if ((dType == pTypeCURRENTENERGY) && (dSubType == sTypeELEC4))
			{
				if (splitresults.size() != 4)
					continue; //impossible

				double val1, val2, val3, val4;
				try
				{
					val1 = std::stod(splitresults[0]);
					val2 = std::stod(splitresults[1]);
					val3 = std::stod(splitresults[2]);
					val4 = std::stod(splitresults[3]);
				}
				catch (const std::exception &)
				{
					_log.Log(LOG_ERROR, "UpdateMultiMeter: Error converting sValue values! (IDX: %s, sValue: '%s', dType: %d, sType: %d)", sd[0].c_str(), sValue.c_str(), dType, dSubType);
					continue;
				}

				value1 = std::llround(val1 * 10.0);
				value2 = std::llround(val2 * 10.0);
				value3 = std::llround(val3 * 10.0);
				value4 = std::llround(val4 * 1000.0);
				price = PriceE;
			}
			else
				continue;//don't know you (yet)

			//insert record
			safe_query(
				"INSERT INTO MultiMeter (DeviceRowID, Value1, Value2, Value3, Value4, Value5, Value6, Price) "
				"VALUES ('%" PRIu64 "', '%" PRId64 "', '%" PRId64 "', '%" PRId64 "', '%" PRId64 "', '%" PRId64 "', '%" PRId64 "', '%.4f')",
				ID,
				value1,
				value2,
				value3,
				value4,
				value5,
				value6,
				price
			);

			if (dType == pTypeP1Power)
			{
				float price;
				if (CalcMultiMeterPrice(ID, EnergyDivider, szDateStart, szDateEnd, price))
				{
					m_actual_prices[ID] = price;
				}
			}
		}
	}
}

void CSQLHelper::UpdatePercentageLog()
{
	time_t now = mytime(nullptr);
	if (now == 0)
		return;
	struct tm tm1;
	localtime_r(&now, &tm1);

	int SensorTimeOut = 60;
	GetPreferencesVar("SensorTimeout", SensorTimeOut);

	std::vector<std::vector<std::string> > result;
	result = safe_query("SELECT ID,Type,SubType,nValue,sValue,LastUpdate FROM DeviceStatus WHERE (Type=%d AND SubType=%d) OR (Type=%d AND SubType=%d) OR (Type=%d AND SubType=%d)",
		pTypeGeneral, sTypePercentage,
		pTypeGeneral, sTypeWaterflow,
		pTypeGeneral, sTypeCustom
	);
	if (!result.empty())
	{
		for (const auto &sd : result)
		{
			uint64_t ID = std::stoull(sd[0]);
			if (!m_bLogUnusedSensors)
			{
				auto usedResult = safe_query("SELECT Used FROM DeviceStatus WHERE ID='%" PRIu64 "'", ID);
				if (!usedResult.empty() && atoi(usedResult[0][0].c_str()) == 0)
					continue;
			}

			//unsigned char dType=atoi(sd[1].c_str());
			//unsigned char dSubType=atoi(sd[2].c_str());
			//int nValue=atoi(sd[3].c_str());
			std::string sValue = sd[4];

			//do not include sensors that have no reading within an hour
			std::string sLastUpdate = sd[5];
			struct tm ntime;
			time_t checktime;
			ParseSQLdatetime(checktime, ntime, sLastUpdate, tm1.tm_isdst);

			if (difftime(now, checktime) >= SensorTimeOut * 60)
				continue;
			if (m_bShortLogAddOnlyNewValues)
			{
				if (difftime(now, checktime) > m_ShortLogInterval * 60)
					continue;
			}

			std::vector<std::string> splitresults;
			StringSplit(sValue, ";", splitresults);
			if (splitresults.empty())
				continue; //impossible

			float percentage = static_cast<float>(atof(sValue.c_str()));

			//insert record
			safe_query(
				"INSERT INTO Percentage (DeviceRowID, Percentage) "
				"VALUES ('%" PRIu64 "', '%g')",
				ID,
				percentage
			);
		}
	}
}

void CSQLHelper::UpdateFanLog()
{
	time_t now = mytime(nullptr);
	if (now == 0)
		return;
	struct tm tm1;
	localtime_r(&now, &tm1);

	int SensorTimeOut = 60;
	GetPreferencesVar("SensorTimeout", SensorTimeOut);

	std::vector<std::vector<std::string> > result;
	result = safe_query("SELECT ID,Type,SubType,nValue,sValue,LastUpdate FROM DeviceStatus WHERE (Type=%d AND SubType=%d)",
		pTypeGeneral, sTypeFan
	);
	if (!result.empty())
	{
		for (const auto &sd : result)
		{
			uint64_t ID = std::stoull(sd[0]);
			if (!m_bLogUnusedSensors)
			{
				auto usedResult = safe_query("SELECT Used FROM DeviceStatus WHERE ID='%" PRIu64 "'", ID);
				if (!usedResult.empty() && atoi(usedResult[0][0].c_str()) == 0)
					continue;
			}

			//unsigned char dType=atoi(sd[1].c_str());
			//unsigned char dSubType=atoi(sd[2].c_str());
			//int nValue=atoi(sd[3].c_str());
			std::string sValue = sd[4];

			//do not include sensors that have no reading within an hour
			std::string sLastUpdate = sd[5];
			struct tm ntime;
			time_t checktime;
			ParseSQLdatetime(checktime, ntime, sLastUpdate, tm1.tm_isdst);

			if (difftime(now, checktime) >= SensorTimeOut * 60)
				continue;
			if (m_bShortLogAddOnlyNewValues)
			{
				if (difftime(now, checktime) > m_ShortLogInterval * 60)
					continue;
			}

			std::vector<std::string> splitresults;
			StringSplit(sValue, ";", splitresults);
			if (splitresults.empty())
				continue; //impossible

			int speed = (int)atoi(sValue.c_str());

			//insert record
			safe_query(
				"INSERT INTO Fan (DeviceRowID, Speed) "
				"VALUES ('%" PRIu64 "', '%d')",
				ID,
				speed
			);
		}
	}
}

bool CSQLHelper::CalendarEntryExists(const char *szTable, const uint64_t DeviceRowID, const char *szDate)
{
	std::vector<std::vector<std::string>> result = safe_query("SELECT 1 FROM %s WHERE (DeviceRowID==%" PRIu64 ") AND (Date=='%q') LIMIT 1", szTable, DeviceRowID, szDate);
	return !result.empty();
}

void CSQLHelper::AddCalendarTemperature()
{
	std::string usedFilter = m_bLogUnusedSensors ? "" : " AND DeviceRowID IN (SELECT ID FROM DeviceStatus WHERE Used=1)";
	//Get All temperature devices in the Temperature Table
	std::vector<std::vector<std::string> > resultdevices;
	resultdevices = safe_query("SELECT DISTINCT(DeviceRowID) FROM Temperature WHERE 1=1%s ORDER BY DeviceRowID", usedFilter.c_str());
	if (resultdevices.empty())
		return; //nothing to do

	char szDateStart[40];
	char szDateEnd[40];

	time_t now = mytime(nullptr);
	struct tm ltime;
	localtime_r(&now, &ltime);
	sprintf(szDateEnd, "%04d-%02d-%02d", ltime.tm_year + 1900, ltime.tm_mon + 1, ltime.tm_mday);

	time_t yesterday;
	struct tm tm2;
	getNoon(yesterday, tm2, ltime.tm_year + 1900, ltime.tm_mon + 1, ltime.tm_mday - 1); // we only want the date
	sprintf(szDateStart, "%04d-%02d-%02d", tm2.tm_year + 1900, tm2.tm_mon + 1, tm2.tm_mday);

	std::vector<std::vector<std::string> > result;

	for (const auto &sddev : resultdevices)
	{
		uint64_t ID = std::stoull(sddev[0]);

		if (CalendarEntryExists("Temperature_Calendar", ID, szDateStart))
			continue; //already have an entry for this day (e.g. the daily schedule ran twice around midnight)

		result = safe_query("SELECT MIN(Temperature), MAX(Temperature), AVG(Temperature), MIN(Chill), MAX(Chill), AVG(Humidity), AVG(Barometer), MIN(DewPoint), MIN(SetPoint), MAX(SetPoint), AVG(SetPoint) FROM Temperature WHERE (DeviceRowID='%" PRIu64 "' AND Date>='%q' AND Date<='%q 00:00:00')",
			ID,
			szDateStart,
			szDateEnd
		);
		if (!result.empty())
		{
			std::vector<std::string> sd = result[0];

			float temp_min = static_cast<float>(atof(sd[0].c_str()));
			float temp_max = static_cast<float>(atof(sd[1].c_str()));
			float temp_avg = static_cast<float>(atof(sd[2].c_str()));
			float chill_min = static_cast<float>(atof(sd[3].c_str()));
			float chill_max = static_cast<float>(atof(sd[4].c_str()));
			int humidity = atoi(sd[5].c_str());
			int barometer = atoi(sd[6].c_str());
			float dewpoint = static_cast<float>(atof(sd[7].c_str()));
			float setpoint_min = static_cast<float>(atof(sd[8].c_str()));
			float setpoint_max = static_cast<float>(atof(sd[9].c_str()));
			float setpoint_avg = static_cast<float>(atof(sd[10].c_str()));
			result = safe_query(
				"INSERT INTO Temperature_Calendar (DeviceRowID, Temp_Min, Temp_Max, Temp_Avg, Chill_Min, Chill_Max, Humidity, Barometer, DewPoint, SetPoint_Min, SetPoint_Max, SetPoint_Avg, Date) "
				"VALUES ('%" PRIu64 "', '%.2f', '%.2f', '%.2f', '%.2f', '%.2f', '%d', '%d', '%.2f', '%.2f', '%.2f', '%.2f', '%q')",
				ID,
				temp_min,
				temp_max,
				temp_avg,
				chill_min,
				chill_max,
				humidity,
				barometer,
				dewpoint,
				setpoint_min,
				setpoint_max,
				setpoint_avg,
				szDateStart
			);
		}
	}
}

void CSQLHelper::AddCalendarUpdateRain()
{
	std::string usedFilter = m_bLogUnusedSensors ? "" : " AND DeviceRowID IN (SELECT ID FROM DeviceStatus WHERE Used=1)";
	//Get All Rain devices
	std::vector<std::vector<std::string> > resultdevices;
	resultdevices = safe_query("SELECT DISTINCT(DeviceRowID) FROM Rain WHERE 1=1%s ORDER BY DeviceRowID", usedFilter.c_str());
	if (resultdevices.empty())
		return; //nothing to do

	char szDateStart[40];
	char szDateEnd[40];

	time_t now = mytime(nullptr);
	struct tm ltime;
	localtime_r(&now, &ltime);
	sprintf(szDateEnd, "%04d-%02d-%02d", ltime.tm_year + 1900, ltime.tm_mon + 1, ltime.tm_mday);

	time_t yesterday;
	struct tm tm2;
	getNoon(yesterday, tm2, ltime.tm_year + 1900, ltime.tm_mon + 1, ltime.tm_mday - 1); // we only want the date
	sprintf(szDateStart, "%04d-%02d-%02d", tm2.tm_year + 1900, tm2.tm_mon + 1, tm2.tm_mday);

	std::vector<std::vector<std::string> > result;

	for (const auto &sddev : resultdevices)
	{
		uint64_t ID = std::stoull(sddev[0]);

		if (CalendarEntryExists("Rain_Calendar", ID, szDateStart))
			continue; //already have an entry for this day (e.g. the daily schedule ran twice around midnight)

		//Get Device Information
		result = safe_query("SELECT SubType FROM DeviceStatus WHERE (ID='%" PRIu64 "')", ID);
		if (result.empty())
			continue;
		std::vector<std::string> sd = result[0];

		unsigned char subType = atoi(sd[0].c_str());

		// Use Date < '%q' (not Date <= '%q 00:00:00') to exclude the midnight record
		// which belongs to today's cumulative counter, not yesterday's rainfall total
		if (subType == sTypeRAINWU || subType == sTypeRAINByRate)
		{
			result = safe_query("SELECT Total, Total, Rate FROM Rain WHERE (DeviceRowID='%" PRIu64 "' AND Date>='%q' AND Date<'%q') ORDER BY ROWID DESC LIMIT 1",
				ID,
				szDateStart,
				szDateEnd
			);
		}
		else
		{
			result = safe_query("SELECT MIN(Total), MAX(Total), MAX(Rate) FROM Rain WHERE (DeviceRowID='%" PRIu64 "' AND Date>='%q' AND Date<'%q')",
				ID,
				szDateStart,
				szDateEnd
			);
		}

		if (!result.empty())
		{
			std::vector<std::string> sd = result[0];

			float total_min = static_cast<float>(atof(sd[0].c_str()));
			float total_max = static_cast<float>(atof(sd[1].c_str()));
			int rate = atoi(sd[2].c_str());

			float total_real = 0;
			if (subType == sTypeRAINWU || subType == sTypeRAINByRate)
			{
				total_real = total_max;
			}
			else
			{
				total_real = std::max(0.0F, total_max - total_min);
			}

			if (total_real < 1000)
			{
				result = safe_query(
					"INSERT INTO Rain_Calendar (DeviceRowID, Total, Rate, Date) "
					"VALUES ('%" PRIu64 "', '%.2f', '%d', '%q')",
					ID,
					total_real,
					rate,
					szDateStart
				);
			}
		}
	}
}

void CSQLHelper::AddCalendarUpdateMeter()
{
	std::string usedFilter = m_bLogUnusedSensors ? "" : " AND DeviceRowID IN (SELECT ID FROM DeviceStatus WHERE Used=1)";
	float EnergyDivider = 1000.0F;
	float GasDivider = 100.0F;
	float WaterDivider = 100.0F;
	float musage = 0;
	int tValue;
	if (GetPreferencesVar("MeterDividerEnergy", tValue))
	{
		EnergyDivider = float(tValue);
	}
	if (GetPreferencesVar("MeterDividerGas", tValue))
	{
		GasDivider = float(tValue);
	}
	if (GetPreferencesVar("MeterDividerWater", tValue))
	{
		WaterDivider = float(tValue);
	}

	//Get All Meter devices
	std::vector<std::vector<std::string> > resultdevices;
	resultdevices = safe_query("SELECT DISTINCT(DeviceRowID) FROM Meter WHERE 1=1%s ORDER BY DeviceRowID", usedFilter.c_str());
	if (resultdevices.empty())
		return; //nothing to do

	char szDateStart[40];
	char szDateEnd[40];

	time_t now = mytime(nullptr);
	struct tm ltime;
	localtime_r(&now, &ltime);
	sprintf(szDateEnd, "%04d-%02d-%02d", ltime.tm_year + 1900, ltime.tm_mon + 1, ltime.tm_mday);

	time_t yesterday;
	struct tm tm2;
	getNoon(yesterday, tm2, ltime.tm_year + 1900, ltime.tm_mon + 1, ltime.tm_mday - 1); // we only want the date
	sprintf(szDateStart, "%04d-%02d-%02d", tm2.tm_year + 1900, tm2.tm_mon + 1, tm2.tm_mday);

	std::vector<std::vector<std::string> > result;

	for (const auto &sddev : resultdevices)
	{
		float price = 0.0F;

		uint64_t ID = std::stoull(sddev[0]);

		if (CalendarEntryExists("Meter_Calendar", ID, szDateStart) || CalendarEntryExists("MultiMeter_Calendar", ID, szDateStart))
			continue; //already have an entry for this day (e.g. the daily schedule ran twice around midnight)

		//Get Device Information
		result = safe_query("SELECT Name, HardwareID, DeviceID, Unit, Type, SubType, SwitchType, Options, AddjValue2 FROM DeviceStatus WHERE (ID='%" PRIu64 "')", ID);
		if (result.empty())
			continue;
		std::vector<std::string> sd = result[0];

		std::string devname = sd[0];
		//int hardwareID= atoi(sd[1].c_str());
		//std::string DeviceID=sd[2];
		//unsigned char Unit = atoi(sd[3].c_str());
		unsigned char devType = atoi(sd[4].c_str());
		unsigned char subType = atoi(sd[5].c_str());
		_eMeterType metertype = (_eMeterType)atoi(sd[6].c_str());
		std::string sOptions = sd[7];
		std::map<std::string, std::string> options = BuildDeviceOptions(sOptions);
		float addjvalue2 = static_cast<float>(atof(sd[8].c_str()));

		if (addjvalue2 == 0)
			addjvalue2 = 1;

		bool bIsManagedCounter = (devType == pTypeGeneral && subType == sTypeManagedCounter);

		// We don't want to update meter if externally managed
		if (
			(bIsManagedCounter)
			|| (options["DisableLogAutoUpdate"] == "true")
			)
		{
			continue;
		}

		float divider = 1.0F;

		float tGasDivider = GasDivider;

		if (devType == pTypeP1Power)
		{
			metertype = MTYPE_ENERGY;
		}
		else if (devType == pTypeP1Gas)
		{
			metertype = MTYPE_GAS;
			tGasDivider = 1000.0F;
		}
		else if ((devType == pTypeRego6XXValue) && (subType == sTypeRego6XXCounter))
		{
			metertype = MTYPE_COUNTER;
		}

		switch (metertype)
		{
		case MTYPE_ENERGY:
		case MTYPE_ENERGY_GENERATED:
			divider = EnergyDivider;
			break;
		case MTYPE_GAS:
			divider = tGasDivider;
			break;
		case MTYPE_WATER:
			divider = WaterDivider;
			break;
		case MTYPE_COUNTER:
			divider = addjvalue2;
			break;
		default:
			divider = addjvalue2;
			break;
		}

		result = safe_query("SELECT MIN(Value), MAX(Value), AVG(Value) FROM Meter WHERE (DeviceRowID='%" PRIu64 "' AND Date>='%q' AND Date<='%q 00:00:00')",
			ID,
			szDateStart,
			szDateEnd
		);

		if (!result.empty())
		{
			std::vector<std::string> sd = result[0];

			double total_min = (double)atof(sd[0].c_str());
			double total_max = (double)atof(sd[1].c_str());
			double avg_value = (double)atof(sd[2].c_str());

			// if kwh counter => total_min = first value of the day, and total_max = last value of the day
			// because last value can be lower than first value when consumed energy is negative (e.g. photovoltaic produces more than building usage)
			if (((devType == pTypeGeneral) && ((subType == sTypeKwh) || (subType == sTypeCounterIncremental))) || ((devType == pTypeRFXMeter) && (subType == sTypeRFXMeterCount)))
			{
				result = safe_query("SELECT Value FROM Meter WHERE (DeviceRowID='%" PRIu64 "' AND Date>='%q' AND Date<='%q 00:00:00') ORDER BY Date ASC LIMIT 1",
						ID, szDateStart, szDateEnd );
				if (!result.empty())
				{
					std::vector<std::string> sd = result[0];
					total_min = (double)atof(sd[0].c_str());
					total_max = total_min;
				}
				result = safe_query("SELECT Value FROM Meter WHERE (DeviceRowID='%" PRIu64 "' AND Date>='%q' AND Date<='%q 00:00:00') ORDER BY Date DESC LIMIT 1",
						ID, szDateStart, szDateEnd );
				if (!result.empty())
				{
					std::vector<std::string> sd = result[0];
					total_max = (double)atof(sd[0].c_str());
				}
			}

			if (
				(devType != pTypeAirQuality) &&
				(devType != pTypeRFXSensor) &&
				(!((devType == pTypeGeneral) && (subType == sTypeVisibility))) &&
				(!((devType == pTypeGeneral) && (subType == sTypeDistance))) &&
				(!((devType == pTypeGeneral) && (subType == sTypeSolarRadiation))) &&
				(!((devType == pTypeGeneral) && (subType == sTypeSoilMoisture))) &&
				(!((devType == pTypeGeneral) && (subType == sTypeLeafWetness))) &&
				(!((devType == pTypeGeneral) && (subType == sTypeVoltage))) &&
				(!((devType == pTypeGeneral) && (subType == sTypeCurrent))) &&
				(!((devType == pTypeGeneral) && (subType == sTypePressure))) &&
				(!((devType == pTypeGeneral) && (subType == sTypeSoundLevel))) &&
				(devType != pTypeLux) &&
				(devType != pTypeWEIGHT) &&
				(devType != pTypeUsage)
				)
			{
				double total_real = total_max - total_min;
				double counter = total_max;

				price = 0;
				CalcMeterPrice(ID, divider, szDateStart, szDateEnd, price);
				if (price != 0.0f && total_real > 0)
				{
					// Spike protection: discard price if the implied tariff exceeds a plausible
					// rate. The 3/unit cap is calibrated for energy (kWh) and is meaningless for
					// gas, water or generic counters, whose tariff per unit is routinely higher,
					// so it is applied to energy meters only (it was zeroing valid non-energy
					// prices, #7005). The independent P1/MultiMeter spike check is energy-scoped too.
					if ((metertype == MTYPE_ENERGY) || (metertype == MTYPE_ENERGY_GENERATED))
					{
						constexpr float max_unit_price = 3.0f;
						if (std::abs(price) > (static_cast<float>(total_real) / divider) * max_unit_price)
							price = 0;
					}
				}
				else if (total_real <= 0)
					price = 0;
				
				result = safe_query(
					"INSERT INTO Meter_Calendar (DeviceRowID, Value, Counter, Price, Date) "
					"VALUES ('%" PRIu64 "', '%.2f', '%.2f', '%.4f', '%q')",
					ID,
					total_real,
					counter,
					price,
					szDateStart
				);

				//Check for Notification
				musage = 0;
				switch (metertype)
				{
				case MTYPE_ENERGY:
				case MTYPE_ENERGY_GENERATED:
					musage = float(total_real) / EnergyDivider;
					if (musage != 0)
						m_notifications.CheckAndHandleNotification(ID, devname, devType, subType, NTYPE_TODAYENERGY, musage);
					break;
				case MTYPE_GAS:
					musage = float(total_real) / tGasDivider;
					if (musage != 0)
						m_notifications.CheckAndHandleNotification(ID, devname, devType, subType, NTYPE_TODAYGAS, musage);
					break;
				case MTYPE_WATER:
					musage = float(total_real) / WaterDivider;
					if (musage != 0)
						m_notifications.CheckAndHandleNotification(ID, devname, devType, subType, NTYPE_TODAYGAS, musage);
					break;
				case MTYPE_COUNTER:
					musage = float(total_real);
					if (musage != 0)
						m_notifications.CheckAndHandleNotification(ID, devname, devType, subType, NTYPE_TODAYCOUNTER, musage);
					break;
				default:
					//Unhandled
					musage = 0;
					break;
				}
			}
			else
			{
				//AirQuality/Usage Meter/Moisture/RFXSensor/Voltage/Lux/SoundLevel insert into MultiMeter_Calendar table
				result = safe_query("INSERT INTO MultiMeter_Calendar (DeviceRowID, Value1,Value2,Value3,Value4,Value5,Value6, Price, Date) "
						    "VALUES ('%" PRIu64 "', '%.2f','%.2f','%.2f','%.2f','%.2f','%.2f', '%.4f', '%q')",
						    ID, total_min, total_max, avg_value, 0.0F, 0.0F, 0.0F, price, szDateStart);
			}
			//Insert the last (max) counter value into the meter table to get the "today" value correct.
			if (
				(devType == pTypeRFXMeter)
				|| (devType == pTypeP1Gas)
				|| (devType == pTypeYouLess)
				|| (devType == pTypeENERGY)
				|| (devType == pTypePOWER)
				|| ((devType == pTypeRego6XXValue) && (subType == sTypeRego6XXCounter))
				|| ((devType == pTypeGeneral) && (subType == sTypeCounterIncremental))
				|| ((devType == pTypeGeneral) && (subType == sTypeKwh))
				)
			{
				result = safe_query("SELECT Value, Usage, Price FROM Meter WHERE (DeviceRowID='%" PRIu64 "') ORDER BY ROWID DESC LIMIT 1", ID);
				if (!result.empty())
				{
					std::vector<std::string> sd = result[0];
					result = safe_query(
						"INSERT INTO Meter (DeviceRowID, Value, Usage, Price) "
						"VALUES ('%" PRIu64 "', '%q', '%q', '%q')",
						ID,
						sd[0].c_str(),
						sd[1].c_str(),
						sd[2].c_str()
						);
					//also send this to Influx as this can be used as start counter of today()
					m_influxpush.DoInfluxPush(ID, true);
				}
			}
		}
	}
}


void CSQLHelper::AddCalendarUpdateMultiMeter()
{
	std::string usedFilter = m_bLogUnusedSensors ? "" : " AND DeviceRowID IN (SELECT ID FROM DeviceStatus WHERE Used=1)";
	float EnergyDivider = 1000.0F;
	int tValue;
	if (GetPreferencesVar("MeterDividerEnergy", tValue))
	{
		EnergyDivider = float(tValue);
	}

	//Get All meter devices
	std::vector<std::vector<std::string> > resultdevices;
	resultdevices = safe_query("SELECT DISTINCT(DeviceRowID) FROM MultiMeter WHERE 1=1%s ORDER BY DeviceRowID", usedFilter.c_str());
	if (resultdevices.empty())
		return; //nothing to do

	char szDateStart[40];
	char szDateEnd[40];

	time_t now = mytime(nullptr);
	struct tm ltime;
	localtime_r(&now, &ltime);
	sprintf(szDateEnd, "%04d-%02d-%02d", ltime.tm_year + 1900, ltime.tm_mon + 1, ltime.tm_mday);

	time_t yesterday;
	struct tm tm2;
	getNoon(yesterday, tm2, ltime.tm_year + 1900, ltime.tm_mon + 1, ltime.tm_mday - 1); // we only want the date
	sprintf(szDateStart, "%04d-%02d-%02d", tm2.tm_year + 1900, tm2.tm_mon + 1, tm2.tm_mday);

	std::vector<std::vector<std::string> > result;

	for (const auto &sddev : resultdevices)
	{
		uint64_t ID = std::stoull(sddev[0]);

		if (CalendarEntryExists("MultiMeter_Calendar", ID, szDateStart))
			continue; //already have an entry for this day (e.g. the daily schedule ran twice around midnight)

		//Get Device Information
		result = safe_query("SELECT Name, HardwareID, DeviceID, Unit, Type, SubType, SwitchType, Options FROM DeviceStatus WHERE (ID='%" PRIu64 "')", ID);
		if (result.empty())
			continue;
		std::vector<std::string> sd = result[0];

		std::string devname = sd[0];
		//int hardwareID= atoi(sd[1].c_str());
		//std::string DeviceID=sd[2];
		//unsigned char Unit = atoi(sd[3].c_str());
		unsigned char devType = atoi(sd[4].c_str());
		unsigned char subType = atoi(sd[5].c_str());
		//_eMeterType metertype=(_eMeterType)atoi(sd[6].c_str());

		std::string sOptions = sd[7];
		std::map<std::string, std::string> options = BuildDeviceOptions(sOptions);

		bool bIsManagedCounter = (devType == pTypeGeneral && subType == sTypeManagedCounter);
		// We don't want to update meter if externally managed
		if (
			(bIsManagedCounter)
			|| (options["DisableLogAutoUpdate"] == "true")
			)
		{
			continue;
		}

		result = safe_query(
			"SELECT MIN(Value1), MAX(Value1), MIN(Value2), MAX(Value2), MIN(Value3), MAX(Value3), MIN(Value4), MAX(Value4), MIN(Value5), MAX(Value5), MIN(Value6), MAX(Value6) FROM MultiMeter WHERE (DeviceRowID='%" PRIu64 "' AND Date>='%q' AND Date<='%q 00:00:00')",
			ID,
			szDateStart,
			szDateEnd
		);
		if (!result.empty())
		{
			float price = 0.0F;

			std::vector<std::string> sd = result[0];

			float total_real[6];
			float counter1 = 0;
			float counter2 = 0;
			float counter3 = 0;
			float counter4 = 0;

			if (devType == pTypeP1Power)
			{
				for (int ii = 0; ii < 6; ii++)
				{
					float total_min = static_cast<float>(atof(sd[(ii * 2) + 0].c_str()));
					float total_max = static_cast<float>(atof(sd[(ii * 2) + 1].c_str()));
					total_real[ii] = total_max - total_min;
				}
				counter1 = static_cast<float>(atof(sd[1].c_str()));
				counter2 = static_cast<float>(atof(sd[3].c_str()));
				counter3 = static_cast<float>(atof(sd[9].c_str()));
				counter4 = static_cast<float>(atof(sd[11].c_str()));

				//counters are values 1(u1), 5(u2), 2(d1), 6(d2)
				price = 0;
				CalcMultiMeterPrice(ID, EnergyDivider, szDateStart, szDateEnd, price);
				if (price != 0.0f)
				{
					// Spike protection: discard price if implied tariff exceeds max plausible rate
					float gross_energy = (total_real[0] + total_real[1] + total_real[4] + total_real[5]) / EnergyDivider;
					constexpr float max_unit_price = 3.0f;  
					if (gross_energy <= 0 || std::abs(price) > gross_energy * max_unit_price)
						price = 0;
				}
			}
			else
			{
				for (int ii = 0; ii < 6; ii++)
				{
					float fvalue = static_cast<float>(atof(sd[ii].c_str()));
					total_real[ii] = fvalue;
				}
			}

			result = safe_query(
				"INSERT INTO MultiMeter_Calendar (DeviceRowID, Value1, Value2, Value3, Value4, Value5, Value6, Counter1, Counter2, Counter3, Counter4, Price, Date) "
				"VALUES ('%" PRIu64 "', '%.2f', '%.2f', '%.2f', '%.2f', '%.2f', '%.2f', '%.2f', '%.2f', '%.2f', '%.2f', '%.4f', '%q')",
				ID,
				total_real[0],
				total_real[1],
				total_real[2],
				total_real[3],
				total_real[4],
				total_real[5],
				counter1,
				counter2,
				counter3,
				counter4,
				price,
				szDateStart
			);

			//Check for Notification
			if (devType == pTypeP1Power)
			{
				float musage = (total_real[0] + total_real[4]) / EnergyDivider;
				m_notifications.CheckAndHandleNotification(ID, devname, devType, subType, NTYPE_TODAYENERGY, musage);
			}
		}
	}
}

void CSQLHelper::AddCalendarUpdateWind()
{
	std::string usedFilter = m_bLogUnusedSensors ? "" : " AND DeviceRowID IN (SELECT ID FROM DeviceStatus WHERE Used=1)";
	//Get All Wind devices
	std::vector<std::vector<std::string> > resultdevices;
	resultdevices = safe_query("SELECT DISTINCT(DeviceRowID) FROM Wind WHERE 1=1%s ORDER BY DeviceRowID", usedFilter.c_str());
	if (resultdevices.empty())
		return; //nothing to do

	char szDateStart[40];
	char szDateEnd[40];

	time_t now = mytime(nullptr);
	struct tm ltime;
	localtime_r(&now, &ltime);
	sprintf(szDateEnd, "%04d-%02d-%02d", ltime.tm_year + 1900, ltime.tm_mon + 1, ltime.tm_mday);

	time_t yesterday;
	struct tm tm2;
	getNoon(yesterday, tm2, ltime.tm_year + 1900, ltime.tm_mon + 1, ltime.tm_mday - 1); // we only want the date
	sprintf(szDateStart, "%04d-%02d-%02d", tm2.tm_year + 1900, tm2.tm_mon + 1, tm2.tm_mday);

	std::vector<std::vector<std::string> > result;

	for (const auto &sddev : resultdevices)
	{
		uint64_t ID = std::stoull(sddev[0]);

		if (CalendarEntryExists("Wind_Calendar", ID, szDateStart))
			continue; //already have an entry for this day (e.g. the daily schedule ran twice around midnight)

		result = safe_query("SELECT AVG(Direction), MIN(Speed), MAX(Speed), MIN(Gust), MAX(Gust) FROM Wind WHERE (DeviceRowID='%" PRIu64 "' AND Date>='%q' AND Date<='%q 00:00:00')",
			ID,
			szDateStart,
			szDateEnd
		);
		if (!result.empty())
		{
			std::vector<std::string> sd = result[0];

			float Direction = static_cast<float>(atof(sd[0].c_str()));
			int speed_min = atoi(sd[1].c_str());
			int speed_max = atoi(sd[2].c_str());
			int gust_min = atoi(sd[3].c_str());
			int gust_max = atoi(sd[4].c_str());

			result = safe_query(
				"INSERT INTO Wind_Calendar (DeviceRowID, Direction, Speed_Min, Speed_Max, Gust_Min, Gust_Max, Date) "
				"VALUES ('%" PRIu64 "', '%.2f', '%d', '%d', '%d', '%d', '%q')",
				ID,
				Direction,
				speed_min,
				speed_max,
				gust_min,
				gust_max,
				szDateStart
			);
		}
	}
}

void CSQLHelper::AddCalendarUpdateUV()
{
	std::string usedFilter = m_bLogUnusedSensors ? "" : " AND DeviceRowID IN (SELECT ID FROM DeviceStatus WHERE Used=1)";
	//Get All UV devices
	std::vector<std::vector<std::string> > resultdevices;
	resultdevices = safe_query("SELECT DISTINCT(DeviceRowID) FROM UV WHERE 1=1%s ORDER BY DeviceRowID", usedFilter.c_str());
	if (resultdevices.empty())
		return; //nothing to do

	char szDateStart[40];
	char szDateEnd[40];

	time_t now = mytime(nullptr);
	struct tm ltime;
	localtime_r(&now, &ltime);
	sprintf(szDateEnd, "%04d-%02d-%02d", ltime.tm_year + 1900, ltime.tm_mon + 1, ltime.tm_mday);

	time_t yesterday;
	struct tm tm2;
	getNoon(yesterday, tm2, ltime.tm_year + 1900, ltime.tm_mon + 1, ltime.tm_mday - 1); // we only want the date
	sprintf(szDateStart, "%04d-%02d-%02d", tm2.tm_year + 1900, tm2.tm_mon + 1, tm2.tm_mday);

	std::vector<std::vector<std::string> > result;

	for (const auto &sddev : resultdevices)
	{
		uint64_t ID = std::stoull(sddev[0]);

		if (CalendarEntryExists("UV_Calendar", ID, szDateStart))
			continue; //already have an entry for this day (e.g. the daily schedule ran twice around midnight)

		result = safe_query("SELECT MAX(Level) FROM UV WHERE (DeviceRowID='%" PRIu64 "' AND Date>='%q' AND Date<='%q 00:00:00')",
			ID,
			szDateStart,
			szDateEnd
		);
		if (!result.empty())
		{
			std::vector<std::string> sd = result[0];

			float level = static_cast<float>(atof(sd[0].c_str()));

			result = safe_query(
				"INSERT INTO UV_Calendar (DeviceRowID, Level, Date) "
				"VALUES ('%" PRIu64 "', '%g', '%q')",
				ID,
				level,
				szDateStart
			);
		}
	}
}

void CSQLHelper::AddCalendarUpdatePercentage()
{
	std::string usedFilter = m_bLogUnusedSensors ? "" : " AND DeviceRowID IN (SELECT ID FROM DeviceStatus WHERE Used=1)";
	//Get All Percentage devices in the Percentage Table
	std::vector<std::vector<std::string> > resultdevices;
	resultdevices = safe_query("SELECT DISTINCT(DeviceRowID) FROM Percentage WHERE 1=1%s ORDER BY DeviceRowID", usedFilter.c_str());
	if (resultdevices.empty())
		return; //nothing to do

	char szDateStart[40];
	char szDateEnd[40];

	time_t now = mytime(nullptr);
	struct tm ltime;
	localtime_r(&now, &ltime);
	sprintf(szDateEnd, "%04d-%02d-%02d", ltime.tm_year + 1900, ltime.tm_mon + 1, ltime.tm_mday);

	time_t yesterday;
	struct tm tm2;
	getNoon(yesterday, tm2, ltime.tm_year + 1900, ltime.tm_mon + 1, ltime.tm_mday - 1); // we only want the date
	sprintf(szDateStart, "%04d-%02d-%02d", tm2.tm_year + 1900, tm2.tm_mon + 1, tm2.tm_mday);

	std::vector<std::vector<std::string> > result;

	for (const auto &sddev : resultdevices)
	{
		uint64_t ID = std::stoull(sddev[0]);

		if (CalendarEntryExists("Percentage_Calendar", ID, szDateStart))
			continue; //already have an entry for this day (e.g. the daily schedule ran twice around midnight)

		result = safe_query("SELECT MIN(Percentage), MAX(Percentage), AVG(Percentage) FROM Percentage WHERE (DeviceRowID='%" PRIu64 "' AND Date>='%q' AND Date<='%q 00:00:00')",
			ID,
			szDateStart,
			szDateEnd
		);
		if (!result.empty())
		{
			std::vector<std::string> sd = result[0];

			float percentage_min = static_cast<float>(atof(sd[0].c_str()));
			float percentage_max = static_cast<float>(atof(sd[1].c_str()));
			float percentage_avg = static_cast<float>(atof(sd[2].c_str()));
			result = safe_query(
				"INSERT INTO Percentage_Calendar (DeviceRowID, Percentage_Min, Percentage_Max, Percentage_Avg, Date) "
				"VALUES ('%" PRIu64 "', '%g', '%g', '%g','%q')",
				ID,
				percentage_min,
				percentage_max,
				percentage_avg,
				szDateStart
			);
		}
	}
}

void CSQLHelper::AddCalendarUpdateFan()
{
	std::string usedFilter = m_bLogUnusedSensors ? "" : " AND DeviceRowID IN (SELECT ID FROM DeviceStatus WHERE Used=1)";
	//Get All FAN devices in the Fan Table
	std::vector<std::vector<std::string> > resultdevices;
	resultdevices = safe_query("SELECT DISTINCT(DeviceRowID) FROM Fan WHERE 1=1%s ORDER BY DeviceRowID", usedFilter.c_str());
	if (resultdevices.empty())
		return; //nothing to do

	char szDateStart[40];
	char szDateEnd[40];

	time_t now = mytime(nullptr);
	struct tm ltime;
	localtime_r(&now, &ltime);
	sprintf(szDateEnd, "%04d-%02d-%02d", ltime.tm_year + 1900, ltime.tm_mon + 1, ltime.tm_mday);

	time_t yesterday;
	struct tm tm2;
	getNoon(yesterday, tm2, ltime.tm_year + 1900, ltime.tm_mon + 1, ltime.tm_mday - 1); // we only want the date
	sprintf(szDateStart, "%04d-%02d-%02d", tm2.tm_year + 1900, tm2.tm_mon + 1, tm2.tm_mday);

	std::vector<std::vector<std::string> > result;

	for (const auto &sddev : resultdevices)
	{
		uint64_t ID = std::stoull(sddev[0]);

		if (CalendarEntryExists("Fan_Calendar", ID, szDateStart))
			continue; //already have an entry for this day (e.g. the daily schedule ran twice around midnight)

		result = safe_query("SELECT MIN(Speed), MAX(Speed), AVG(Speed) FROM Fan WHERE (DeviceRowID='%" PRIu64 "' AND Date>='%q' AND Date<='%q 00:00:00')",
			ID,
			szDateStart,
			szDateEnd
		);
		if (!result.empty())
		{
			std::vector<std::string> sd = result[0];

			int speed_min = (int)atoi(sd[0].c_str());
			int speed_max = (int)atoi(sd[1].c_str());
			int speed_avg = (int)atoi(sd[2].c_str());
			result = safe_query(
				"INSERT INTO Fan_Calendar (DeviceRowID, Speed_Min, Speed_Max, Speed_Avg, Date) "
				"VALUES ('%" PRIu64 "', '%d', '%d', '%d','%q')",
				ID,
				speed_min,
				speed_max,
				speed_avg,
				szDateStart
			);
		}
	}
}

void CSQLHelper::CleanupShortLog()
{
	int n5MinuteHistoryDays = 1;
	if (GetPreferencesVar("5MinuteHistoryDays", n5MinuteHistoryDays))
	{
		// If the history days is zero then all data in the short logs is deleted!
		if (n5MinuteHistoryDays == 0)
		{
			_log.Log(LOG_ERROR, "CleanupShortLog(): MinuteHistoryDays is zero!");
			return;
		}
#if 0
		char szDateStr[40];
		time_t clear_time = mytime(NULL) - (n5MinuteHistoryDays * 24 * 3600);
		struct tm ltime;
		localtime_r(&clear_time, &ltime);
		sprintf(szDateStr, "%04d-%02d-%02d %02d:%02d:%02d", ltime.tm_year + 1900, ltime.tm_mon + 1, ltime.tm_mday, ltime.tm_hour, ltime.tm_min, ltime.tm_sec);
		_log.Log(LOG_STATUS, "Cleaning up shortlog older than %s", szDateStr);
#endif

		char szQuery[250];
		std::string szQueryFilter = "strftime('%s',datetime('now','localtime')) - strftime('%s',Date) > (SELECT p.nValue * 86400 From Preferences AS p WHERE p.Key='5MinuteHistoryDays')";

		sprintf(szQuery, "DELETE FROM Temperature WHERE %s", szQueryFilter.c_str());
		query(szQuery);

		sprintf(szQuery, "DELETE FROM Rain WHERE %s", szQueryFilter.c_str());
		query(szQuery);

		sprintf(szQuery, "DELETE FROM Wind WHERE %s", szQueryFilter.c_str());
		query(szQuery);

		sprintf(szQuery, "DELETE FROM UV WHERE %s", szQueryFilter.c_str());
		query(szQuery);

		sprintf(szQuery, "DELETE FROM Meter WHERE %s", szQueryFilter.c_str());
		query(szQuery);

		sprintf(szQuery, "DELETE FROM MultiMeter WHERE %s", szQueryFilter.c_str());
		query(szQuery);

		sprintf(szQuery, "DELETE FROM Percentage WHERE %s", szQueryFilter.c_str());
		query(szQuery);

		sprintf(szQuery, "DELETE FROM Fan WHERE %s", szQueryFilter.c_str());
		query(szQuery);
	}
}

void CSQLHelper::ClearShortLog()
{
	query("DELETE FROM Temperature");
	query("DELETE FROM Rain");
	query("DELETE FROM Wind");
	query("DELETE FROM UV");
	query("DELETE FROM Meter");
	query("DELETE FROM MultiMeter");
	query("DELETE FROM Percentage");
	query("DELETE FROM Fan");
	VacuumDatabase();
}

int CSQLHelper::PruneUnusedSensorLogs()
{
	int total = 0;
	std::lock_guard<std::timed_mutex> l(m_sqlQueryMutex);

	char* errorMessage = nullptr;
	int rc = sqlite3_exec(m_dbase, "BEGIN TRANSACTION;", nullptr, nullptr, &errorMessage);
	if (rc != SQLITE_OK)
	{
		_log.Log(LOG_ERROR, "PruneUnusedSensorLogs(): BEGIN TRANSACTION failed: %s", errorMessage ? errorMessage : "unknown error");
		sqlite3_free(errorMessage);
		return 0;
	}

	safe_exec_no_return("DELETE FROM Temperature WHERE DeviceRowID IN (SELECT ID FROM DeviceStatus WHERE Used=0)");
	total += sqlite3_changes(m_dbase);
	safe_exec_no_return("DELETE FROM Rain WHERE DeviceRowID IN (SELECT ID FROM DeviceStatus WHERE Used=0)");
	total += sqlite3_changes(m_dbase);
	safe_exec_no_return("DELETE FROM Wind WHERE DeviceRowID IN (SELECT ID FROM DeviceStatus WHERE Used=0)");
	total += sqlite3_changes(m_dbase);
	safe_exec_no_return("DELETE FROM UV WHERE DeviceRowID IN (SELECT ID FROM DeviceStatus WHERE Used=0)");
	total += sqlite3_changes(m_dbase);
	safe_exec_no_return("DELETE FROM Meter WHERE DeviceRowID IN (SELECT ID FROM DeviceStatus WHERE Used=0)");
	total += sqlite3_changes(m_dbase);
	safe_exec_no_return("DELETE FROM MultiMeter WHERE DeviceRowID IN (SELECT ID FROM DeviceStatus WHERE Used=0)");
	total += sqlite3_changes(m_dbase);
	safe_exec_no_return("DELETE FROM Percentage WHERE DeviceRowID IN (SELECT ID FROM DeviceStatus WHERE Used=0)");
	total += sqlite3_changes(m_dbase);
	safe_exec_no_return("DELETE FROM Fan WHERE DeviceRowID IN (SELECT ID FROM DeviceStatus WHERE Used=0)");
	total += sqlite3_changes(m_dbase);
	safe_exec_no_return("DELETE FROM LightingLog WHERE DeviceRowID IN (SELECT ID FROM DeviceStatus WHERE Used=0)");
	total += sqlite3_changes(m_dbase);
	safe_exec_no_return("DELETE FROM Temperature_Calendar WHERE DeviceRowID IN (SELECT ID FROM DeviceStatus WHERE Used=0)");
	total += sqlite3_changes(m_dbase);
	safe_exec_no_return("DELETE FROM Rain_Calendar WHERE DeviceRowID IN (SELECT ID FROM DeviceStatus WHERE Used=0)");
	total += sqlite3_changes(m_dbase);
	safe_exec_no_return("DELETE FROM Wind_Calendar WHERE DeviceRowID IN (SELECT ID FROM DeviceStatus WHERE Used=0)");
	total += sqlite3_changes(m_dbase);
	safe_exec_no_return("DELETE FROM UV_Calendar WHERE DeviceRowID IN (SELECT ID FROM DeviceStatus WHERE Used=0)");
	total += sqlite3_changes(m_dbase);
	safe_exec_no_return("DELETE FROM Meter_Calendar WHERE DeviceRowID IN (SELECT ID FROM DeviceStatus WHERE Used=0)");
	total += sqlite3_changes(m_dbase);
	safe_exec_no_return("DELETE FROM MultiMeter_Calendar WHERE DeviceRowID IN (SELECT ID FROM DeviceStatus WHERE Used=0)");
	total += sqlite3_changes(m_dbase);
	safe_exec_no_return("DELETE FROM Percentage_Calendar WHERE DeviceRowID IN (SELECT ID FROM DeviceStatus WHERE Used=0)");
	total += sqlite3_changes(m_dbase);
	safe_exec_no_return("DELETE FROM Fan_Calendar WHERE DeviceRowID IN (SELECT ID FROM DeviceStatus WHERE Used=0)");
	total += sqlite3_changes(m_dbase);

	errorMessage = nullptr;
	rc = sqlite3_exec(m_dbase, "END TRANSACTION;", nullptr, nullptr, &errorMessage);
	if (rc != SQLITE_OK)
	{
		_log.Log(LOG_ERROR, "PruneUnusedSensorLogs(): END TRANSACTION failed: %s", errorMessage ? errorMessage : "unknown error");
		sqlite3_free(errorMessage);
	}

	return total;
}

void CSQLHelper::VacuumDatabase()
{
	query("VACUUM");
}

bool CSQLHelper::FixKwhCounterSpikes(uint64_t idx, double max_daily_kwh, bool dry_run, std::vector<std::string>& results)
{
	// Validate the device type
	auto devresult = safe_query("SELECT Type, SubType FROM DeviceStatus WHERE (ID='%" PRIu64 "')", idx);
	if (devresult.empty())
	{
		results.push_back("Device not found");
		return false;
	}
	int devType = atoi(devresult[0][0].c_str());
	int subType = atoi(devresult[0][1].c_str());

	// --- P1 Power meter branch ---
	// P1 stores 4 cumulative energy counters (import/export T1+T2) in MultiMeter / MultiMeter_Calendar.
	// In MultiMeter_Calendar: Value[n] = MAX - MIN of the shortlog for that day (the daily delta),
	// and Counter[n] = MAX (end-of-day absolute). A corrupt P1 telegram that reports 0 for a counter
	// drives MIN to 0, making Value[n] = Counter[n] instead of the true delta.
	// Ground-truth delta = Counter[day] - Counter[prev_day] — no threshold guessing needed.
	if (devType == pTypeP1Power)
	{
		// Channel layout  (index → MultiMeter_Calendar columns):
		//   0: Import T1   Value1 / Counter1
		//   1: Export T1   Value2 / Counter2
		//   2: Import T2   Value5 / Counter3
		//   3: Export T2   Value6 / Counter4
		static const char* const chNames[4] = { "Import T1", "Export T1", "Import T2", "Export T2" };
		static const char* const valCols[4] = { "Value1",    "Value2",    "Value5",    "Value6"    };

		// --- Phase 1: detect spikes in MultiMeter_Calendar ---
		struct P1CalRow
		{
			std::string date;
			int64_t val[4];  // stored daily deltas
			int64_t cnt[4];  // end-of-day absolute counters
		};
		auto calresult = safe_query(
			"SELECT Date, Value1, Value2, Value5, Value6, Counter1, Counter2, Counter3, Counter4 "
			"FROM MultiMeter_Calendar WHERE (DeviceRowID='%" PRIu64 "') ORDER BY Date ASC", idx);

		std::vector<P1CalRow> calrows;
		calrows.reserve(calresult.size());
		for (const auto& row : calresult)
		{
			P1CalRow r;
			r.date = row[0];
			for (int i = 0; i < 4; i++)
			{
				try { r.val[i] = std::stoll(row[i + 1]); } catch (...) { r.val[i] = 0; }
				try { r.cnt[i] = std::stoll(row[i + 5]); } catch (...) { r.cnt[i] = 0; }
			}
			calrows.push_back(r);
		}

		// For P1, the Counter columns are the ground truth — no threshold-based heuristic needed.
		// Detection uses a fixed 1 kWh tolerance to avoid false positives from minor rounding.

		struct P1CalSpike
		{
			std::string date;
			int         channel;
			int64_t     stored_wh;
			int64_t     correct_wh;
		};
		std::vector<P1CalSpike> cal_spikes;

		int64_t prevCnt[4] = { -1, -1, -1, -1 };
		for (const auto& r : calrows)
		{
			for (int ci = 0; ci < 4; ci++)
			{
				if (prevCnt[ci] >= 0 && r.cnt[ci] >= prevCnt[ci])
				{
					int64_t expected = r.cnt[ci] - prevCnt[ci];
					// Counter delta IS the ground truth — no threshold multiplier needed.
					// Flag any stored Value that exceeds the counter-derived delta by more than
					// 1 kWh (tolerance for any minor rounding).
					if (r.val[ci] > expected + 1000LL)
						cal_spikes.push_back({ r.date, ci, r.val[ci], expected });
				}
				if (r.cnt[ci] > 0)
					prevCnt[ci] = r.cnt[ci];
			}
		}

		// --- Phase 2: detect corrupt readings in MultiMeter shortlog (current period) ---
		// P1 counters are monotonically increasing; a large drop = corrupt telegram (e.g. counter reset to 0).
		struct P1MMSpike
		{
			std::string datetime;
			int         channel;
			int64_t     corrupt_val;
			int64_t     corrected_val;
		};
		std::vector<P1MMSpike> mm_spikes;

		auto lastcalrow = safe_query("SELECT MAX(Date) FROM MultiMeter_Calendar WHERE (DeviceRowID='%" PRIu64 "')", idx);
		std::string last_cal_date = (!lastcalrow.empty() && !lastcalrow[0][0].empty()) ? lastcalrow[0][0] : "1970-01-01";

		auto mm_recent = safe_query(
			"SELECT Date, Value1, Value2, Value5, Value6 FROM MultiMeter "
			"WHERE (DeviceRowID='%" PRIu64 "') AND (Date >= '%q') ORDER BY Date ASC",
			idx, last_cal_date.c_str());

		if (mm_recent.size() >= 2)
		{
			int64_t prevVal[4] = { 0, 0, 0, 0 };
			for (int ci = 0; ci < 4; ci++)
				try { prevVal[ci] = std::stoll(mm_recent[0][ci + 1]); } catch (...) { prevVal[ci] = 0; }

			for (size_t i = 1; i < mm_recent.size(); i++)
			{
				for (int ci = 0; ci < 4; ci++)
				{
					int64_t cur = 0;
					try { cur = std::stoll(mm_recent[i][ci + 1]); } catch (...) { cur = prevVal[ci]; continue; }
					// P1 counters only increase; any drop > 1 kWh = corrupt telegram
					if (prevVal[ci] > 0 && (prevVal[ci] - cur) > 1000LL)
						mm_spikes.push_back({ mm_recent[i][0], ci, cur, prevVal[ci] });
					else
						prevVal[ci] = cur;
				}
			}
		}

		if (cal_spikes.empty() && mm_spikes.empty())
		{
			results.push_back("No P1 spikes detected (counter-delta check with 1 kWh tolerance)");
			return true;
		}

		for (const auto& sp : cal_spikes)
			results.push_back(std_format("Calendar spike on %s [%s]: stored %.3f kWh, corrected to %.3f kWh",
				sp.date.c_str(), chNames[sp.channel], sp.stored_wh / 1000.0, sp.correct_wh / 1000.0));
		for (const auto& ms : mm_spikes)
			results.push_back(std_format("Shortlog corrupt reading at %s [%s]: %" PRId64 " -> %" PRId64 " Wh",
				ms.datetime.c_str(), chNames[ms.channel], ms.corrupt_val, ms.corrected_val));

		if (dry_run)
		{
			results.push_back("Dry run mode: no changes applied");
			return true;
		}

		// Fix calendar spikes: set stored delta = counter-derived delta, zero out price (was calculated on wrong value)
		for (const auto& sp : cal_spikes)
		{
			safe_query(
				("UPDATE MultiMeter_Calendar SET " + std::string(valCols[sp.channel]) + "='%" PRId64 "', Price=0 "
				 "WHERE (DeviceRowID='%" PRIu64 "') AND (Date='%q')").c_str(),
				sp.correct_wh, idx, sp.date.c_str());
		}

		// Fix shortlog corrupt readings: restore to last valid counter value
		for (const auto& ms : mm_spikes)
		{
			safe_query(
				("UPDATE MultiMeter SET " + std::string(valCols[ms.channel]) + "='%" PRId64 "' "
				 "WHERE (DeviceRowID='%" PRIu64 "') AND (Date='%q')").c_str(),
				ms.corrected_val, idx, ms.datetime.c_str());
		}

		_log.Log(LOG_STATUS, "FixKwhCounterSpikes (P1): device %" PRIu64 " corrected %d calendar spike(s), %d shortlog corrupt reading(s)",
			idx, static_cast<int>(cal_spikes.size()), static_cast<int>(mm_spikes.size()));

		return true;
	}

	if (devType != pTypeGeneral || subType != sTypeKwh)
	{
		results.push_back("Device is not a kWh counter (General/kWh) or P1 Power meter");
		return false;
	}

	// --- Phase 1: Detect anomalous days in Meter_Calendar ---
	//   Positive spike: Value > threshold  — false counter jump upward (e.g. reset artefact)
	//   Negative spike: Value < -threshold — counter reset stored without offset correction
	auto calresult = safe_query(
		"SELECT Date, Value FROM Meter_Calendar WHERE (DeviceRowID='%" PRIu64 "') ORDER BY Date ASC", idx);

	// Auto-detect threshold when max_daily_kwh <= 0:
	// Compute the median of positive daily values, then use 100x as the spike threshold.
	// Using the median (not the mean) ensures that a small number of spike days cannot
	// inflate the baseline and hide themselves from detection.
	// This scales correctly for all device types:
	//   - Low-power sensor  (median ~0.45 kWh) → threshold ~45 kWh
	//   - EV charger        (median ~50 kWh)   → threshold ~5000 kWh  (300 kWh real peaks not flagged)
	//   - Heavy power user  (median ~1000 kWh) → threshold ~100000 kWh (large-but-real days not flagged)
	if (max_daily_kwh <= 0.0)
	{
		std::vector<int64_t> positive_values;
		positive_values.reserve(calresult.size());
		for (const auto& row : calresult)
		{
			int64_t v = 0;
			try { v = std::stoll(row[1]); } catch (...) { continue; }
			if (v > 0)
				positive_values.push_back(v);
		}
		if (positive_values.size() >= 5)
		{
			std::sort(positive_values.begin(), positive_values.end());
			int64_t median_wh = positive_values[positive_values.size() / 2];
			int64_t auto_threshold_wh = std::max(median_wh * int64_t(100), int64_t(1000)); // floor: 1 kWh
			max_daily_kwh = auto_threshold_wh / 1000.0;
			results.push_back(std_format("Auto-detected threshold: %.1f kWh (100x median daily usage of %.3f kWh)",
				max_daily_kwh, median_wh / 1000.0));
		}
		else
		{
			max_daily_kwh = 1000.0; // not enough history, fall back to safe default
			results.push_back("Not enough history for auto-detection; using default 1000 kWh threshold");
		}
	}

	double clamped_threshold = std::min(max_daily_kwh, 1e9);
	int64_t threshold_wh = static_cast<int64_t>(clamped_threshold * 1000.0);

	struct SpikeDay
	{
		std::string date;
		int64_t value;       // original Meter_Calendar.Value
		bool is_positive;    // true = upward spike, false = negative (counter reset)
	};
	std::vector<SpikeDay> spikes;

	for (const auto& row : calresult)
	{
		int64_t value = 0;
		try
		{
			value = std::stoll(row[1]);
		}
		catch (const std::exception&)
		{
			continue;
		}
		if (value > threshold_wh)
			spikes.push_back({row[0], value, true});
		else if (value < -threshold_wh)
			spikes.push_back({row[0], value, false});
	}

	// --- Phase 2: Detect spikes in recent Meter short log (current period, not yet in Meter_Calendar) ---
	// Scans consecutive Meter readings since the last Meter_Calendar date for large jumps.
	struct MeterSpike
	{
		std::string date;    // datetime of the spike reading in Meter
		int64_t delta;       // the jump amount (Wh)
		bool is_positive;
	};
	std::vector<MeterSpike> meter_spikes;

	auto lastcalrow = safe_query(
		"SELECT MAX(Date) FROM Meter_Calendar WHERE (DeviceRowID='%" PRIu64 "')", idx);
	std::string last_cal_date = (!lastcalrow.empty() && !lastcalrow[0][0].empty()) ? lastcalrow[0][0] : "1970-01-01";

	auto meter_recent = safe_query(
		"SELECT Date, Value FROM Meter WHERE (DeviceRowID='%" PRIu64 "') "
		"AND (Date >= '%q') ORDER BY Date ASC",
		idx, last_cal_date.c_str());

	if (meter_recent.size() >= 2)
	{
		int64_t prev_val = 0;
		try
		{
			prev_val = std::stoll(meter_recent[0][1]);
		}
		catch (const std::exception&)
		{
			prev_val = 0;
		}
		for (size_t i = 1; i < meter_recent.size(); i++)
		{
			int64_t cur_val = 0;
			try
			{
				cur_val = std::stoll(meter_recent[i][1]);
			}
			catch (const std::exception&)
			{
				prev_val = cur_val;
				continue;
			}
			int64_t delta = cur_val - prev_val;
			if (delta > threshold_wh)
				meter_spikes.push_back({meter_recent[i][0], delta, true});
			else if (delta < -threshold_wh)
				meter_spikes.push_back({meter_recent[i][0], delta, false});
			prev_val = cur_val;
		}
	}

	if (spikes.empty() && meter_spikes.empty())
	{
		results.push_back(std_format("No spikes detected above threshold (%.0f kWh/day)", max_daily_kwh));
		return true;
	}

	int64_t total_positive_delta_wh = 0;
	int64_t total_meter_spike_delta_wh = 0; // sum of per-jump shortlog corrections (for DeviceStatus)
	for (const auto& spike : spikes)
	{
		if (spike.is_positive)
		{
			total_positive_delta_wh += spike.value;
			results.push_back(std_format("Positive spike on %s: +%.3f kWh", spike.date.c_str(), spike.value / 1000.0));
		}
		else
		{
			results.push_back(std_format("Negative spike on %s: %.3f kWh (counter reset without offset)", spike.date.c_str(), spike.value / 1000.0));
		}
	}
	for (const auto& ms : meter_spikes)
	{
		if (ms.is_positive)
		{
			total_meter_spike_delta_wh += ms.delta;
			results.push_back(std_format("Positive spike in Meter at %s: +%.3f kWh (current period, not yet in Meter_Calendar)",
				ms.date.c_str(), ms.delta / 1000.0));
		}
		else
		{
			results.push_back(std_format("Negative spike in Meter at %s: %.3f kWh (counter reset, current period)",
				ms.date.c_str(), ms.delta / 1000.0));
		}
	}
	if (total_positive_delta_wh > 0)
		results.push_back(std_format("Positive spike total correction: -%.3f kWh", total_positive_delta_wh / 1000.0));
	if (total_meter_spike_delta_wh > 0)
		results.push_back(std_format("Shortlog correction total: -%.3f kWh", total_meter_spike_delta_wh / 1000.0));

	if (dry_run)
	{
		results.push_back("Dry run mode: no changes applied");
		return true;
	}

	// --- Fix positive spikes in Meter_Calendar ---
	// Each positive spike inflated the cumulative Counter for all subsequent days.
	// We estimate the real daily production from sub-threshold Meter increments so we
	// can subtract only the spike component (anomaly minus real production) from the
	// cumulative Counter, preserving the real production in the calendar Value.
	// NOTE: The Meter shortlog is corrected by the Phase 2 meter_spikes fix below via
	// per-jump deltas. Applying a bulk correction here too causes double-subtraction
	// that zeros all shortlog data — so we do NOT touch the Meter table here.
	for (const auto& spike : spikes)
	{
		if (!spike.is_positive)
			continue;

		const std::string& spike_date = spike.date;

		// Estimate real daily production by summing sub-threshold Meter increments for
		// this day. Spike jumps (> threshold_wh) are excluded, so only genuine increments
		// are counted. Uses the same logic as the negative-spike handler below.
		int64_t actual_production_wh = 0;
		auto spike_day_rows = safe_query(
			"SELECT Value FROM Meter WHERE (DeviceRowID='%" PRIu64 "') "
			"AND (Date >= '%q 00:00:00') AND (Date < datetime('%q', '+1 day')) ORDER BY Date ASC",
			idx, spike_date.c_str(), spike_date.c_str());
		if (spike_day_rows.size() >= 2)
		{
			int64_t prev_val = 0;
			try { prev_val = std::stoll(spike_day_rows[0][0]); } catch (...) {}
			for (size_t i = 1; i < spike_day_rows.size(); i++)
			{
				int64_t cur_val = 0;
				try { cur_val = std::stoll(spike_day_rows[i][0]); } catch (...) { continue; }
				int64_t delta = cur_val - prev_val;
				if (delta > 0 && delta < threshold_wh)
					actual_production_wh += delta;
				prev_val = cur_val;
			}
			results.push_back(std_format("Spike day %s: real production %.3f kWh, spike component %.3f kWh",
				spike_date.c_str(), actual_production_wh / 1000.0, (spike.value - actual_production_wh) / 1000.0));
		}
		else
		{
			results.push_back(std_format("Spike day %s: no Meter data, zeroing calendar Value", spike_date.c_str()));
		}

		// Subtract only the spike component (anomaly minus real production) from the
		// cumulative Counter for the spike day and all subsequent days.
		int64_t spike_component = spike.value - actual_production_wh;
		safe_query(
			"UPDATE Meter_Calendar SET Counter = Counter - %" PRId64 " "
			"WHERE (DeviceRowID='%" PRIu64 "') AND (Date >= '%q')",
			spike_component, idx, spike_date.c_str());

		// Set Value for the spike day to the real estimated production (not 0).
		safe_query(
			"UPDATE Meter_Calendar SET Value = %" PRId64 " "
			"WHERE (DeviceRowID='%" PRIu64 "') AND (Date = '%q')",
			actual_production_wh, idx, spike_date.c_str());
	}

	// --- Fix negative spikes in Meter_Calendar (counter reset stored without offset correction) ---
	// The Counter values for the reset day and after are already correct (real device state).
	// Only the Value for the reset day is wrong (negative). Recompute it from the Meter
	// short log if data is available (sum of positive increments handles mid-day resets),
	// otherwise fall back to 0.
	for (const auto& spike : spikes)
	{
		if (spike.is_positive)
			continue;

		const std::string& spike_date = spike.date;
		int64_t actual_production_wh = 0;

		// Try to compute actual production from the Meter short log
		auto meter_rows = safe_query(
			"SELECT Value FROM Meter WHERE (DeviceRowID='%" PRIu64 "') "
			"AND (Date >= '%q 00:00:00') AND (Date < datetime('%q', '+1 day')) ORDER BY Date ASC",
			idx, spike_date.c_str(), spike_date.c_str());

		if (!meter_rows.empty())
		{
			int64_t prev_val = 0;
			try
			{
				prev_val = std::stoll(meter_rows[0][0]);
			}
			catch (const std::exception&)
			{
				prev_val = 0;
			}
			for (size_t i = 1; i < meter_rows.size(); i++)
			{
				int64_t cur_val = 0;
				try
				{
					cur_val = std::stoll(meter_rows[i][0]);
				}
				catch (const std::exception&)
				{
					continue;
				}
				int64_t delta = cur_val - prev_val;
				if (delta > 0 && delta < threshold_wh) // positive, non-spike increment
					actual_production_wh += delta;
				prev_val = cur_val;
			}
			results.push_back(std_format("Reset day %s: recomputed production from Meter = %.3f kWh",
				spike_date.c_str(), actual_production_wh / 1000.0));
		}
		else
		{
			results.push_back(std_format("Reset day %s: no Meter data available, setting Value to 0",
				spike_date.c_str()));
		}

		safe_query(
			"UPDATE Meter_Calendar SET Value = %" PRId64 " "
			"WHERE (DeviceRowID='%" PRIu64 "') AND (Date = '%q')",
			actual_production_wh, idx, spike_date.c_str());
	}

	// --- Fix positive spikes found in recent Meter short log (current period, not yet in Meter_Calendar) ---
	// Apply each per-jump spike correction to the Meter shortlog.
	for (const auto& ms : meter_spikes)
	{
		if (!ms.is_positive)
			continue;

		// Subtract spike delta from all Meter entries from the spike row datetime onwards
		safe_query(
			"UPDATE Meter SET Value = MAX(0, Value - %" PRId64 ") "
			"WHERE (DeviceRowID='%" PRIu64 "') AND (Date >= '%q')",
			ms.delta, idx, ms.date.c_str());
	}

	// Correct DeviceStatus: fix sValue total and LastLevel.
	// Use total_meter_spike_delta_wh (sum of per-jump corrections Phase 2 applied to the
	// shortlog) so the DeviceStatus correction matches the corrected Meter value exactly.
	// Negative calendar spikes do not affect the current sValue (the live counter is correct).
	int64_t total_shortlog_correction_wh = total_meter_spike_delta_wh;
	if (total_shortlog_correction_wh > 0)
	{
		auto devstatus = safe_query("SELECT sValue, LastLevel FROM DeviceStatus WHERE (ID='%" PRIu64 "')", idx);
		if (!devstatus.empty())
		{
			const std::string& sValue = devstatus[0][0];
			int64_t last_level = 0;
			try
			{
				last_level = std::stoll(devstatus[0][1]);
			}
			catch (const std::exception&)
			{
				last_level = 0;
			}

			size_t pos = sValue.find(';');
			if (pos != std::string::npos && pos > 0 && pos < sValue.length() - 1)
			{
				double usage = atof(sValue.substr(0, pos).c_str());
				double total_wh = atof(sValue.substr(pos + 1).c_str());
				if (usage >= 0 && total_wh >= 0)
				{
					double new_total_wh = std::max(0.0, total_wh - static_cast<double>(total_shortlog_correction_wh));
					std::string new_svalue = std_format("%.3f;%.3f", usage, new_total_wh);

					// Only correct LastLevel if it was inflated by a post-spike reset confirmation.
					// If LastLevel > corrected total, it means a counter reset was confirmed using
					// the inflated post-spike value as the new offset; subtract the spike delta.
					int64_t new_last_level = last_level;
					if (last_level > static_cast<int64_t>(std::floor(new_total_wh)))
						new_last_level = std::max(int64_t(0), last_level - total_shortlog_correction_wh);

					safe_query(
						"UPDATE DeviceStatus SET sValue='%q', LastLevel='%" PRId64 "' WHERE (ID='%" PRIu64 "')",
						new_svalue.c_str(), new_last_level, idx);

					results.push_back(std_format("DeviceStatus: %.3f kWh -> %.3f kWh, LastLevel: %" PRId64 " -> %" PRId64,
						total_wh / 1000.0, new_total_wh / 1000.0, last_level, new_last_level));
				}
			}
		}
	}

	_log.Log(LOG_STATUS, "FixKwhCounterSpikes: device %" PRIu64 " corrected %d calendar spike(s), %d shortlog spike(s), shortlog correction -%.3f kWh",
		idx, static_cast<int>(spikes.size()), static_cast<int>(meter_spikes.size()), total_meter_spike_delta_wh / 1000.0);

	if (CKWHStats::RemoveSpikeStats(idx))
		results.push_back("Weekly pattern: removed contaminated hourly/daily averages");
	int pricesFixed = SanitizeCalendarData(idx);
	if (pricesFixed > 0)
		results.push_back(std_format("Fixed %d invalid price entries in calendar", pricesFixed));

	// Immediately refresh the cached today-price so the month chart shows the correct
	// "earned/costs" value without waiting for the next UpdateMeter() cycle (up to 5 min).
	{
		int tValue = 0;
		float energyDivider = 1000.0F;
		if (GetPreferencesVar("MeterDividerEnergy", tValue))
			energyDivider = float(tValue);
		time_t now = mytime(nullptr);
		struct tm tm1;
		localtime_r(&now, &tm1);
		char szDateStart[40], szDateEnd[40];
		sprintf(szDateStart, "%04d-%02d-%02d", tm1.tm_year + 1900, tm1.tm_mon + 1, tm1.tm_mday);
		sprintf(szDateEnd, "%s 23:59:59", szDateStart);
		float freshPrice = 0;
		if (CalcMeterPrice(idx, energyDivider, szDateStart, szDateEnd, freshPrice))
			m_actual_prices[idx] = freshPrice;
		else
			m_actual_prices.erase(idx);
	}

	return true;
}

int CSQLHelper::SanitizeCalendarData(uint64_t idx)
{
	int pricesFixed = 0;

	int tValue = 0;
	float EnergyDivider = 1000.0F;
	float GasDivider = 100.0F;
	float WaterDivider = 100.0F;
	if (GetPreferencesVar("MeterDividerEnergy", tValue)) EnergyDivider = float(tValue);
	if (GetPreferencesVar("MeterDividerGas", tValue)) GasDivider = float(tValue);
	if (GetPreferencesVar("MeterDividerWater", tValue)) WaterDivider = float(tValue);

	auto dev_result = safe_query("SELECT Type, SubType, SwitchType, AddjValue2 FROM DeviceStatus WHERE ID=%" PRIu64, idx);
	if (!dev_result.empty())
	{
		unsigned char devType = static_cast<unsigned char>(atoi(dev_result[0][0].c_str()));
		_eMeterType metertype = (_eMeterType)atoi(dev_result[0][2].c_str());
		float addjvalue2 = static_cast<float>(atof(dev_result[0][3].c_str()));
		if (addjvalue2 == 0) addjvalue2 = 1;

		if (devType == pTypeP1Power) metertype = MTYPE_ENERGY;
		else if (devType == pTypeP1Gas) metertype = MTYPE_GAS;

		float divider = 1.0F;
		switch (metertype)
		{
		case MTYPE_ENERGY:
		case MTYPE_ENERGY_GENERATED:
			divider = EnergyDivider; break;
		case MTYPE_GAS:
			divider = GasDivider; break;
		case MTYPE_WATER:
			divider = WaterDivider; break;
		default:
			divider = addjvalue2; break;
		}

		constexpr float fallback_max_unit_rate = 3.0f;
		constexpr size_t min_samples_for_iqr = 5;

		auto computeIQRFence = [min_samples_for_iqr](std::vector<float>& rates, float& fence_lo, float& fence_hi) -> bool {
			if (rates.size() < min_samples_for_iqr)
				return false;
			std::sort(rates.begin(), rates.end());
			const size_t n = rates.size();
			const float q1 = rates[n / 4];
			const float q3 = rates[n * 3 / 4];
			const float iqr = q3 - q1;
			if (iqr > 0)
			{
				fence_lo = q1 - 3.0f * iqr;
				fence_hi = q3 + 3.0f * iqr;
				return true;
			}
			const float med = rates[n / 2];
			if (med != 0.0f)
			{
				fence_lo = med - 10.0f * std::abs(med);
				fence_hi = med + 10.0f * std::abs(med);
				return true;
			}
			return false;
		};

		{
			auto cal_result = safe_query("SELECT ROWID, Value, Price FROM Meter_Calendar WHERE DeviceRowID=%" PRIu64 " ORDER BY Date ASC", idx);

			for (auto& row : cal_result)
			{
				if (atof(row[1].c_str()) < 0)
				{
					safe_query("UPDATE Meter_Calendar SET Value=0, Price=0 WHERE ROWID=%s", row[0].c_str());
					row[1] = "0";
					row[2] = "0";
					pricesFixed++;
				}
			}

			std::vector<float> rates;
			rates.reserve(cal_result.size());
			for (const auto& row : cal_result)
			{
				const float value = static_cast<float>(atof(row[1].c_str()));
				const float price = static_cast<float>(atof(row[2].c_str()));
				if (price > 0.0f && value > 0)
					rates.push_back(price / (value / divider));
			}

			float fence_lo = 0, fence_hi = 0;
			const bool use_iqr = computeIQRFence(rates, fence_lo, fence_hi);

			for (size_t i = 0; i < cal_result.size(); i++)
			{
				auto& row = cal_result[i];
				const float value = static_cast<float>(atof(row[1].c_str()));
				const float price = static_cast<float>(atof(row[2].c_str()));
				if (price == 0.0f) continue;

				bool bad;
				if (value <= 0)
					bad = true;
				else if (price < 0.0f)
					bad = false;  // negative prices (earned money at negative tariffs) are always valid
				else if (use_iqr)
				{
					const float rate = price / (value / divider);
					bad = (rate < fence_lo || rate > fence_hi);
				}
				else
					bad = (price > (value / divider) * fallback_max_unit_rate);

				if (!bad) continue;

				if (value <= 0)
				{
					safe_query("UPDATE Meter_Calendar SET Price=0 WHERE ROWID=%s", row[0].c_str());
					row[2] = "0";
					pricesFixed++;
				}
				else
				{
					std::vector<size_t> dead_indices;
					for (int j = static_cast<int>(i) - 1; j >= 0; j--)
					{
						const float dv = static_cast<float>(atof(cal_result[j][1].c_str()));
						const float dp = static_cast<float>(atof(cal_result[j][2].c_str()));
						if (dv > 0 && dp == 0.0f)
							dead_indices.push_back(static_cast<size_t>(j));
						else
							break;
					}

					if (!dead_indices.empty())
					{
						float total_value = value;
						for (size_t didx : dead_indices)
							total_value += static_cast<float>(atof(cal_result[didx][1].c_str()));

						const float spread_rate = price / (total_value / divider);
						bool spread_ok;
						if (price < 0.0f)
							spread_ok = false;  // don't spread earned credits across dead days
						else if (use_iqr)
							spread_ok = (spread_rate >= fence_lo && spread_rate <= fence_hi);
						else
							spread_ok = (price <= (total_value / divider) * fallback_max_unit_rate);

						if (spread_ok)
						{
							for (size_t didx : dead_indices)
							{
								const float dv = static_cast<float>(atof(cal_result[didx][1].c_str()));
								const float share = price * (dv / total_value);
								safe_query("UPDATE Meter_Calendar SET Price=%.4f WHERE ROWID=%s", share, cal_result[didx][0].c_str());
								char buf[32];
								snprintf(buf, sizeof(buf), "%.4f", share);
								cal_result[didx][2] = buf;
								pricesFixed++;
							}
							const float remaining = price * (value / total_value);
							safe_query("UPDATE Meter_Calendar SET Price=%.4f WHERE ROWID=%s", remaining, row[0].c_str());
							char buf[32];
							snprintf(buf, sizeof(buf), "%.4f", remaining);
							row[2] = buf;
						}
						else
						{
							safe_query("UPDATE Meter_Calendar SET Price=0 WHERE ROWID=%s", row[0].c_str());
							row[2] = "0";
							pricesFixed++;
						}
					}
					else
					{
						safe_query("UPDATE Meter_Calendar SET Price=0 WHERE ROWID=%s", row[0].c_str());
						row[2] = "0";
						pricesFixed++;
					}
				}
			}
		}

		if (devType != pTypeP1Power)
		{
			auto vspike_result = safe_query(
				"SELECT ROWID, Value, Counter, Price FROM Meter_Calendar "
				"WHERE DeviceRowID=%" PRIu64 " ORDER BY Date ASC", idx);

			std::vector<float> vvalues;
			vvalues.reserve(vspike_result.size());
			for (const auto& row : vspike_result)
			{
				const float v = static_cast<float>(atof(row[1].c_str()));
				if (v > 0)
					vvalues.push_back(v);
			}

			float vfence_lo = 0, vfence_hi = 0;
			const bool use_iqr_values = computeIQRFence(vvalues, vfence_lo, vfence_hi);

			if (use_iqr_values)
			{
				for (size_t i = 0; i < vspike_result.size(); i++)
				{
					auto& row = vspike_result[i];
					const int64_t spike_value = static_cast<int64_t>(atoll(row[1].c_str()));
					if (static_cast<float>(spike_value) <= vfence_hi)
						continue;

					std::vector<size_t> dead_indices;
					for (int64_t j = static_cast<int64_t>(i) - 1; j >= 0; j--)
					{
						const int64_t v = static_cast<int64_t>(atoll(vspike_result[static_cast<size_t>(j)][1].c_str()));
						if (v != 0)
							break;
						dead_indices.push_back(static_cast<size_t>(j));
					}

					if (dead_indices.empty())
					{
						// Standalone spike with no preceding zero-value days — zero it out.
						// Reset Counter to the previous day's Counter so the cumulative line stays consistent.
						const int64_t prev_counter = (i > 0)
							? static_cast<int64_t>(atoll(vspike_result[i - 1][2].c_str()))
							: static_cast<int64_t>(atoll(row[2].c_str()));
						safe_query("UPDATE Meter_Calendar SET Value=0, Counter=%" PRId64 ", Price=0 WHERE ROWID=%s",
							prev_counter, row[0].c_str());
						row[1] = "0";
						char cbuf[32];
						snprintf(cbuf, sizeof(cbuf), "%" PRId64, prev_counter);
						row[2] = cbuf;
						row[3] = "0";
						pricesFixed++;
						continue;
					}

					const int64_t total_value = spike_value;
					const float total_price = static_cast<float>(atof(row[3].c_str()));
					const int64_t n_days = static_cast<int64_t>(dead_indices.size()) + 1;
					const int64_t share_value = total_value / n_days;

					if (share_value <= 0 || static_cast<float>(share_value) > vfence_hi)
						continue;

					const float share_price = total_price / static_cast<float>(n_days);

					std::reverse(dead_indices.begin(), dead_indices.end());

					const int64_t start_counter = static_cast<int64_t>(atoll(vspike_result[dead_indices[0]][2].c_str()));
					int64_t running_counter = start_counter;

					for (size_t didx : dead_indices)
					{
						running_counter += share_value;
						safe_query("UPDATE Meter_Calendar SET Value=%" PRId64 ", Counter=%" PRId64 ", Price=%.4f WHERE ROWID=%s",
							share_value, running_counter, share_price, vspike_result[didx][0].c_str());
						char vbuf[32], cbuf[32], pbuf[32];
						snprintf(vbuf, sizeof(vbuf), "%" PRId64, share_value);
						snprintf(cbuf, sizeof(cbuf), "%" PRId64, running_counter);
						snprintf(pbuf, sizeof(pbuf), "%.4f", share_price);
						vspike_result[didx][1] = vbuf;
						vspike_result[didx][2] = cbuf;
						vspike_result[didx][3] = pbuf;
						pricesFixed++;
					}

					const int64_t spike_remainder = total_value - share_value * static_cast<int64_t>(dead_indices.size());
					const float spike_price = (total_value > 0) ? (total_price * static_cast<float>(spike_remainder) / static_cast<float>(total_value)) : 0.0f;
					safe_query("UPDATE Meter_Calendar SET Value=%" PRId64 ", Price=%.4f WHERE ROWID=%s",
						spike_remainder, spike_price, row[0].c_str());
					char vbuf[32], pbuf[32];
					snprintf(vbuf, sizeof(vbuf), "%" PRId64, spike_remainder);
					snprintf(pbuf, sizeof(pbuf), "%.4f", spike_price);
					row[1] = vbuf;
					row[3] = pbuf;
					pricesFixed++;
				}
			}
		}

		if (devType == pTypeP1Power)
		{
			auto mmcal = safe_query("SELECT ROWID, Value1, Value2, Value5, Value6, Price FROM MultiMeter_Calendar WHERE DeviceRowID=%" PRIu64 " ORDER BY Date ASC", idx);

			std::vector<float> rates;
			rates.reserve(mmcal.size());
			for (const auto& row : mmcal)
			{
				const float price = static_cast<float>(atof(row[5].c_str()));
				const float gross = (static_cast<float>(atof(row[1].c_str())) + static_cast<float>(atof(row[2].c_str()))
					+ static_cast<float>(atof(row[3].c_str())) + static_cast<float>(atof(row[4].c_str()))) / EnergyDivider;
				if (price != 0.0f && gross > 0)
					rates.push_back(price / gross);
			}

			float fence_lo = 0, fence_hi = 0;
			const bool use_iqr = computeIQRFence(rates, fence_lo, fence_hi);

			for (size_t i = 0; i < mmcal.size(); i++)
			{
				auto& row = mmcal[i];
				const float price = static_cast<float>(atof(row[5].c_str()));
				if (price == 0.0f) continue;
				const float gross = (static_cast<float>(atof(row[1].c_str())) + static_cast<float>(atof(row[2].c_str()))
					+ static_cast<float>(atof(row[3].c_str())) + static_cast<float>(atof(row[4].c_str()))) / EnergyDivider;

				bool bad;
				if (gross <= 0)
					bad = true;
				else if (use_iqr)
				{
					const float rate = price / gross;
					bad = (rate < fence_lo || rate > fence_hi);
				}
				else
					bad = (std::abs(price) > gross * fallback_max_unit_rate);

				if (!bad) continue;

				if (gross <= 0)
				{
					safe_query("UPDATE MultiMeter_Calendar SET Price=0 WHERE ROWID=%s", row[0].c_str());
					row[5] = "0";
					pricesFixed++;
				}
				else
				{
					std::vector<size_t> dead_indices;
					for (int j = static_cast<int>(i) - 1; j >= 0; j--)
					{
						const float dg = (static_cast<float>(atof(mmcal[j][1].c_str())) + static_cast<float>(atof(mmcal[j][2].c_str()))
							+ static_cast<float>(atof(mmcal[j][3].c_str())) + static_cast<float>(atof(mmcal[j][4].c_str()))) / EnergyDivider;
						const float dp = static_cast<float>(atof(mmcal[j][5].c_str()));
						if (dg > 0 && dp == 0.0f)
							dead_indices.push_back(static_cast<size_t>(j));
						else
							break;
					}

					if (!dead_indices.empty())
					{
						float total_gross = gross;
						for (size_t didx : dead_indices)
							total_gross += (static_cast<float>(atof(mmcal[didx][1].c_str())) + static_cast<float>(atof(mmcal[didx][2].c_str()))
								+ static_cast<float>(atof(mmcal[didx][3].c_str())) + static_cast<float>(atof(mmcal[didx][4].c_str()))) / EnergyDivider;

						const float spread_rate = price / total_gross;
						bool spread_ok;
						if (use_iqr)
							spread_ok = (spread_rate >= fence_lo && spread_rate <= fence_hi);
						else
							spread_ok = (std::abs(price) <= total_gross * fallback_max_unit_rate);

						if (spread_ok)
						{
							for (size_t didx : dead_indices)
							{
								const float dg = (static_cast<float>(atof(mmcal[didx][1].c_str())) + static_cast<float>(atof(mmcal[didx][2].c_str()))
									+ static_cast<float>(atof(mmcal[didx][3].c_str())) + static_cast<float>(atof(mmcal[didx][4].c_str()))) / EnergyDivider;
								const float share = price * (dg / total_gross);
								safe_query("UPDATE MultiMeter_Calendar SET Price=%.4f WHERE ROWID=%s", share, mmcal[didx][0].c_str());
								char buf[32];
								snprintf(buf, sizeof(buf), "%.4f", share);
								mmcal[didx][5] = buf;
								pricesFixed++;
							}
							const float remaining = price * (gross / total_gross);
							safe_query("UPDATE MultiMeter_Calendar SET Price=%.4f WHERE ROWID=%s", remaining, row[0].c_str());
							char buf[32];
							snprintf(buf, sizeof(buf), "%.4f", remaining);
							row[5] = buf;
						}
						else
						{
							safe_query("UPDATE MultiMeter_Calendar SET Price=0 WHERE ROWID=%s", row[0].c_str());
							row[5] = "0";
							pricesFixed++;
						}
					}
					else
					{
						safe_query("UPDATE MultiMeter_Calendar SET Price=0 WHERE ROWID=%s", row[0].c_str());
						row[5] = "0";
						pricesFixed++;
					}
				}
			}
		}
	}

	return pricesFixed;
}

bool CSQLHelper::SpreadCounterSpike(uint64_t idx, const std::string& sdate, std::vector<std::string>& results)
{
	// Validate device exists
	auto devresult = safe_query("SELECT ID FROM DeviceStatus WHERE (ID='%" PRIu64 "')", idx);
	if (devresult.empty())
	{
		results.push_back("Device not found");
		return false;
	}

	// Get spike row
	auto spikerow = safe_query(
		"SELECT Value, Counter, Price FROM Meter_Calendar WHERE (DeviceRowID='%" PRIu64 "') AND (Date='%q')",
		idx, sdate.c_str());
	if (spikerow.empty())
	{
		results.push_back("No calendar entry for this date");
		return false;
	}
	int64_t spike_value = 0;
	int64_t spike_counter = 0;
	try { spike_value = std::stoll(spikerow[0][0]); } catch (...) {}
	try { spike_counter = std::stoll(spikerow[0][1]); } catch (...) {}
	float spike_price = 0.0f;
	try { spike_price = std::stof(spikerow[0][2]); } catch (...) {}

	if (spike_value <= 0)
	{
		results.push_back("No positive value on this date to spread");
		return false;
	}

	// Get up to 30 rows preceding this date, to find consecutive dead days
	auto prev_rows = safe_query(
		"SELECT Date, Value, Counter FROM Meter_Calendar "
		"WHERE (DeviceRowID='%" PRIu64 "') AND (Date < '%q') "
		"ORDER BY Date DESC LIMIT 30",
		idx, sdate.c_str());

	// Build a map of date -> {value, counter} from the preceding rows
	std::map<std::string, std::pair<int64_t, int64_t>> row_map;
	for (const auto& row : prev_rows)
	{
		int64_t v = 0, c = 0;
		try { v = std::stoll(row[1]); } catch (...) {}
		try { c = std::stoll(row[2]); } catch (...) {}
		row_map[row[0]] = { v, c };
	}

	// The counter to use for any inserted missing rows
	int64_t dead_counter = spike_counter - spike_value;

	// Walk backward day by day from sdate-1, collecting consecutive dead days
	struct DeadDay
	{
		std::string date;
		bool existing; // true = row exists with Value=0 (UPDATE); false = missing (INSERT)
	};
	std::vector<DeadDay> dead_days;

	int sy = 0, sm = 0, sd_day = 0;
	sscanf(sdate.c_str(), "%d-%d-%d", &sy, &sm, &sd_day);
	struct tm t = {};
	t.tm_year = sy - 1900;
	t.tm_mon  = sm - 1;
	t.tm_mday = sd_day;
	mktime(&t);

	for (int i = 0; i < 30; i++)
	{
		t.tm_mday--;
		mktime(&t);
		char datebuf[16];
		strftime(datebuf, sizeof(datebuf), "%Y-%m-%d", &t);
		std::string check_date(datebuf);

		auto it = row_map.find(check_date);
		if (it == row_map.end())
		{
			// Missing row — counts as dead day
			dead_days.push_back({ check_date, false });
		}
		else if (it->second.first == 0)
		{
			// Row exists but Value=0 — dead day
			dead_days.push_back({ check_date, true });
		}
		else
		{
			// Real production day — stop
			break;
		}
	}

	if (dead_days.empty())
	{
		results.push_back("No empty days found before the spike; nothing to spread");
		return true;
	}

	// Spread spike_value evenly across dead days + spike day
	int64_t total_days = static_cast<int64_t>(dead_days.size()) + 1;
	int64_t spread = spike_value / total_days;
	int64_t remainder = spike_value - spread * total_days;
	const float price_per_day = (spike_price != 0.0f) ? spike_price / float(total_days) : 0.0f;
	const float price_spike_day = (spike_price != 0.0f) ? (spike_price - price_per_day * float(dead_days.size())) : 0.0f;

	for (const auto& dd : dead_days)
	{
		if (dd.existing)
		{
			safe_query(
				"UPDATE Meter_Calendar SET Value=%" PRId64 ", Price=%.4f "
				"WHERE (DeviceRowID='%" PRIu64 "') AND (Date='%q')",
				spread, price_per_day, idx, dd.date.c_str());
		}
		else
		{
			safe_query(
				"INSERT INTO Meter_Calendar (DeviceRowID, Value, Date, Counter, Price) "
				"VALUES ('%" PRIu64 "', %" PRId64 ", '%q', %" PRId64 ", %.4f)",
				idx, spread, dd.date.c_str(), dead_counter, price_per_day);
		}
	}

	// Spike day gets spread + remainder
	safe_query(
		"UPDATE Meter_Calendar SET Value=%" PRId64 ", Price=%.4f "
		"WHERE (DeviceRowID='%" PRIu64 "') AND (Date='%q')",
		spread + remainder, price_spike_day, idx, sdate.c_str());

	results.push_back(std_format("Spread %" PRId64 " across %" PRId64 " day(s) (%" PRId64 " per day)",
		spike_value, total_days, spread));
	_log.Log(LOG_STATUS, "SpreadCounterSpike: device %" PRIu64 " date %s spread %" PRId64 " across %" PRId64 " days",
		idx, sdate.c_str(), spike_value, total_days);

	CKWHStats::RemoveSpikeStats(idx);
	SanitizeCalendarData(idx);

	return true;
}

void CSQLHelper::OptimizeDatabase(sqlite3* dbase)
{
	if (dbase == nullptr)
		return;
	sqlite3_exec(dbase, "PRAGMA optimize;", nullptr, nullptr, nullptr);
}

void CSQLHelper::DeleteHardware(const std::string& idx)
{
	safe_query("DELETE FROM Hardware WHERE (ID == '%q')", idx.c_str());

	//and now delete all records in the DeviceStatus table itself
	std::vector<std::vector<std::string> > result;
	result = safe_query("SELECT ID FROM DeviceStatus WHERE (HardwareID == '%q')", idx.c_str());
	if (!result.empty())
	{
		std::string devs2delete;
		for (const auto &sd : result)
		{
			if (!devs2delete.empty())
				devs2delete += ";";
			devs2delete += sd[0];
		}
		DeleteDevices(devs2delete);
	}
	//also delete all records in other tables
	safe_query("DELETE FROM EnOceanNodes WHERE (HardwareID=='%q')", idx.c_str());
	safe_query("DELETE FROM MySensors WHERE (HardwareID=='%q')", idx.c_str());
	safe_query("DELETE FROM WOLNodes WHERE (HardwareID=='%q')", idx.c_str());
}

void CSQLHelper::DeleteCamera(const std::string& idx)
{
	safe_query("DELETE FROM Cameras WHERE (ID == '%q')", idx.c_str());
	safe_query("DELETE FROM CamerasActiveDevices WHERE (CameraRowID == '%q')", idx.c_str());
}

void CSQLHelper::DeletePlan(const std::string& idx)
{
	safe_query("DELETE FROM Plans WHERE (ID == '%q')", idx.c_str());
}

void CSQLHelper::DeleteEvent(const std::string& idx)
{
	safe_query("DELETE FROM EventRules WHERE (EMID == '%q')", idx.c_str());
	safe_query("DELETE FROM EventMaster WHERE (ID == '%q')", idx.c_str());
}

//Argument, one or multiple devices separated by a semicolumn (;)
void CSQLHelper::DeleteDevices(const std::string& idx)
{
	std::vector<std::string> _idx;
	StringSplit(idx, ";", _idx);
	if (_idx.empty())
		return;
	std::set<std::tuple<std::string, std::string, std::string>> removeddevices;
#ifdef ENABLE_PYTHON
	for (const auto &str : _idx)
	{
		_log.Debug(DEBUG_SQL, "CSQLHelper::DeleteDevices: ID: %s", str.c_str());
		std::vector<std::vector<std::string> > result;
		result = safe_query("SELECT HardwareID, DeviceID, Unit FROM DeviceStatus WHERE (ID == '%q')", str.c_str());
		if (!result.empty())
		{
			std::vector<std::string> sd = result[0];
			std::string HwID = sd[0];
			std::string DeviceID = sd[1];
			std::string Unit = sd[2];
			CDomoticzHardwareBase *pHardware = m_mainworker.GetHardwareByIDType(HwID, HTYPE_PythonPlugin);
			if (pHardware != nullptr)
			{
				removeddevices.insert(std::make_tuple(HwID, DeviceID, Unit));
			}
		}
	}
#endif
	{
		//Avoid mutex deadlock here
		std::lock_guard<std::timed_mutex> l(m_sqlQueryMutex);

		char* errorMessage;
		sqlite3_exec(m_dbase, "BEGIN TRANSACTION", nullptr, nullptr, &errorMessage);

		for (const auto &str : _idx)
		{
			safe_exec_no_return("DELETE FROM LightingLog WHERE (DeviceRowID == '%q')", str.c_str());
			safe_exec_no_return("DELETE FROM LightSubDevices WHERE (ParentID == '%q')", str.c_str());
			safe_exec_no_return("DELETE FROM LightSubDevices WHERE (DeviceRowID == '%q')", str.c_str());
			safe_exec_no_return("DELETE FROM Notifications WHERE (DeviceRowID == '%q')", str.c_str());
			safe_exec_no_return("DELETE FROM Rain WHERE (DeviceRowID == '%q')", str.c_str());
			safe_exec_no_return("DELETE FROM Rain_Calendar WHERE (DeviceRowID == '%q')", str.c_str());
			safe_exec_no_return("DELETE FROM Temperature WHERE (DeviceRowID == '%q')", str.c_str());
			safe_exec_no_return("DELETE FROM Temperature_Calendar WHERE (DeviceRowID == '%q')", str.c_str());
			safe_exec_no_return("DELETE FROM Timers WHERE (DeviceRowID == '%q')", str.c_str());
			safe_exec_no_return("DELETE FROM SetpointTimers WHERE (DeviceRowID == '%q')", str.c_str());
			safe_exec_no_return("DELETE FROM UV WHERE (DeviceRowID == '%q')", str.c_str());
			safe_exec_no_return("DELETE FROM UV_Calendar WHERE (DeviceRowID == '%q')", str.c_str());
			safe_exec_no_return("DELETE FROM Wind WHERE (DeviceRowID == '%q')", str.c_str());
			safe_exec_no_return("DELETE FROM Wind_Calendar WHERE (DeviceRowID == '%q')", str.c_str());
			safe_exec_no_return("DELETE FROM Meter WHERE (DeviceRowID == '%q')", str.c_str());
			safe_exec_no_return("DELETE FROM Meter_Calendar WHERE (DeviceRowID == '%q')", str.c_str());
			safe_exec_no_return("DELETE FROM MultiMeter WHERE (DeviceRowID == '%q')", str.c_str());
			safe_exec_no_return("DELETE FROM MultiMeter_Calendar WHERE (DeviceRowID == '%q')", str.c_str());
			safe_exec_no_return("DELETE FROM KWHStats WHERE (DeviceRowID == '%q')", str.c_str());
			safe_exec_no_return("DELETE FROM Percentage WHERE (DeviceRowID == '%q')", str.c_str());
			safe_exec_no_return("DELETE FROM Percentage_Calendar WHERE (DeviceRowID == '%q')", str.c_str());
			safe_exec_no_return("DELETE FROM Fan WHERE (DeviceRowID == '%q')", str.c_str());
			safe_exec_no_return("DELETE FROM Fan_Calendar WHERE (DeviceRowID == '%q')", str.c_str());
			safe_exec_no_return("DELETE FROM SceneDevices WHERE (DeviceRowID == '%q')", str.c_str());
			safe_exec_no_return("DELETE FROM DeviceToPlansMap WHERE (DeviceRowID == '%q')", str.c_str());
			safe_exec_no_return("DELETE FROM CamerasActiveDevices WHERE (DevSceneType==0) AND (DevSceneRowID == '%q')",
						str.c_str());
			safe_exec_no_return("DELETE FROM SharedDevices WHERE (DeviceRowID== '%q')", str.c_str());
			safe_exec_no_return("DELETE FROM PushLink WHERE (DeviceRowID== '%q')", str.c_str());
			//notify eventsystem device is no longer present
			uint64_t ullidx = std::stoull(str);
			m_mainworker.m_eventsystem.RemoveSingleState(ullidx, m_mainworker.m_eventsystem.REASON_DEVICE);
			//and now delete all records in the DeviceStatus table itself
			safe_exec_no_return("DELETE FROM DeviceStatus WHERE (ID == '%q')", str.c_str());
		}
		sqlite3_exec(m_dbase, "COMMIT TRANSACTION", nullptr, nullptr, &errorMessage);
	}
#ifdef ENABLE_PYTHON
	for (const auto& it : removeddevices)
	{
		int HwID = atoi(std::get<0>(it).c_str());
		std::string DeviceID = std::get<1>(it);
		int Unit = atoi(std::get<2>(it).c_str());
		// Notify plugin to sync plugins' device list
		CDomoticzHardwareBase* pHardware = m_mainworker.GetHardware(HwID);
		if (pHardware != nullptr && pHardware->HwdType == HTYPE_PythonPlugin)
		{
			_log.Debug(DEBUG_SQL, "CSQLHelper::DeleteDevices: Notifying plugin %u about deletion of device %u", HwID, Unit);
			Plugins::CPlugin* pPlugin = (Plugins::CPlugin*)pHardware;
			pPlugin->DeviceRemoved(DeviceID, Unit);
		}
	}
#endif

	m_notifications.ReloadNotifications();
}

//Argument, one or multiple devices separated by a semicolumn (;)
void CSQLHelper::DeleteScenes(const std::string& idx)
{
	std::vector<std::string> _idx;
	StringSplit(idx, ";", _idx);
	if (_idx.empty())
		return;
	{
		//Avoid mutex deadlock here
		std::lock_guard<std::timed_mutex> l(m_sqlQueryMutex);

		char* errorMessage;
		sqlite3_exec(m_dbase, "BEGIN TRANSACTION", nullptr, nullptr, &errorMessage);

		for (const auto &str : _idx)
		{
			safe_exec_no_return("DELETE FROM Scenes WHERE (ID == '%q')", str.c_str());
			safe_exec_no_return("DELETE FROM SceneDevices WHERE (SceneRowID == '%q')", str.c_str());
			safe_exec_no_return("DELETE FROM SceneTimers WHERE (SceneRowID == '%q')", str.c_str());
			safe_exec_no_return("DELETE FROM SceneLog WHERE (SceneRowID=='%q')", str.c_str());
			uint64_t ullidx = std::stoull(str);
			m_mainworker.m_eventsystem.RemoveSingleState(ullidx, m_mainworker.m_eventsystem.REASON_SCENEGROUP);
		}

		sqlite3_exec(m_dbase, "COMMIT TRANSACTION", nullptr, nullptr, &errorMessage);
	}

	m_notifications.ReloadNotifications();
}

void CSQLHelper::CheckAndUpdateDeviceOrder()
{
	std::vector<std::vector<std::string> > result;

	//Get All ID's where Order=0
	result = safe_query("SELECT ROWID FROM DeviceStatus WHERE ([Order]==0)");
	if (!result.empty())
	{
		for (const auto &sd : result)
		{
			safe_query("UPDATE DeviceStatus SET [Order] = (SELECT MAX([Order]) FROM DeviceStatus)+1 WHERE (ROWID == '%q')", sd[0].c_str());
		}
	}
}

void CSQLHelper::CheckAndUpdateSceneDeviceOrder()
{
	std::vector<std::vector<std::string> > result;

	//Get All ID's where Order=0
	result = safe_query("SELECT ROWID FROM SceneDevices WHERE ([Order]==0)");
	if (!result.empty())
	{
		for (const auto &sd : result)
		{
			safe_query("UPDATE SceneDevices SET [Order] = (SELECT MAX([Order]) FROM SceneDevices)+1 WHERE (ROWID == '%q')", sd[0].c_str());
		}
	}
}

void CSQLHelper::CleanupLightSceneLog()
{
	//cleanup the lighting log
	int nMaxDays = 30;
	GetPreferencesVar("LightHistoryDays", nMaxDays);

	char szDateEnd[40];
	time_t now = mytime(nullptr);
	struct tm tm1;
	localtime_r(&now, &tm1);

	time_t daybefore;
	struct tm tm2;
	constructTime(daybefore, tm2, tm1.tm_year + 1900, tm1.tm_mon + 1, tm1.tm_mday - nMaxDays, tm1.tm_hour, tm1.tm_min, 0, tm1.tm_isdst);
	sprintf(szDateEnd, "%04d-%02d-%02d %02d:%02d:00", tm2.tm_year + 1900, tm2.tm_mon + 1, tm2.tm_mday, tm2.tm_hour, tm2.tm_min);

	safe_query("DELETE FROM LightingLog WHERE (Date<'%q')", szDateEnd);
	safe_query("DELETE FROM SceneLog WHERE (Date<'%q')", szDateEnd);
}

bool CSQLHelper::DoesSceneByNameExits(const std::string& SceneName)
{
	std::vector<std::vector<std::string> > result;

	//Get All ID's where Order=0
	result = safe_query("SELECT ID FROM Scenes WHERE (Name=='%q')", SceneName.c_str());
	return (!result.empty());
}

void CSQLHelper::CheckSceneStatusWithDevice(const std::string& DevIdx)
{
	std::stringstream s_str(DevIdx);
	uint64_t idxll;
	s_str >> idxll;
	return CheckSceneStatusWithDevice(idxll);
}

void CSQLHelper::CheckSceneStatusWithDevice(const uint64_t DevIdx)
{
	std::vector<std::vector<std::string> > result;

	result = safe_query("SELECT SceneRowID FROM SceneDevices WHERE (DeviceRowID == %" PRIu64 ")", DevIdx);
	for (const auto &sd : result)
	{
		CheckSceneStatus(sd[0]);
	}
}

void CSQLHelper::CheckSceneStatus(const std::string& Idx)
{
	uint64_t idxll = std::stoull(Idx);
	return CheckSceneStatus(idxll);
}

void CSQLHelper::CheckSceneStatus(const uint64_t Idx)
{
	std::vector<std::vector<std::string> > result;

	result = safe_query("SELECT nValue FROM Scenes WHERE (ID == %" PRIu64 ")", Idx);
	if (result.empty())
		return; //not found

	unsigned char orgValue = (unsigned char)atoi(result[0][0].c_str());
	unsigned char newValue = orgValue;

	result = safe_query("SELECT a.ID, a.DeviceID, a.Unit, a.Type, a.SubType, a.SwitchType, a.nValue, a.sValue FROM DeviceStatus AS a, SceneDevices as b WHERE (a.ID == b.DeviceRowID) AND (b.SceneRowID == %" PRIu64 ")",
		Idx);
	if (result.empty())
		return; //no devices in scene

	std::vector<bool> _DeviceStatusResults;

	for (const auto &sd : result)
	{
		int nValue = atoi(sd[6].c_str());
		std::string sValue = sd[7];
		//unsigned char Unit=atoi(sd[2].c_str());
		unsigned char dType = atoi(sd[3].c_str());
		unsigned char dSubType = atoi(sd[4].c_str());
		_eSwitchType switchtype = (_eSwitchType)atoi(sd[5].c_str());

		std::string lstatus;
		int llevel = 0;
		bool bHaveDimmer = false;
		bool bHaveGroupCmd = false;
		int maxDimLevel = 0;

		GetLightStatus(dType, dSubType, switchtype, nValue, sValue, lstatus, llevel, bHaveDimmer, maxDimLevel, bHaveGroupCmd);
		_DeviceStatusResults.push_back(IsLightSwitchOn(lstatus));
	}

	//Check if all on/off
	size_t totOn = 0;
	size_t totOff = 0;

	for (const auto &r : _DeviceStatusResults)
	{
		if (r == true)
			totOn++;
		else
			totOff++;
	}
	if (totOn == _DeviceStatusResults.size())
	{
		//All are on
		newValue = 1;
	}
	else if (totOff == _DeviceStatusResults.size())
	{
		//All are Off
		newValue = 0;
	}
	else
	{
		//Some are on, some are off
		newValue = 2;
	}
	if (newValue != orgValue)
	{
		//Set new Scene status
		safe_query("UPDATE Scenes SET nValue=%d WHERE (ID == %" PRIu64 ")",
			int(newValue), Idx);
		if (m_bEnableEventSystem)  // Only when eventSystem is active
			m_mainworker.m_eventsystem.GetCurrentScenesGroups();
	}
}

void CSQLHelper::DeleteDateRange(const char *ID, const std::string &fromDate, const std::string &toDate)
{
	std::vector<std::vector<std::string>> result;
	result = safe_query("SELECT Type,SubType FROM DeviceStatus WHERE (ID==%q)", ID);
	if (result.empty())
		return;

	const std::vector<std::string> historyTables{
		"Rain",		 "Wind",	  "UV",		 "Temperature",		 "Meter",	   "MultiMeter",	  "Percentage",		 "Fan",
		"Rain_Calendar", "Wind_Calendar", "UV_Calendar", "Temperature_Calendar", "Meter_Calendar", "MultiMeter_Calendar", "Percentage_Calendar", "Fan_Calendar"
	};

	for (const auto &historyTable : historyTables)
	{
		safe_query("DELETE FROM %q WHERE (DeviceRowID=='%q') AND (Date>='%q') AND (Date<='%q')", historyTable.c_str(), ID, fromDate.c_str(), toDate.c_str() );
		_log.Debug(DEBUG_SQL, "CSQLHelper::DeleteDateRange; delete from %s with idx: %s and Date >= %s and date <= %s" , historyTable.c_str(), std::string(ID).c_str(), fromDate.c_str(), toDate.c_str() );
	}
}

void CSQLHelper::DeleteDataPoint(const char* ID, const std::string& Date)
{
	std::string sDataEnd = Date;
	if (Date.find(':') != std::string::npos)
	{
		time_t now = mytime(nullptr);
		struct tm tLastUpdate;
		localtime_r(&now, &tLastUpdate);

		time_t cEndTime;
		ParseSQLdatetime(cEndTime, tLastUpdate, Date, tLastUpdate.tm_isdst);
		tLastUpdate.tm_min += 2;
		sDataEnd = std_format("%04d-%02d-%02d %02d:%02d:%02d", tLastUpdate.tm_year + 1900, tLastUpdate.tm_mon + 1, tLastUpdate.tm_mday, tLastUpdate.tm_hour, tLastUpdate.tm_min, tLastUpdate.tm_sec);
	}
	DeleteDateRange(ID, Date, sDataEnd);
}

void CSQLHelper::AddTaskItem(const _tTaskItem& tItem, const bool cancelItem)
{
	std::lock_guard<std::mutex> l(m_background_task_mutex);

	// Check if an event for the same device is already in queue, and if so, replace it
	_log.Debug(DEBUG_SQL, "SQLH AddTask: Request to add task: idx=%" PRIu64 ", DelayTime=%f, Command='%s', Level=%d, Color='%s', RelatedEvent='%s'", tItem._idx, tItem._DelayTime, tItem._command.c_str(), tItem._level, tItem._Color.toString().c_str(), tItem._relatedEvent.c_str());
	// Remove any previous task linked to the same device

	if (
		(tItem._ItemType == TITEM_SWITCHCMD_EVENT) ||
		(tItem._ItemType == TITEM_SWITCHCMD_SCENE) ||
		(tItem._ItemType == TITEM_UPDATEDEVICE) ||
		(tItem._ItemType == TITEM_SET_VARIABLE)
		)
	{
		auto itt = m_background_task_queue.begin();
		while (itt != m_background_task_queue.end())
		{
			_log.Debug(DEBUG_SQL, "SQLH AddTask: Comparing with item in queue: idx=%" PRIu64 ", DelayTime=%f, Command='%s', Level=%d, Color='%s', RelatedEvent='%s'", itt->_idx, itt->_DelayTime, itt->_command.c_str(), itt->_level, itt->_Color.toString().c_str(), itt->_relatedEvent.c_str());
			if (itt->_idx == tItem._idx && itt->_ItemType == tItem._ItemType)
			{
				float iDelayDiff = tItem._DelayTime - itt->_DelayTime;
				if (iDelayDiff < (1. / timer_resolution_hz / 2))
				{
					_log.Debug(DEBUG_SQL, "SQLH AddTask: => Already present. Cancelling previous task item");
					itt = m_background_task_queue.erase(itt);
				}
				else
					++itt;
			}
			else
				++itt;
		}
	}
	// _log.Log(LOG_NORM, "=> Adding new task item");
	if (!cancelItem)
		m_background_task_queue.push_back(tItem);
}

void CSQLHelper::EventsGetTaskItems(std::vector<_tTaskItem>& currentTasks)
{
	std::lock_guard<std::mutex> l(m_background_task_mutex);

	currentTasks.clear();

	std::copy(m_background_task_queue.begin(), m_background_task_queue.end(), std::back_inserter(currentTasks));
}

bool CSQLHelper::RestoreDatabase(const std::string& dbase)
{
	_log.Log(LOG_STATUS, "Restore Database: Starting...");
	//write file to disk
	std::string fpath;
#ifdef WIN32
	size_t bpos = m_dbase_name.rfind('\\');
#else
	size_t bpos = m_dbase_name.rfind('/');
#endif
	if (bpos != std::string::npos)
		fpath = m_dbase_name.substr(0, bpos + 1);
#ifdef WIN32
	std::string outputfile = fpath + "restore.db";
#else
	std::string outputfile = "/tmp/restore.db";
#endif
	std::ofstream outfile;
	outfile.open(outputfile.c_str(), std::ios::out | std::ios::binary | std::ios::trunc);
	if (!outfile.is_open())
	{
		_log.Log(LOG_ERROR, "Restore Database: Could not open backup file for writing!");
		return false;
	}
	outfile << dbase;
	outfile.flush();
	outfile.close();
	//check if we can open the database (check if valid)
	sqlite3 *dbase_restore = nullptr;
	int rc = sqlite3_open(outputfile.c_str(), &dbase_restore);
	if (rc)
	{
		_log.Log(LOG_ERROR, "Restore Database: Could not open SQLite3 database: %s", sqlite3_errmsg(dbase_restore));
		sqlite3_close(dbase_restore);
		return false;
	}
	if (dbase_restore == nullptr)
		return false;
	//could still be not valid
	std::stringstream ss;
	ss << "SELECT sValue FROM Preferences WHERE (Key='DB_Version')";
	sqlite3_stmt* statement;
	if (sqlite3_prepare_v2(dbase_restore, ss.str().c_str(), -1, &statement, nullptr) != SQLITE_OK)
	{
		_log.Log(LOG_ERROR, "Restore Database: Seems this is not our database, or it is corrupted!");
		sqlite3_close(dbase_restore);
		return false;
	}
	OptimizeDatabase(dbase_restore);
	sqlite3_close(dbase_restore);
	//we have a valid database!
	std::remove(outputfile.c_str());

	StopThread();

	//stop database
	sqlite3_close(m_dbase);
	m_dbase = nullptr;
	std::ofstream outfile2;
	outfile2.open(m_dbase_name.c_str(), std::ios::out | std::ios::binary | std::ios::trunc);
	if (!outfile2.is_open())
	{
		_log.Log(LOG_ERROR, "Restore Database: Could not open backup file for writing!");
		return false;
	}
	outfile2 << dbase;
	outfile2.flush();
	outfile2.close();
	//change ownership
#ifndef WIN32
	struct stat info;
	if (stat(m_dbase_name.c_str(), &info) == 0)
	{
		struct passwd* pw = getpwuid(info.st_uid);
		int ret = chown(m_dbase_name.c_str(), pw->pw_uid, pw->pw_gid);
		if (ret != 0)
		{
			_log.Log(LOG_ERROR, "Restore Database: Could not set database ownership (chown returned an error!)");
		}
	}
#endif
	if (!OpenDatabase())
	{
		_log.Log(LOG_ERROR, "Restore Database: Error opening new database!");
		return false;
	}
	//Cleanup the database
	VacuumDatabase();
	_log.Log(LOG_STATUS, "Restore Database: Succeeded!");
	return true;
}

bool CSQLHelper::CopyFileBinary(const std::string& src, const std::string& dst)
{
	std::ifstream in(src, std::ios::binary);
	std::ofstream out(dst, std::ios::binary | std::ios::trunc);
	if (!in.is_open() || !out.is_open())
		return false;
	constexpr std::size_t kBufSize = 65536;
	char buf[kBufSize];
	while (in)
	{
		in.read(buf, kBufSize);
		std::streamsize bytesRead = in.gcount();
		if (bytesRead > 0)
			out.write(buf, bytesRead);
	}
	out.flush();
	return !in.bad() && out.good();
}

bool CSQLHelper::RestoreDatabaseFromFile(const std::string& sourceFilePath)
{
	_log.Log(LOG_STATUS, "Restore Database: Starting...");

	// 1. Validate that the source file is a valid Domoticz SQLite database
	sqlite3* dbase_restore = nullptr;
	int rc = sqlite3_open(sourceFilePath.c_str(), &dbase_restore);
	if (rc)
	{
		_log.Log(LOG_ERROR, "Restore Database: Could not open source file: %s", sqlite3_errmsg(dbase_restore));
		sqlite3_close(dbase_restore);
		return false;
	}
	if (dbase_restore == nullptr)
	{
		_log.Log(LOG_ERROR, "Restore Database: Source file handle is null!");
		return false;
	}

	sqlite3_stmt* statement = nullptr;
	rc = sqlite3_prepare_v2(dbase_restore,
		"SELECT sValue FROM Preferences WHERE (Key='DB_Version')", -1, &statement, nullptr);
	bool validDomoticzDatabase = (rc == SQLITE_OK) && (sqlite3_step(statement) == SQLITE_ROW);
	sqlite3_finalize(statement);
	statement = nullptr;
	if (validDomoticzDatabase)
	{
		rc = sqlite3_prepare_v2(dbase_restore,
			"SELECT 1 FROM sqlite_master WHERE type='table' AND name IN ('Preferences','DeviceStatus') GROUP BY type HAVING COUNT(DISTINCT name)=2",
			-1, &statement, nullptr);
		validDomoticzDatabase = (rc == SQLITE_OK) && (sqlite3_step(statement) == SQLITE_ROW);
		sqlite3_finalize(statement);
	}
	sqlite3_close(dbase_restore);

	if (!validDomoticzDatabase)
	{
		_log.Log(LOG_ERROR, "Restore Database: Not a valid Domoticz database!");
		return false;
	}
	_log.Log(LOG_STATUS, "Restore Database: Source file validated OK.");

	// Opening runs the upgrade steps on the restored content, which can throw.
	// Treat that as a failed open so the rollback still happens.
	auto tryOpenDatabase = [this]() {
		try
		{
			if (OpenDatabase())
				return true;
		}
		catch (const std::exception& e)
		{
			_log.Log(LOG_ERROR, "Restore Database: Exception while opening the database: %s", e.what());
		}
		sqlite3_close(m_dbase);
		m_dbase = nullptr;
		return false;
	};

	// 2. Capture original file ownership before closing the database
#ifndef WIN32
	uid_t original_uid = 0;
	gid_t original_gid = 0;
	bool has_ownership = false;
	{
		struct stat info;
		if (stat(m_dbase_name.c_str(), &info) == 0)
		{
			original_uid = info.st_uid;
			original_gid = info.st_gid;
			has_ownership = true;
		}
	}
#endif

	// 3. Stop the background thread
	StopThread();

	// 4. Close the current database handle
	sqlite3_close(m_dbase);
	m_dbase = nullptr;

	// 5. Create a safety backup of the current database for rollback. This must
	//    happen after the close: until then recent changes can still be in the
	//    write-ahead log instead of in the database file.
	const std::string backupPath = m_dbase_name + ".pre-restore";
	if (!CopyFileBinary(m_dbase_name, backupPath))
	{
		_log.Log(LOG_ERROR, "Restore Database: Could not create pre-restore backup! Aborting to prevent data loss.");
		std::remove(backupPath.c_str());
		tryOpenDatabase(); // Also restarts background thread
		return false;
	}

	// The backup is the only copy of the old database, so it is only removed
	// once it has been copied back
	auto rollback = [this, &backupPath]() {
		if (CopyFileBinary(backupPath, m_dbase_name))
			std::remove(backupPath.c_str());
		else
			_log.Log(LOG_ERROR, "Restore Database: Rollback copy failed! The previous database is kept as: %s", backupPath.c_str());
	};

	// 6. Copy the source file to the database location using buffered I/O
	//    (64 KB buffer — never loads the entire file into memory)
	_log.Log(LOG_STATUS, "Restore Database: Copying to database location...");
	if (!CopyFileBinary(sourceFilePath, m_dbase_name))
	{
		_log.Log(LOG_ERROR, "Restore Database: Write error while copying database file! Attempting rollback...");
		rollback();
		tryOpenDatabase(); // Also restarts background thread
		return false;
	}

	// 7. Restore original file ownership on Linux/macOS
#ifndef WIN32
	if (has_ownership)
	{
		if (chown(m_dbase_name.c_str(), original_uid, original_gid) != 0)
		{
			_log.Log(LOG_ERROR, "Restore Database: Could not set database ownership (chown returned an error!)");
		}
	}
#endif

	// 8. Reopen the database
	if (!tryOpenDatabase())
	{
		_log.Log(LOG_ERROR, "Restore Database: Error opening new database! Attempting rollback...");
		rollback();
		if (!tryOpenDatabase()) // Also restarts background thread
			_log.Log(LOG_ERROR, "Restore Database: CRITICAL - Cannot recover database!");
		return false;
	}

	// 9. Clean up — skip VACUUM here as it rewrites the entire database file
	//    and can take a very long time for large databases. The next scheduled
	//    backup will produce a compacted copy anyway.
	//VacuumDatabase();

	std::remove(backupPath.c_str());
	_log.Log(LOG_STATUS, "Restore Database: Succeeded!");
	return true;
}

bool CSQLHelper::BackupDatabase(const std::string& OutputFile)
{
	if (!m_dbase)
		return false; //database not open!

	int rc;
	sqlite3* pFile;
	sqlite3_backup* pBackup;

	// Lightweight optimization — no VACUUM (too expensive for large databases
	// and redundant since the backup API creates a compacted copy)
	{
		std::lock_guard<std::timed_mutex> l(m_sqlQueryMutex);
		sqlite3_exec(m_dbase, "PRAGMA optimize;", nullptr, nullptr, nullptr);
	}

	// Open the backup destination file
	rc = sqlite3_open(OutputFile.c_str(), &pFile);
	if (rc != SQLITE_OK)
	{
		_log.Log(LOG_ERROR, "SQLHelper: Cannot open backup destination: %s", OutputFile.c_str());
		return false;
	}

	// Initialize backup — must hold mutex while accessing m_dbase
	{
		std::lock_guard<std::timed_mutex> l(m_sqlQueryMutex);
		pBackup = sqlite3_backup_init(pFile, "main", m_dbase, "main");
	}

	if (!pBackup)
	{
		_log.Log(LOG_ERROR, "SQLHelper: sqlite3_backup_init failed: %s", sqlite3_errmsg(pFile));
		sqlite3_close(pFile);
		return false;
	}

	time_t startTime = time(nullptr);
	constexpr int BACKUP_TIMEOUT_SECONDS = 10 * 60; // 10 minutes for large databases

	// Each iteration copies 256 database pages.
	// Mutex is held only during each step, allowing other queries between steps.
	do {
		{
			std::lock_guard<std::timed_mutex> l(m_sqlQueryMutex);
			rc = sqlite3_backup_step(pBackup, 256);
		}

		if (rc == SQLITE_BUSY || rc == SQLITE_LOCKED)
		{
			sqlite3_sleep(100);
			time_t actTime = time(nullptr);
			if (actTime - startTime > BACKUP_TIMEOUT_SECONDS)
			{
				_log.Log(LOG_ERROR, "SQLHelper: Backup timeout after %d seconds!", BACKUP_TIMEOUT_SECONDS);
				break;
			}
		}
	} while (rc == SQLITE_OK || rc == SQLITE_BUSY || rc == SQLITE_LOCKED);

	// Release resources allocated by backup_init()
	sqlite3_backup_finish(pBackup);

	rc = sqlite3_errcode(pFile);
	sqlite3_close(pFile);

	if (rc != SQLITE_OK)
	{
		// Remove the partial backup file so callers are not left with a
		// corrupt or incomplete file on disk.
		std::remove(OutputFile.c_str());
	}
	return (rc == SQLITE_OK);
}

uint64_t CSQLHelper::UpdateValueLighting2GroupCmd(const int HardwareID, const char* ID, const unsigned char unit,
	const unsigned char devType, const unsigned char subType,
	const unsigned char signallevel, const unsigned char batterylevel,
	const int nValue, const char* sValue,
	std::string& devname,
	const bool bUseOnOffAction,
	const char* User
	)
{
	// We only have to update all others units within the ID group. If the current unit does not have the same value,
	// it will be updated too. The reason we choose the UpdateValue is the propagation of the change to all units involved, including LogUpdate.

	uint64_t devRowIndex = -1;
	typedef std::vector<std::vector<std::string> > VectorVectorString;

	VectorVectorString result = safe_query("SELECT Unit FROM DeviceStatus WHERE ((DeviceID=='%q') AND (Type==%d) AND (SubType==%d) AND (nValue!=%d))",
		ID,
		pTypeLighting2,
		subType,
		nValue);

	for (const auto &unit : result)
	{
		unsigned char theUnit = atoi(unit[0].c_str()); // get the unit value
		devRowIndex = UpdateValue(HardwareID, 0, ID, theUnit, devType, subType, signallevel, batterylevel, nValue, sValue, devname, bUseOnOffAction, User);
	}
	return devRowIndex;
}

void CSQLHelper::Lighting2GroupCmd(const std::string& ID, const unsigned char subType, const unsigned char GroupCmd)
{
	std::string sLastUpdate = TimeToString(nullptr, TF_DateTime);
	safe_query("UPDATE DeviceStatus SET nValue='%d', sValue='%q', LastUpdate='%q' WHERE (DeviceID=='%q') And (Type==%d) And (SubType==%d) And (nValue!=%d)",
		GroupCmd,
		"OFF",
		sLastUpdate.c_str(),
		ID.c_str(),
		pTypeLighting2,
		subType,
		GroupCmd);
}

uint64_t CSQLHelper::UpdateValueHomeConfortGroupCmd(const int HardwareID, const char* ID, const unsigned char unit,
	const unsigned char devType, const unsigned char subType,
	const unsigned char signallevel, const unsigned char batterylevel,
	const int nValue, const char* sValue,
	std::string& devname,
	const bool bUseOnOffAction,
	const char* User)
{
	// We only have to update all others units within the ID group. If the current unit does not have the same value,
	// it will be updated too. The reason we choose the UpdateValue is the propagation of the change to all units involved, including LogUpdate.

	uint64_t devRowIndex = -1;
	typedef std::vector<std::vector<std::string> > VectorVectorString;

	VectorVectorString result = safe_query("SELECT Unit FROM DeviceStatus WHERE ((DeviceID=='%q') AND (Type==%d) AND (SubType==%d) AND (nValue!=%d))",
		ID,
		pTypeHomeConfort,
		subType,
		nValue);

	for (const auto &unit : result)
	{
		unsigned char theUnit = atoi(unit[0].c_str()); // get the unit value
		devRowIndex = UpdateValue(HardwareID, 0, ID, theUnit, devType, subType, signallevel, batterylevel, nValue, sValue, devname, bUseOnOffAction, User);
	}
	return devRowIndex;
}

void CSQLHelper::HomeConfortGroupCmd(const std::string& ID, const unsigned char subType, const unsigned char GroupCmd)
{
	std::string sLastUpdate = TimeToString(nullptr, TF_DateTime);
	safe_query("UPDATE DeviceStatus SET nValue='%d', sValue='%q', LastUpdate='%q' WHERE (DeviceID=='%q') And (Type==%d) And (SubType==%d) And (nValue!=%d)",
		GroupCmd,
		"OFF",
		sLastUpdate.c_str(),
		ID.c_str(),
		pTypeHomeConfort,
		subType,
		GroupCmd);
}

void CSQLHelper::GeneralSwitchGroupCmd(const std::string& ID, const unsigned char subType, const unsigned char GroupCmd)
{
	safe_query("UPDATE DeviceStatus SET nValue = %d WHERE (DeviceID=='%q') And (Type==%d) And (SubType==%d)", GroupCmd, ID.c_str(), pTypeGeneralSwitch, subType);
}

void CSQLHelper::SetUnitsAndScale()
{
	//Wind
	if (m_windunit == WINDUNIT_MS)
	{
		m_windsign = "m/s";
		m_windscale = 0.1F;
	}
	else if (m_windunit == WINDUNIT_KMH)
	{
		m_windsign = "km/h";
		m_windscale = 0.36F;
	}
	else if (m_windunit == WINDUNIT_MPH)
	{
		m_windsign = "mph";
		m_windscale = 0.223693629205F;
	}
	else if (m_windunit == WINDUNIT_Knots)
	{
		m_windsign = "kn";
		m_windscale = 0.1943844492457398F;
	}
	else if (m_windunit == WINDUNIT_Beaufort)
	{
		m_windsign = "bf";
		m_windscale = 1;
	}

	//Temp
	if (m_tempunit == TEMPUNIT_C)
	{
		m_tempsign = "C";
		m_tempscale = 1.0F;
	}
	else if (m_tempunit == TEMPUNIT_F)
	{
		m_tempsign = "F";
		m_tempscale = 1.0F; // *1.8 + 32
	}

	if (m_weightunit == WEIGHTUNIT_KG)
	{
		m_weightsign = "kg";
		m_weightscale = 1.0F;
	}
	else if (m_weightunit == WEIGHTUNIT_LB)
	{
		m_weightsign = "lb";
		m_weightscale = 2.20462F;
	}
	GetPreferencesVar("Currency", m_currencysign);
}

bool CSQLHelper::HandleOnOffAction(const bool bIsOn, const std::string& OnAction, const std::string& OffAction)
{
	if (bIsOn)
		_log.Debug(DEBUG_SQL, "SQLH HandleOnOffAction: OnAction:%s", OnAction.c_str());
	else
		_log.Debug(DEBUG_SQL, "SQLH HandleOnOffAction: OffAction:%s", OffAction.c_str());

	if (bIsOn)
	{
		if (OnAction.empty())
			return true;

		if ((OnAction.find("http://") == 0) || (OnAction.find("https://") == 0))
		{
			AddTaskItem(_tTaskItem::GetHTTPPage(0.2F, OnAction, "SwitchActionOn"));
		}
		else if (OnAction.find("script://") == 0)
		{
			//Execute possible script
			if (OnAction.find("../") != std::string::npos)
			{
				_log.Log(LOG_ERROR, "SQLHelper: Invalid script location! '%s'", OnAction.c_str());
				return false;
			}

			std::string scriptname = OnAction.substr(9);
#if !defined WIN32
			if (scriptname.find('/') != 0)
				scriptname = szUserDataFolder + "scripts/" + scriptname;
#endif
			std::string scriptparams;
			//Add parameters
			size_t pindex = scriptname.find(' ');
			if (pindex != std::string::npos)
			{
				scriptparams = scriptname.substr(pindex + 1);
				scriptname = scriptname.substr(0, pindex);
			}
			if (file_exist(scriptname.c_str()))
			{
				AddTaskItem(_tTaskItem::ExecuteScript(0.2F, scriptname, scriptparams));
			}
			else
				_log.Log(LOG_ERROR, "SQLHelper: Error script not found '%s'", scriptname.c_str());
		}
		return true;
	}

	//Off action
	if (OffAction.empty())
		return true;

	if ((OffAction.find("http://") == 0) || (OffAction.find("https://") == 0))
	{
		AddTaskItem(_tTaskItem::GetHTTPPage(0.2F, OffAction, "SwitchActionOff"));
	}
	else if (OffAction.find("script://") == 0)
	{
		//Execute possible script
		if (OffAction.find("../") != std::string::npos)
		{
			_log.Log(LOG_ERROR, "SQLHelper: Invalid script location! '%s'", OffAction.c_str());
			return false;
		}

		std::string scriptname = OffAction.substr(9);
#if !defined WIN32
		if (scriptname.find('/') != 0)
			scriptname = szUserDataFolder + "scripts/" + scriptname;
#endif
		std::string scriptparams;
		size_t pindex = scriptname.find(' ');
		if (pindex != std::string::npos)
		{
			scriptparams = scriptname.substr(pindex + 1);
			scriptname = scriptname.substr(0, pindex);
		}
		if (file_exist(scriptname.c_str()))
		{
			AddTaskItem(_tTaskItem::ExecuteScript(0.2F, scriptname, scriptparams));
		}
	}
	return true;
}

//Executed every hour
void CSQLHelper::CheckBatteryLow()
{
	int iBatteryLowLevel = 0;
	GetPreferencesVar("BatteryLowNotification", iBatteryLowLevel);
	if (iBatteryLowLevel == 0)
		return;//disabled

	std::vector<std::vector<std::string> > result;
	result = safe_query("SELECT ID,Name, BatteryLevel FROM DeviceStatus WHERE (Used!=0 AND BatteryLevel<%d AND BatteryLevel!=255)", iBatteryLowLevel);
	if (result.empty())
		return;

	time_t now = mytime(nullptr);
	struct tm stoday;
	localtime_r(&now, &stoday);

	//check if last batterylow_notification is not sent today and if true, send notification
	for (const auto &sd : result)
	{
		uint64_t ulID = std::stoull(sd[0]);
		bool bDoSend = true;
		auto sitt = m_batterylowlastsend.find(ulID);
		if (sitt != m_batterylowlastsend.end())
		{
			bDoSend = (stoday.tm_mday != sitt->second);
		}
		if (bDoSend)
		{
			char szTmp[300];
			int batlevel = atoi(sd[2].c_str());
			if (batlevel == 0)
				sprintf(szTmp, "Battery Low: %s (Level: Low)", sd[1].c_str());
			else
				sprintf(szTmp, "Battery Low: %s (Level: %d %%)", sd[1].c_str(), batlevel);
			m_notifications.SendMessageEx(0, std::string(""), NOTIFYALL, std::string(""), szTmp, szTmp, std::string(""), 1, std::string(""), true);
			m_batterylowlastsend[ulID] = stoday.tm_mday;
		}
	}
}

//Executed every hour
void CSQLHelper::CheckDeviceTimeout()
{
	int TimeoutCheckInterval = 1;
	GetPreferencesVar("SensorTimeoutNotification", TimeoutCheckInterval);

	if (TimeoutCheckInterval == 0)
		return;
	m_sensortimeoutcounter += 1;
	if (m_sensortimeoutcounter < TimeoutCheckInterval)
		return;
	m_sensortimeoutcounter = 0;

	int SensorTimeOut = 60;
	GetPreferencesVar("SensorTimeout", SensorTimeOut);
	time_t now = mytime(nullptr);
	struct tm stoday;
	localtime_r(&now, &stoday);
	now -= (SensorTimeOut * 60);
	struct tm ltime;
	localtime_r(&now, &ltime);

	std::vector<std::vector<std::string> > result;
	result = safe_query(
		"SELECT ID, Name, LastUpdate FROM DeviceStatus WHERE (Used!=0 AND LastUpdate<='%04d-%02d-%02d %02d:%02d:%02d' "
		"AND Type!=%d AND Type!=%d AND Type!=%d AND Type!=%d AND Type!=%d AND Type!=%d AND Type!=%d AND Type!=%d AND Type!=%d "
		"AND Type!=%d AND Type!=%d AND Type!=%d AND Type!=%d AND Type!=%d AND Type!=%d AND Type!=%d AND Type!=%d AND Type!=%d AND Type!=%d AND Type!=%d AND Type!=%d AND Type!=%d AND Type!=%d AND Type!=%d) "
		"ORDER BY Name COLLATE NOCASE ASC",
		ltime.tm_year + 1900, ltime.tm_mon + 1, ltime.tm_mday, ltime.tm_hour, ltime.tm_min, ltime.tm_sec,
		pTypeLighting1,
		pTypeLighting2,
		pTypeLighting3,
		pTypeLighting4,
		pTypeLighting5,
		pTypeLighting6,
		pTypeFan,
		pTypeRadiator1,
		pTypeColorSwitch,
		pTypeSecurity1,
		pTypeCurtain,
		pTypeBlinds,
		pTypeRFY,
		pTypeChime,
		pTypeThermostat2,
		pTypeThermostat3,
		pTypeThermostat4,
		pTypeRemote,
		pTypeGeneralSwitch,
		pTypeHomeConfort,
		pTypeFS20,
		pTypeHunter,
		pTypeDDxxxx,
		pTypeHoneywell_AL
	);
	if (result.empty())
		return;

	//check if last timeout_notification is not sent today and if true, send notification
	for (const auto &sd : result)
	{
		uint64_t ulID = std::stoull(sd[0]);
		bool bDoSend = true;
		auto sitt = m_timeoutlastsend.find(ulID);
		if (sitt != m_timeoutlastsend.end())
		{
			bDoSend = (stoday.tm_mday != sitt->second);
		}
		if (bDoSend)
		{
			char szTmp[300];
			sprintf(szTmp, "Sensor Timeout: %s, Last Received: %s", sd[1].c_str(), sd[2].c_str());
			m_notifications.SendMessageEx(0, std::string(""), NOTIFYALL, std::string(""), szTmp, szTmp, std::string(""), 1, std::string(""), true);
			m_timeoutlastsend[ulID] = stoday.tm_mday;
		}
	}
}

void CSQLHelper::FixDaylightSavingTableSimple(const std::string& TableName)
{
	std::vector<std::vector<std::string> > result;

	result = safe_query("SELECT t.RowID, u.RowID, t.Date FROM %s as t, %s as u WHERE (t.[Date] == u.[Date]) AND (t.[DeviceRowID] == u.[DeviceRowID]) AND (t.[RowID] != u.[RowID]) ORDER BY t.[RowID]",
		TableName.c_str(),
		TableName.c_str());
	if (!result.empty())
	{
		std::stringstream sstr;
		unsigned long ID1;
		unsigned long ID2;
		for (const auto &sd : result)
		{
			sstr.clear();
			sstr.str("");
			sstr << sd[0];
			sstr >> ID1;
			sstr.clear();
			sstr.str("");
			sstr << sd[1];
			sstr >> ID2;
			if (ID2 > ID1)
			{
				std::string szDate = sd[2];
				std::vector<std::vector<std::string> > result2;
				result2 = safe_query("SELECT date('%q','+1 day')",
					szDate.c_str());

				std::string szDateNew = result2[0][0];

				//Check if Date+1 exists, if yes, remove current double value
				result2 = safe_query("SELECT RowID FROM %s WHERE (Date='%q') AND (RowID=='%q')",
					TableName.c_str(), szDateNew.c_str(), sd[1].c_str());
				if (!result2.empty())
				{
					//Delete row
					safe_query("DELETE FROM %s WHERE (RowID=='%q')", TableName.c_str(), sd[1].c_str());
				}
				else
				{
					//Update date
					safe_query("UPDATE %s SET Date='%q' WHERE (RowID=='%q')", TableName.c_str(), szDateNew.c_str(), sd[1].c_str());
				}
			}
		}
	}
}

void CSQLHelper::FixDaylightSaving()
{
	//First the easy tables
	FixDaylightSavingTableSimple("Fan_Calendar");
	FixDaylightSavingTableSimple("Percentage_Calendar");
	FixDaylightSavingTableSimple("Rain_Calendar");
	FixDaylightSavingTableSimple("Temperature_Calendar");
	FixDaylightSavingTableSimple("UV_Calendar");
	FixDaylightSavingTableSimple("Wind_Calendar");

	//Meter_Calendar
	std::vector<std::vector<std::string> > result;

	result = safe_query("SELECT t.RowID, u.RowID, t.Value, u.Value, t.Date from Meter_Calendar as t, Meter_Calendar as u WHERE (t.[Date] == u.[Date]) AND (t.[DeviceRowID] == u.[DeviceRowID]) AND (t.[RowID] != u.[RowID]) ORDER BY t.[RowID]");
	if (!result.empty())
	{
		std::stringstream sstr;
		unsigned long ID1;
		unsigned long ID2;
		uint64_t Value1;
		uint64_t Value2;
		uint64_t ValueDest;
		for (const auto &sd1 : result)
		{
			sstr.clear();
			sstr.str("");
			sstr << sd1[0];
			sstr >> ID1;
			sstr.clear();
			sstr.str("");
			sstr << sd1[1];
			sstr >> ID2;
			sstr.clear();
			sstr.str("");
			sstr << sd1[2];
			sstr >> Value1;
			sstr.clear();
			sstr.str("");
			sstr << sd1[3];
			sstr >> Value2;
			if (ID2 > ID1)
			{
				if (Value2 > Value1)
					ValueDest = Value2 - Value1;
				else
					ValueDest = Value2;

				std::string szDate = sd1[4];
				std::vector<std::vector<std::string> > result2;
				result2 = safe_query("SELECT date('%q','+1 day')", szDate.c_str());

				std::string szDateNew = result2[0][0];

				//Check if Date+1 exists, if yes, remove current double value
				result2 = safe_query("SELECT RowID FROM Meter_Calendar WHERE (Date='%q') AND (RowID=='%q')", szDateNew.c_str(), sd1[1].c_str());
				if (!result2.empty())
				{
					//Delete Row
					safe_query("DELETE FROM Meter_Calendar WHERE (RowID=='%q')", sd1[1].c_str());
				}
				else
				{
					//Update row with new Date
					safe_query("UPDATE Meter_Calendar SET Date='%q', Value=%" PRIu64 " WHERE (RowID=='%q')", szDateNew.c_str(), ValueDest, sd1[1].c_str());
				}
			}
		}
	}

	//Last (but not least) MultiMeter_Calendar
	result = safe_query("SELECT t.RowID, u.RowID, t.Value1, t.Value2, t.Value3, t.Value4, t.Value5, t.Value6, u.Value1, u.Value2, u.Value3, u.Value4, u.Value5, u.Value6, t.Date from MultiMeter_Calendar as t, MultiMeter_Calendar as u WHERE (t.[Date] == u.[Date]) AND (t.[DeviceRowID] == u.[DeviceRowID]) AND (t.[RowID] != u.[RowID]) ORDER BY t.[RowID]");
	if (!result.empty())
	{
		std::stringstream sstr;
		unsigned long ID1;
		unsigned long ID2;
		int64_t tValue1;
		int64_t tValue2;
		int64_t tValue3;
		int64_t tValue4;
		int64_t tValue5;
		int64_t tValue6;

		int64_t uValue1;
		int64_t uValue2;
		int64_t uValue3;
		int64_t uValue4;
		int64_t uValue5;
		int64_t uValue6;

		int64_t ValueDest1;
		int64_t ValueDest2;
		int64_t ValueDest3;
		int64_t ValueDest4;
		int64_t ValueDest5;
		int64_t ValueDest6;
		for (const auto &sd1 : result)
		{
			sstr.clear();
			sstr.str("");
			sstr << sd1[0];
			sstr >> ID1;
			sstr.clear();
			sstr.str("");
			sstr << sd1[1];
			sstr >> ID2;

			sstr.clear();
			sstr.str("");
			sstr << sd1[2];
			sstr >> tValue1;
			sstr.clear();
			sstr.str("");
			sstr << sd1[3];
			sstr >> tValue2;
			sstr.clear();
			sstr.str("");
			sstr << sd1[4];
			sstr >> tValue3;
			sstr.clear();
			sstr.str("");
			sstr << sd1[5];
			sstr >> tValue4;
			sstr.clear();
			sstr.str("");
			sstr << sd1[6];
			sstr >> tValue5;
			sstr.clear();
			sstr.str("");
			sstr << sd1[7];
			sstr >> tValue6;

			sstr.clear();
			sstr.str("");
			sstr << sd1[8];
			sstr >> uValue1;
			sstr.clear();
			sstr.str("");
			sstr << sd1[9];
			sstr >> uValue2;
			sstr.clear();
			sstr.str("");
			sstr << sd1[10];
			sstr >> uValue3;
			sstr.clear();
			sstr.str("");
			sstr << sd1[11];
			sstr >> uValue4;
			sstr.clear();
			sstr.str("");
			sstr << sd1[12];
			sstr >> uValue5;
			sstr.clear();
			sstr.str("");
			sstr << sd1[13];
			sstr >> uValue6;

			if (ID2 > ID1)
			{
				if (uValue1 > tValue1)
					ValueDest1 = uValue1 - tValue1;
				else
					ValueDest1 = uValue1;
				if (uValue2 > tValue2)
					ValueDest2 = uValue2 - tValue2;
				else
					ValueDest2 = uValue2;
				if (uValue3 > tValue3)
					ValueDest3 = uValue3 - tValue3;
				else
					ValueDest3 = uValue3;
				if (uValue4 > tValue4)
					ValueDest4 = uValue4 - tValue4;
				else
					ValueDest4 = uValue4;
				if (uValue5 > tValue5)
					ValueDest5 = uValue5 - tValue5;
				else
					ValueDest5 = uValue5;
				if (uValue6 > tValue6)
					ValueDest6 = uValue6 - tValue6;
				else
					ValueDest6 = uValue6;

				std::string szDate = sd1[14];
				std::vector<std::vector<std::string> > result2;
				result2 = safe_query("SELECT date('%q','+1 day')", szDate.c_str());

				std::string szDateNew = result2[0][0];

				//Check if Date+1 exists, if yes, remove current double value
				result2 = safe_query("SELECT RowID FROM MultiMeter_Calendar WHERE (Date='%q') AND (RowID=='%q')", szDateNew.c_str(), sd1[1].c_str());
				if (!result2.empty())
				{
					//Delete Row
					safe_query("DELETE FROM MultiMeter_Calendar WHERE (RowID=='%q')", sd1[1].c_str());
				}
				else
				{
					//Update row with new Date
					safe_query("UPDATE MultiMeter_Calendar SET Date='%q', Value1=%" PRId64 ", Value2=%" PRId64 ", Value3=%" PRId64 ", Value4=%" PRId64 ", Value5=%" PRId64 ", Value6=%" PRId64 " WHERE (RowID=='%q')",
						szDateNew.c_str(), ValueDest1, ValueDest2, ValueDest3, ValueDest4, ValueDest5, ValueDest6, sd1[1].c_str());
				}
			}
		}
	}

}

void CSQLHelper::DeleteUserVariable(const std::string& idx)
{
	safe_query("DELETE FROM UserVariables WHERE (ID=='%q')", idx.c_str());
	if (m_bEnableEventSystem)
	{
		m_mainworker.m_eventsystem.GetCurrentUserVariables();
	}
}

bool CSQLHelper::GetUserVariable(const std::string& varname, const _eUsrVariableType eVartype, std::string& varvalue)
{
	std::string errorMessage;
	std::vector<std::vector<std::string> > result;
	result = safe_query("SELECT ValueType, Value FROM UserVariables WHERE (Name=='%q')", varname.c_str());
	if (!result.empty())
	{
		if(CheckUserVariable(eVartype, result[0][1], errorMessage))
		{
			varvalue = result[0][1];
			return true;
		}
	}
	return false;
}

//Adds a new user variable if it does not exist
bool CSQLHelper::AddUserVariable(const std::string& varname, const _eUsrVariableType eVartype, const std::string& varvalue, std::string& errorMessage)
{
	std::vector<std::vector<std::string> > result;
	result = safe_query("SELECT Name FROM UserVariables WHERE (Name=='%q')", varname.c_str());
	if (!result.empty())
	{
		errorMessage = "Variable with the same Name already exists!";
		return false;
	}

	if (!CheckUserVariable(eVartype, varvalue, errorMessage))
		return false;

	std::string szVarValue = CURLEncode::URLDecode(varvalue);
	safe_query("INSERT INTO UserVariables (Name, ValueType, Value) VALUES ('%q','%d','%q')", varname.c_str(), eVartype, szVarValue.c_str());

	if (m_bEnableEventSystem)
		m_mainworker.m_eventsystem.GetCurrentUserVariables();

	return true;
}

//Adds a new user variable or update if it exists
bool CSQLHelper::AddUserVariableEx(const std::string& varname, const _eUsrVariableType eVartype, const std::string& varvalue, bool eventtrigger, std::string& errorMessage)
{
	auto result = safe_query("SELECT ID FROM UserVariables WHERE (Name=='%q')", varname.c_str());
	if (!result.empty())
	{
		return UpdateUserVariable(varname, eVartype, varvalue, eventtrigger, errorMessage);
	}

	if (!CheckUserVariable(eVartype, varvalue, errorMessage))
		return false;

	std::string szVarValue = CURLEncode::URLDecode(varvalue);
	safe_query("INSERT INTO UserVariables (Name, ValueType, Value) VALUES ('%q','%d','%q')", varname.c_str(), eVartype, szVarValue.c_str());

	result = safe_query("SELECT ID FROM UserVariables WHERE (Name=='%q')", varname.c_str());
	if (!result.empty())
	{
		uint64_t vId = std::stoull(result[0][0]);
		if (eventtrigger)
			m_mainworker.m_eventsystem.SetEventTrigger(vId, m_mainworker.m_eventsystem.REASON_USERVARIABLE, 0);
		if (m_bEnableEventSystem)
			m_mainworker.m_eventsystem.UpdateUserVariable(vId, varname, (int)eVartype, szVarValue, TimeToString(nullptr, TF_DateTime));
	}

	return true;
}

bool CSQLHelper::UpdateUserVariable(const std::string& idx, const std::string& varname, const _eUsrVariableType eVartype, const std::string& varvalue, const bool eventtrigger, std::string& errorMessage)
{
	if (!CheckUserVariable(eVartype, varvalue, errorMessage))
		return false;

	std::string sLastUpdate = TimeToString(nullptr, TF_DateTime);
	std::string szVarValue = CURLEncode::URLDecode(varvalue);
	safe_query(
		"UPDATE UserVariables SET Name='%q', ValueType='%d', Value='%q', LastUpdate='%q' WHERE (ID == '%q')",
		varname.c_str(),
		eVartype,
		szVarValue.c_str(),
		sLastUpdate.c_str(),
		idx.c_str()
	);
	if (m_bEnableEventSystem)
	{
		uint64_t vId = std::stoull(idx);
		if (eventtrigger)
			m_mainworker.m_eventsystem.SetEventTrigger(vId, m_mainworker.m_eventsystem.REASON_USERVARIABLE, 0);
		m_mainworker.m_eventsystem.UpdateUserVariable(vId, varname, (int)eVartype, szVarValue, sLastUpdate);
	}
	return true;
}

bool CSQLHelper::UpdateUserVariable(const std::string& varname, const _eUsrVariableType eVartype, const std::string& varvalue, const bool eventtrigger, std::string& errorMessage)
{
	if (!CheckUserVariable(eVartype, varvalue, errorMessage))
		return false;

	auto result = safe_query("SELECT ID FROM UserVariables WHERE (Name=='%q')", varname.c_str());
	if (result.empty())
		return false;

	std::string sLastUpdate = TimeToString(nullptr, TF_DateTime);
	std::string szVarValue = CURLEncode::URLDecode(varvalue);
	safe_query(
		"UPDATE UserVariables SET ValueType='%d', Value='%q', LastUpdate='%q' WHERE (Name=='%q')",
		eVartype,
		szVarValue.c_str(),
		sLastUpdate.c_str(),
		varname.c_str()
	);
	if (m_bEnableEventSystem)
	{
		uint64_t vId = std::stoull(result[0][0]);
		if (eventtrigger)
			m_mainworker.m_eventsystem.SetEventTrigger(vId, m_mainworker.m_eventsystem.REASON_USERVARIABLE, 0);
		m_mainworker.m_eventsystem.UpdateUserVariable(vId, varname, (int)eVartype, szVarValue, sLastUpdate);
	}
	return true;
}

bool CSQLHelper::CheckUserVariable(const _eUsrVariableType eVartype, const std::string& varvalue, std::string& errorMessage)
{
	if (eVartype == USERVARTYPE_INTEGER) {
		//integer (0)
		std::istringstream iss(varvalue);
		int i;
		iss >> std::noskipws >> i;
		if (!(iss.eof() && !iss.fail()))
		{
			errorMessage = "Not a valid integer";
			return false;
		}
		return true;
	}
	if (eVartype == USERVARTYPE_FLOAT)
	{
		//float (1)
		std::istringstream iss(varvalue);
		float f;
		iss >> std::noskipws >> f;
		if (!(iss.eof() && !iss.fail()))
		{
			errorMessage = "Not a valid float";
			return false;
		}
		return true;
	}
	if (eVartype == USERVARTYPE_STRING)
	{
		//string (2)
		return true;
	}
	if (eVartype == USERVARTYPE_DATE)
	{
		//date (3)
		int d, m, y;
		if (!CheckDate(varvalue, d, m, y))
		{
			errorMessage = "Not a valid date notation (DD/MM/YYYY)";
			return false;
		}
		return true;
	}
	if (eVartype == USERVARTYPE_TIME)
	{
		//time (4)
		if (!CheckTime(varvalue))
		{
			errorMessage = "Not a valid time notation (HH:MM)";
			return false;
		}
		return true;
	}

	errorMessage = "Unknown variable type!";
	return false;
}

bool CSQLHelper::CheckDate(const std::string& sDate, int& d, int& m, int& y)
{
	std::istringstream is(sDate);
	char delimiter;
	if (is >> d >> delimiter >> m >> delimiter >> y) {
		struct tm t = { 0 };
		t.tm_mday = d;
		t.tm_mon = m - 1;
		t.tm_year = y - 1900;
		t.tm_isdst = -1;

		time_t when = mktime(&t);
		struct tm norm;
		localtime_r(&when, &norm);

		return (norm.tm_mday == d &&
			norm.tm_mon == m - 1 &&
			norm.tm_year == y - 1900);
	}
	return false;
}

bool CSQLHelper::CheckDateSQL(const std::string& sDate)
{
	if (sDate.size() != 10) {
		return false;
	}

	std::istringstream is(sDate);
	int d, m, y;
	char delimiter1, delimiter2;

	if (is >> y >> delimiter1 >> m >> delimiter2 >> d) {
		if (
			(delimiter1 != '-')
			|| (delimiter2 != '-')
			) {
			return false;
		}
		struct tm t = { 0 };
		t.tm_mday = d;
		t.tm_mon = m - 1;
		t.tm_year = y - 1900;
		t.tm_isdst = -1;

		time_t when = mktime(&t);
		struct tm norm;
		localtime_r(&when, &norm);

		return (norm.tm_mday == d &&
			norm.tm_mon == m - 1 &&
			norm.tm_year == y - 1900);
	}
	return false;
}

bool CSQLHelper::CheckDateTimeSQL(const std::string& sDateTime)
{
	if (sDateTime.size() != 19) {
		return false;
	}

	struct tm t;
	time_t when;
	bool result = ParseSQLdatetime(when, t, sDateTime);

	if (result) {
		struct tm norm;
		localtime_r(&when, &norm);

		return (
			norm.tm_mday == t.tm_mday
			&& norm.tm_mon == t.tm_mon
			&& norm.tm_year == t.tm_year
			&& norm.tm_hour == t.tm_hour
			&& norm.tm_min == t.tm_min
			&& norm.tm_mday == t.tm_mday
			&& norm.tm_sec == t.tm_sec
			);
	}
	return false;
}

bool CSQLHelper::CheckTime(const std::string& sTime)
{
	size_t iSemiColon = sTime.find(':');
	if ((iSemiColon == std::string::npos) || (iSemiColon < 1) || (iSemiColon > 2) || (iSemiColon == sTime.length() - 1)) return false;
	if ((sTime.length() < 3) || (sTime.length() > 5)) return false;
	if (atoi(sTime.substr(0, iSemiColon).c_str()) >= 24) return false;
	if (atoi(sTime.substr(iSemiColon + 1).c_str()) >= 60) return false;
	return true;
}

void CSQLHelper::AllowNewHardwareTimer(const int iTotMinutes)
{
	m_iAcceptHardwareTimerCounter = iTotMinutes * 60.0F;
	if (m_bAcceptHardwareTimerActive == false)
	{
		m_bPreviousAcceptNewHardware = m_bAcceptNewHardware;
	}
	m_bAcceptNewHardware = true;
	m_bAcceptHardwareTimerActive = true;
	_log.Log(LOG_STATUS, "New sensors allowed for %d minutes...", iTotMinutes);
}

/*
std::string CSQLHelper::GetDeviceValue(const char * FieldName, const char *Idx)
{
	TSqlQueryResult result = safe_query("SELECT %s from DeviceStatus WHERE (ID == %s )", FieldName, Idx);
	if (!result.empty())
		return  result[0][0];
	else
		return  "";
}
*/

void CSQLHelper::SendUpdateInt(const std::string& Idx)
{
	auto result = safe_query("SELECT HardwareID, Name From DeviceStatus WHERE (ID == %s )", Idx.c_str());
	if (result.empty())
		return;
	m_mainworker.sOnDeviceReceived(atoi(result[0][0].c_str()), atoll(Idx.c_str()), result[0][1], nullptr);
}

void CSQLHelper::UpdateDeviceValue(const char* FieldName, const std::string& Value, const std::string& Idx)
{
	// Value is caller supplied and may legitimately contain quotes, so it has to be escaped (%q, not %s)
	safe_query("UPDATE DeviceStatus SET %s='%q' , LastUpdate='%q' WHERE (ID == %s )", FieldName, Value.c_str(), TimeToString(nullptr, TF_DateTime).c_str(), Idx.c_str());
	SendUpdateInt(Idx);
}
void CSQLHelper::UpdateDeviceValue(const char* FieldName, const int Value, const std::string& Idx)
{
	safe_query("UPDATE DeviceStatus SET %s=%d , LastUpdate='%q' WHERE (ID == %s )", FieldName, Value, TimeToString(nullptr, TF_DateTime).c_str(), Idx.c_str());
	SendUpdateInt(Idx);
}
void CSQLHelper::UpdateDeviceValue(const char* FieldName, const float Value, const std::string& Idx)
{
	safe_query("UPDATE DeviceStatus SET %s=%4.2f , LastUpdate='%q' WHERE (ID == %s )", FieldName, Value, TimeToString(nullptr, TF_DateTime).c_str(), Idx.c_str());
	SendUpdateInt(Idx);
}
void CSQLHelper::UpdateDeviceName(const std::string& Idx, const std::string& Name)
{
	safe_query("UPDATE DeviceStatus SET Name='%q', LastUpdate='%q' WHERE (ID == %s )", Name.c_str(), TimeToString(nullptr, TF_DateTime).c_str(), Idx.c_str());
	SendUpdateInt(Idx);
}

bool CSQLHelper::InsertCustomIconFromZip(const std::string& szZip, std::string& ErrorMessage)
{
	//write file to disk
#ifdef WIN32
	std::string outputfile = "custom_icons.zip";
#else
	std::string outputfile = "/tmp/custom_icons.zip";
#endif
	std::ofstream outfile;
	outfile.open(outputfile.c_str(), std::ios::out | std::ios::binary | std::ios::trunc);
	if (!outfile.is_open())
	{
		ErrorMessage = "Error writing zip to disk";
		return false;
	}
	outfile << szZip;
	outfile.flush();
	outfile.close();

	return (InsertCustomIconFromZipFile(outputfile, ErrorMessage) != 0);
}

uint64_t CSQLHelper::InsertCustomIconFromZipFile(const std::string& szZipFile, std::string& ErrorMessage)
{
	clx::basic_unzip<char> in(szZipFile);
	if (!in.is_open())
	{
		ErrorMessage = "Error opening zip file";
		return 0;
	}

	int iTotalAdded = 0;

	uint64_t retidx = 0;

	for (auto pos = in.begin(); pos != in.end(); ++pos)
	{
		//_log.Log(LOG_STATUS, "unzip: %s", pos->path().c_str());
		std::string fpath = pos->path();

		//Skip strange folders
		if (fpath.find("__MACOSX") != std::string::npos)
			continue;

		size_t ipos = fpath.find("icons.txt");
		if (ipos != std::string::npos)
		{
			std::string rpath;
			if (ipos > 0)
				rpath = fpath.substr(0, ipos);

			uLong fsize;
			unsigned char* pFBuf = (unsigned char*)(pos).Extract(fsize, 1);
			if (pFBuf == nullptr)
			{
				ErrorMessage = "Could not extract icons.txt";
				return 0;
			}
			pFBuf[fsize] = 0; //null terminate

			std::string _defFile = std::string(pFBuf, pFBuf + fsize);
			free(pFBuf);

			_defFile.erase(std::remove(_defFile.begin(), _defFile.end(), '\r'), _defFile.end());

			std::vector<std::string> _Lines;
			StringSplit(_defFile, "\n", _Lines);
			for (const auto &sLine : _Lines)
			{
				std::vector<std::string> splitresult;
				StringSplit(sLine, ";", splitresult);
				if (splitresult.size() == 3)
				{
					std::string IconBase = splitresult[0];
					std::string IconName = splitresult[1];
					std::string IconDesc = splitresult[2];

					//Check if this Icon(Name) does not exist in the database already
					std::vector<std::vector<std::string> > result;
					result = safe_query("SELECT ID FROM CustomImages WHERE Base='%q'", IconBase.c_str());
					bool bIsDuplicate = (!result.empty());
					int RowID = 0;
					if (bIsDuplicate)
					{
						RowID = atoi(result[0][0].c_str());
					}

					//Locate the files in the zip, if not present back out
					std::string IconFile16 = IconBase + ".png";
					std::string IconFile48On = IconBase + "48_On.png";
					std::string IconFile48Off = IconBase + "48_Off.png";

					std::map<std::string, std::string> _dbImageFiles;
					_dbImageFiles["IconSmall"] = IconFile16;
					_dbImageFiles["IconOn"] = IconFile48On;
					_dbImageFiles["IconOff"] = IconFile48Off;

					//Check if all icons are there
					for (const auto &db : _dbImageFiles)
					{
						// std::string TableField = db.first;
						std::string IconFile = rpath + db.second;
						auto ittFile = in.find(IconFile);
						if (ittFile == in.end())
						{
							ErrorMessage = "Icon File: " + IconFile + " is not present";
							if (iTotalAdded > 0)
							{
								m_webservers.ReloadCustomSwitchIcons();
							}
							return 0;
						}
						//extract and check size
						fsize = 0;
						pFBuf = (unsigned char*)in.find(IconFile).Extract(fsize);
						if ((pFBuf == nullptr) || (fsize < 1))
						{
							ErrorMessage = "Icon File: " + IconFile + " is to small or issue with extraction";
							if (iTotalAdded > 0)
							{
								m_webservers.ReloadCustomSwitchIcons();
							}
							return 0;
						}
						free(pFBuf);
					}

					//All good, now lets add it to the database
					if (!bIsDuplicate)
					{
						safe_query("INSERT INTO CustomImages (Base,Name, Description) VALUES ('%q', '%q', '%q')",
							IconBase.c_str(), IconName.c_str(), IconDesc.c_str());

						//Get our Database ROWID
						result = safe_query("SELECT ID FROM CustomImages WHERE Base='%q'", IconBase.c_str());
						if (result.empty())
						{
							ErrorMessage = "Error adding new row to database!";
							if (iTotalAdded > 0)
							{
								m_webservers.ReloadCustomSwitchIcons();
							}
							return false;
						}
						RowID = atoi(result[0][0].c_str());
					}
					else
					{
						//Update
						safe_query("UPDATE CustomImages SET Name='%q', Description='%q' WHERE ID=%d",
							IconName.c_str(), IconDesc.c_str(), RowID);

						//Delete from disk, so it will be updated when we exit this function
						std::string IconFile16 = szWWWFolder + "/images/" + IconBase + ".png";
						std::string IconFile48On = szWWWFolder + "/images/" + IconBase + "48_On.png";
						std::string IconFile48Off = szWWWFolder + "/images/" + IconBase + "48_Off.png";
						std::remove(IconFile16.c_str());
						std::remove(IconFile48On.c_str());
						std::remove(IconFile48Off.c_str());
					}

					retidx = RowID;

					//Insert the Icons

					for (const auto &db : _dbImageFiles)
					{
						std::string TableField = db.first;
						std::string IconFile = rpath + db.second;

						sqlite3_stmt *stmt = nullptr;
						char* zQuery = sqlite3_mprintf("UPDATE CustomImages SET %s = ? WHERE ID=%d", TableField.c_str(), RowID);
						if (!zQuery)
						{
							_log.Log(LOG_ERROR, "SQL: Out of memory, or invalid printf!....");
							return 0;
						}
						int rc = sqlite3_prepare_v2(m_dbase, zQuery, -1, &stmt, nullptr);
						sqlite3_free(zQuery);
						if (rc != SQLITE_OK) {
							ErrorMessage = "Problem inserting icon into database! " + std::string(sqlite3_errmsg(m_dbase));
							if (iTotalAdded > 0)
							{
								m_webservers.ReloadCustomSwitchIcons();
							}
							return 0;
						}
						// SQLITE_STATIC because the statement is finalized
						// before the buffer is freed:
						pFBuf = (unsigned char*)in.find(IconFile).Extract(fsize);
						if (pFBuf == nullptr)
						{
							ErrorMessage = "Could not extract File: " + IconFile16;
							if (iTotalAdded > 0)
							{
								m_webservers.ReloadCustomSwitchIcons();
							}
							return 0;
						}
						rc = sqlite3_bind_blob(stmt, 1, pFBuf, fsize, SQLITE_STATIC);
						if (rc != SQLITE_OK) {
							ErrorMessage = "Problem inserting icon into database! " + std::string(sqlite3_errmsg(m_dbase));
							free(pFBuf);
							if (iTotalAdded > 0)
							{
								m_webservers.ReloadCustomSwitchIcons();
							}
							return 0;
						}
						rc = sqlite3_step(stmt);
						if (rc != SQLITE_DONE)
						{
							free(pFBuf);
							ErrorMessage = "Problem inserting icon into database! " + std::string(sqlite3_errmsg(m_dbase));
							if (iTotalAdded > 0)
							{
								m_webservers.ReloadCustomSwitchIcons();
							}
							return 0;
						}
						sqlite3_finalize(stmt);
						free(pFBuf);
						iTotalAdded++;
					}
				}
			}
		}
	}

	if (iTotalAdded == 0)
	{
		//definition file not found
		ErrorMessage = "No Icon definition file not found";
		return 0;
	}

	m_webservers.ReloadCustomSwitchIcons();
	return retidx;
}

std::map<std::string, std::string> CSQLHelper::BuildDeviceOptions(const std::string& options, const bool decode)
{
	std::map<std::string, std::string> optionsMap;
	if (!options.empty()) {
		//_log.Log(LOG_STATUS, "DEBUG : Build device options from '%s'...", options.c_str());
		std::vector<std::string> optionsArray;
		StringSplit(options, ";", optionsArray);
		for (auto &oValue : optionsArray)
		{
			if (oValue.empty())
				continue;
			size_t tpos = oValue.find_first_of(':');
			if ((tpos != std::string::npos) && (oValue.size() > tpos + 1))
			{
				std::string optionName = oValue.substr(0, tpos);
				oValue = oValue.substr(tpos + 1);
				std::string optionValue = decode ? base64_decode(oValue) : oValue;
				//_log.Log(LOG_STATUS, "DEBUG : Build device option ['%s': '%s'] => ['%s': '%s']", optionArray[0].c_str(), optionArray[1].c_str(), optionName.c_str(), optionValue.c_str());
				optionsMap.insert(std::pair<std::string, std::string>(optionName, optionValue));
			}
		}
	}
	//_log.Log(LOG_STATUS, "DEBUG : Build %d device(s) option(s)", optionsMap.size());
	return optionsMap;
}

std::map<std::string, std::string> CSQLHelper::GetDeviceOptions(const std::string& idx)
{
	std::map<std::string, std::string> optionsMap;

	if (idx.empty()) {
		_log.Log(LOG_ERROR, "GetDeviceOptions, idx cannot be empty!");
		return optionsMap;
	}

	uint64_t ulID = std::stoull(idx);
	std::vector<std::vector<std::string> > result;
	result = safe_query("SELECT Options FROM DeviceStatus WHERE (ID==%" PRIu64 ")", ulID);
	if (!result.empty()) {
		std::vector<std::string> sd = result[0];
		optionsMap = BuildDeviceOptions(sd[0]);
	}
	return optionsMap;
}

std::string CSQLHelper::FormatDeviceOptions(const std::map<std::string, std::string>& optionsMap)
{
	std::string options;
	size_t count = optionsMap.size();
	if (count > 0) {
		size_t i = 0;
		std::stringstream ssoptions;
		for (const auto &sd : optionsMap)
		{
			i++;
			//_log.Log(LOG_STATUS, "DEBUG : Reading device option ['%s', '%s']", sd.first.c_str(), sd.second.c_str());
			std::string optionName = sd.first;
			std::string optionValue = base64_encode(sd.second);
			ssoptions << optionName << ":" << optionValue;
			if (i < count) {
				ssoptions << ";";
			}
		}
		options = ssoptions.str();
	}

	return options;
}

bool CSQLHelper::SetDeviceOptions(const uint64_t idx, const std::map<std::string, std::string>& optionsMap)
{
	if (idx < 1) {
		_log.Log(LOG_ERROR, "Cannot set options on device %" PRIu64 "", idx);
		return false;
	}

	if (optionsMap.empty()) {
		//_log.Log(LOG_STATUS, "DEBUG : removing options on device %" PRIu64 "", idx);
		safe_query("UPDATE DeviceStatus SET Options = null WHERE (ID==%" PRIu64 ")", idx);
	}
	else {
		std::string options = FormatDeviceOptions(optionsMap);
		if (options.empty()) {
			_log.Log(LOG_ERROR, "Cannot parse options for device %" PRIu64 "", idx);
			return false;
		}
		//_log.Log(LOG_STATUS, "DEBUG : setting options '%s' on device %" PRIu64 "", options.c_str(), idx);
		safe_query("UPDATE DeviceStatus SET Options = '%q' WHERE (ID==%" PRIu64 ")", options.c_str(), idx);
	}
	return true;
}

float CSQLHelper::GetCounterDivider(const int metertype, const int dType, const float DefaultValue)
{
	float divider = float(DefaultValue);
	if (divider == 0)
	{
		int tValue;
		switch (metertype)
		{
		case MTYPE_ENERGY:
		case MTYPE_ENERGY_GENERATED:
			if (GetPreferencesVar("MeterDividerEnergy", tValue))
			{
				divider = float(tValue);
			}
			break;
		case MTYPE_GAS:
			if (GetPreferencesVar("MeterDividerGas", tValue))
			{
				divider = float(tValue);
			}
			break;
		case MTYPE_WATER:
			if (GetPreferencesVar("MeterDividerWater", tValue))
			{
				divider = float(tValue);
			}
			break;
		}
		if (dType == pTypeP1Gas)
			divider = 1000;
		else if ((dType == pTypeENERGY) || (dType == pTypePOWER))
			divider *= 100.0F;

		if (divider == 0)
			divider = 1.0F;
	}
	return divider;
}

//Sets all switches that have a OFF delay configured to OFF
void CSQLHelper::CorrectOffDelaySwitchStates()
{
	auto result = safe_query("SELECT ID FROM DeviceStatus WHERE (AddjValue!=0) AND (nValue!=0)");
	if (!result.empty())
	{
		for (const auto &sd : result)
		{
			UpdateDeviceValue("nValue", 0, sd[0]);
		}
	}
}

bool CSQLHelper::CalcMeterPrice(const uint64_t idx, const float divider, const char* szDateStart, const char* szDateEnd, float& price)
{
	if (divider == 0)
		return false;

	auto result = safe_query("SELECT Value, Price FROM Meter WHERE (DeviceRowID='%" PRIu64 "' AND Date>='%q' AND Date<='%q 00:00:00') ORDER BY Date ASC",
		idx, szDateStart, szDateEnd);
	if (result.empty())
		return false;

	bool bResult = false;
	int64_t last_cntr = INT64_MAX;
	float total_price = 0;

	for (const auto& itt : result)
	{
		const int64_t cntr = std::stoull(itt.at(0));
		const float rec_price = std::stof(itt.at(1));

		if (last_cntr != INT64_MAX)
		{
			const int64_t total = cntr - last_cntr;
			if (total >= 0)
			{
				total_price += ((static_cast<float>(total) / divider) * rec_price);
				bResult = true;
			}
		}
		last_cntr = cntr;
	}

	if ((total_price > 100000) || (total_price < -100000))
		return false;
	price = total_price;
	return bResult;
}

//True when the electricity prices come from the tariffs in the meter settings (not from a price device),
//then returns them per kWh: usage T1/T2 and return R1/R2
bool CSQLHelper::GetInternalEnergyTariffs(float& priceT1, float& priceT2, float& priceR1, float& priceR2)
{
	priceT1 = priceT2 = priceR1 = priceR2 = 0;
	int iHP_E_Idx = 0;
	GetPreferencesVar("HourIdxElectricityDevice", iHP_E_Idx);
	if (iHP_E_Idx != 0x98765)
		return false;
	int nValue = 0;
	if (GetPreferencesVar("CostEnergy", nValue))
		priceT1 = static_cast<float>(nValue) / 10000.0F;
	nValue = 0;
	if (GetPreferencesVar("CostEnergyT2", nValue))
		priceT2 = static_cast<float>(nValue) / 10000.0F;
	nValue = 0;
	if (GetPreferencesVar("CostEnergyR1", nValue))
		priceR1 = static_cast<float>(nValue) / 10000.0F;
	nValue = 0;
	if (GetPreferencesVar("CostEnergyR2", nValue))
		priceR2 = static_cast<float>(nValue) / 10000.0F;
	return true;
}

bool CSQLHelper::CalcMultiMeterPrice(const uint64_t idx, const float divider, const char* szDateStart, const char* szDateEnd, float& price)
{
	if (divider == 0)
		return false;

	//When prices come from the internal meter tariffs, every counter has its own tariff:
	//usage T1/T2 (Value1/Value5) and return R1/R2 (Value2/Value6). The logged Price column only
	//knows the active tariff when it comes from a P1 USB/LAN meter, so it is not used here.
	//With a dynamic price device the logged market price applies to usage and return alike.
	float priceT1, priceT2, priceR1, priceR2;
	const bool bUseMeterTariffs = GetInternalEnergyTariffs(priceT1, priceT2, priceR1, priceR2);

	auto result = safe_query("SELECT Value1, Value2, Value3, Value4, Value5, Value6, Price FROM MultiMeter WHERE (DeviceRowID='%" PRIu64 "' AND Date>='%q' AND Date<='%q 00:00:00') ORDER BY Date ASC",
		idx, szDateStart, szDateEnd);
	if (result.empty())
		return false;

	bool bResult = false;
	int64_t last_cntrs[6] = { (int64_t)-1,(int64_t)-1,(int64_t)-1,(int64_t)-1,(int64_t)-1,(int64_t)-1 };
	float total_price[6] = { 0,0,0,0,0,0 };

	for (const auto& itt : result)
	{
		float rec_price = static_cast<float>(atof(itt[6].c_str()));

		int64_t cntrs[6];
		for (int ii = 0; ii < 6; ii++)
		{
			cntrs[ii] = std::stoll(itt[ii]);
			if (last_cntrs[ii] != (int64_t)-1)
			{
				int64_t total = cntrs[ii] - last_cntrs[ii];
				float rate = rec_price;
				if (bUseMeterTariffs)
				{
					if (ii == 0) //Value1 = T1 usage
						rate = priceT1;
					else if (ii == 4) //Value5 = T2 usage
						rate = priceT2;
					else if (ii == 1) //Value2 = R1 return
						rate = priceR1;
					else if (ii == 5) //Value6 = R2 return
						rate = priceR2;
				}
				total_price[ii] += ((static_cast<float>(total) / divider) * rate);
				bResult = true;
			}
			last_cntrs[ii] = cntrs[ii];
		}
	}

	float price_usage = total_price[0] + total_price[4];
	float price_deliver = total_price[1] + total_price[5];
	float fPrice = price_usage - price_deliver;

	if (fPrice > 100000)
		return false;
	price = fPrice;
	return bResult;
}

void CSQLHelper::RefreshActualPrices()
{
	float EnergyDivider = 1000.0F;
	float GasDivider = 100.0F;
	float WaterDivider = 100.0F;
	float musage = 0;
	int tValue;
	if (GetPreferencesVar("MeterDividerEnergy", tValue))
	{
		EnergyDivider = float(tValue);
	}
	if (GetPreferencesVar("MeterDividerGas", tValue))
	{
		GasDivider = float(tValue);
	}
	if (GetPreferencesVar("MeterDividerWater", tValue))
	{
		WaterDivider = float(tValue);
	}

	time_t now = mytime(nullptr);
	if (now == 0)
		return;
	struct tm tm1;
	localtime_r(&now, &tm1);

	char szDateStart[40], szDateEnd[40];
	sprintf(szDateStart, "%04d-%02d-%02d", tm1.tm_year + 1900, tm1.tm_mon + 1, tm1.tm_mday);
	strcpy(szDateEnd, szDateStart);
	strcat(szDateEnd, " 23:59:59");

	std::vector<std::vector<std::string> > result;

	result = safe_query(
		"SELECT ID,Type,SubType,SwitchType,AddjValue2 FROM DeviceStatus WHERE ("
		"Type=%d OR " //pTypeRFXMeter
		"Type=%d OR " //pTypeP1Gas
		"Type=%d OR " //pTypeYouLess
		"Type=%d OR " //pTypeENERGY
		"Type=%d OR " //pTypePOWER
		"(Type=%d AND SubType=%d) OR " //pTypeGeneral,sTypeCounterIncremental
		"(Type=%d AND SubType=%d)"	 //pTypeGeneral,sTypeKwh
		")",
		pTypeRFXMeter,
		pTypeP1Gas,
		pTypeYouLess,
		pTypeENERGY,
		pTypePOWER,
		pTypeGeneral, sTypeCounterIncremental,
		pTypeGeneral, sTypeKwh
	);
	if (!result.empty())
	{
		for (const auto& sd : result)
		{
			uint64_t ID = std::stoull(sd[0]);
			unsigned char dType = atoi(sd[1].c_str());
			unsigned char dSubType = atoi(sd[2].c_str());
			_eMeterType metertype = (_eMeterType)atoi(sd[3].c_str());
			float addjvalue2 = static_cast<float>(atof(sd[4].c_str()));

			float divider = 1.0F;

			float tGasDivider = GasDivider;

			if (dType == pTypeP1Power)
			{
				metertype = MTYPE_ENERGY;
			}
			else if (dType == pTypeP1Gas)
			{
				metertype = MTYPE_GAS;
				tGasDivider = 1000.0F;
			}
			switch (metertype)
			{
			case MTYPE_ENERGY:
			case MTYPE_ENERGY_GENERATED:
				divider = EnergyDivider;
				break;
			case MTYPE_GAS:
				divider = tGasDivider;
				break;
			case MTYPE_WATER:
				divider = WaterDivider;
				break;
			case MTYPE_COUNTER:
				divider = addjvalue2;
				break;
			default:
				divider = addjvalue2;
				break;
			}

			float price = 0;
			if (CalcMeterPrice(ID, divider, szDateStart, szDateEnd, price))
			{
				m_actual_prices[ID] = price;
			}
		}
	}
	result = safe_query("SELECT ID FROM DeviceStatus WHERE (Type=%d)", pTypeP1Power);
	if (!result.empty())
	{
		for (const auto& sd : result)
		{
			uint64_t ID = std::stoull(sd[0]);
			float price;
			if (CalcMultiMeterPrice(ID, EnergyDivider, szDateStart, szDateEnd, price))
			{
				m_actual_prices[ID] = price;
			}
		}
	}
}


bool CSQLHelper::TransferDevice(const std::string& sOldIdx, const std::string& sNewIdx)
{
	auto result = m_sql.safe_query("SELECT HardwareID, OrgHardwareID, DeviceID, Unit, Type, SubType, Options FROM DeviceStatus WHERE (ID == '%q')", sNewIdx.c_str());
	if (result.empty())
		return false;

	int newHardwareID = std::stoi(result[0].at(0));
	int newOrgHardwareID = std::stoi(result[0].at(1));
	std::string newDeviceID = result[0].at(2);
	int newUnit = std::stoi(result[0].at(3));
	int devType = std::stoi(result[0].at(4));
	int subType = std::stoi(result[0].at(5));
	std::string sOptions = result[0].at(6);

	//get last update date from old device
	result = m_sql.safe_query("SELECT LastUpdate FROM DeviceStatus WHERE (ID == '%q')", sOldIdx.c_str());
	if (result.empty())
		return false;

	std::string szLastOldDate = result[0][0];

	_log.Log(LOG_STATUS, "Replace old device %s to new device %s from %s.", sOldIdx.c_str(), sNewIdx.c_str(), szLastOldDate.c_str());

	m_sql.safe_query("UPDATE DeviceStatus SET HardwareID=%d, OrgHardwareID=%d, DeviceID='%q', Unit=%d, Type=%d, SubType=%d, Options='%q' WHERE ID == '%q'",
		newHardwareID, newOrgHardwareID, newDeviceID.c_str(), newUnit, devType, subType, sOptions.c_str(), sOldIdx.c_str());

	//new device could already have some logging, so let's keep this data
	//Rain
	m_sql.safe_query("UPDATE Rain SET DeviceRowID='%q' WHERE (DeviceRowID == '%q') AND (Date>'%q')", sOldIdx.c_str(), sNewIdx.c_str(), szLastOldDate.c_str());
	m_sql.safe_query("UPDATE Rain_Calendar SET DeviceRowID='%q' WHERE (DeviceRowID == '%q') AND (Date>'%q')", sOldIdx.c_str(), sNewIdx.c_str(), szLastOldDate.c_str());

	//Temperature
	m_sql.safe_query("UPDATE Temperature SET DeviceRowID='%q' WHERE (DeviceRowID == '%q') AND (Date>'%q')", sOldIdx.c_str(), sNewIdx.c_str(), szLastOldDate.c_str());
	m_sql.safe_query("UPDATE Temperature_Calendar SET DeviceRowID='%q' WHERE (DeviceRowID == '%q') AND (Date>'%q')", sOldIdx.c_str(), sNewIdx.c_str(), szLastOldDate.c_str());

	//UV
	m_sql.safe_query("UPDATE UV SET DeviceRowID='%q' WHERE (DeviceRowID == '%q') AND (Date>'%q')", sOldIdx.c_str(), sNewIdx.c_str(), szLastOldDate.c_str());
	m_sql.safe_query("UPDATE UV_Calendar SET DeviceRowID='%q' WHERE (DeviceRowID == '%q') AND (Date>'%q')", sOldIdx.c_str(), sNewIdx.c_str(), szLastOldDate.c_str());

	//Wind
	m_sql.safe_query("UPDATE Wind SET DeviceRowID='%q' WHERE (DeviceRowID == '%q') AND (Date>'%q')", sOldIdx.c_str(), sNewIdx.c_str(), szLastOldDate.c_str());
	m_sql.safe_query("UPDATE Wind_Calendar SET DeviceRowID='%q' WHERE (DeviceRowID == '%q') AND (Date>'%q')", sOldIdx.c_str(), sNewIdx.c_str(), szLastOldDate.c_str());

	//Meter
	m_sql.safe_query("UPDATE Meter SET DeviceRowID='%q' WHERE (DeviceRowID == '%q') AND (Date>'%q')", sOldIdx.c_str(), sNewIdx.c_str(), szLastOldDate.c_str());
	m_sql.safe_query("UPDATE Meter_Calendar SET DeviceRowID='%q' WHERE (DeviceRowID == '%q') AND (Date>'%q')", sOldIdx.c_str(), sNewIdx.c_str(), szLastOldDate.c_str());

	//Multimeter
	m_sql.safe_query("UPDATE MultiMeter SET DeviceRowID='%q' WHERE (DeviceRowID == '%q') AND (Date>'%q')", sOldIdx.c_str(), sNewIdx.c_str(), szLastOldDate.c_str());
	m_sql.safe_query("UPDATE MultiMeter_Calendar SET DeviceRowID='%q' WHERE (DeviceRowID == '%q') AND (Date>'%q')", sOldIdx.c_str(), sNewIdx.c_str(), szLastOldDate.c_str());

	//Fan
	m_sql.safe_query("UPDATE Fan SET DeviceRowID='%q' WHERE (DeviceRowID == '%q') AND (Date>'%q')", sOldIdx.c_str(), sNewIdx.c_str(), szLastOldDate.c_str());
	m_sql.safe_query("UPDATE Fan_Calendar SET DeviceRowID='%q' WHERE (DeviceRowID == '%q') AND (Date>'%q')", sOldIdx.c_str(), sNewIdx.c_str(), szLastOldDate.c_str());

	//Percentage
	m_sql.safe_query("UPDATE Percentage SET DeviceRowID='%q' WHERE (DeviceRowID == '%q') AND (Date>'%q')", sOldIdx.c_str(), sNewIdx.c_str(), szLastOldDate.c_str());
	m_sql.safe_query("UPDATE Percentage_Calendar SET DeviceRowID='%q' WHERE (DeviceRowID == '%q') AND (Date>'%q')", sOldIdx.c_str(), sNewIdx.c_str(), szLastOldDate.c_str());

	m_sql.DeleteDevices(sNewIdx);

 	m_mainworker.m_scheduler.ReloadSchedules();

	return true;
}

bool CSQLHelper::GetDashboardLayouts(int userid, Json::Value &result)
{
	result = Json::Value(Json::arrayValue);
	auto dbresult = safe_query(
		"SELECT id, name, isdefault, updated FROM DashboardLayouts "
		"WHERE userid=%d ORDER BY isdefault DESC, name ASC",
		userid);
	for (const auto &sd : dbresult)
	{
		Json::Value item;
		item["id"]        = sd[0];
		item["name"]      = sd[1];
		item["isDefault"] = (sd[2] == "1");
		item["updated"]   = sd[3];
		result.append(item);
	}
	return true;
}

bool CSQLHelper::GetDashboardLayout(int userid, const std::string &layoutid, Json::Value &result)
{
	auto dbresult = safe_query(
		"SELECT id, name, isdefault, layout, updated FROM DashboardLayouts "
		"WHERE userid=%d AND id='%q'",
		userid, layoutid.c_str());
	if (dbresult.empty())
		return false;
	const auto &sd    = dbresult[0];
	result["id"]      = sd[0];
	result["name"]    = sd[1];
	result["isDefault"] = (sd[2] == "1");
	result["layout"]  = sd[3];
	result["updated"] = sd[4];
	return true;
}

bool CSQLHelper::SaveDashboardLayout(int userid, const std::string &layoutid, const std::string &name, bool isDefault, const std::string &layout_json)
{
	bool bUpdateLayout = !layout_json.empty();

	// Check if the row already exists (owned by this user)
	auto existing = safe_query(
		"SELECT id FROM DashboardLayouts WHERE userid=%d AND id='%q'",
		userid, layoutid.c_str());
	if (existing.empty())
	{
		safe_query(
			"INSERT INTO DashboardLayouts (id, userid, name, isdefault, layout, created, updated) "
			"VALUES ('%q', %d, '%q', %d, '%q', datetime('now','localtime'), datetime('now','localtime'))",
			layoutid.c_str(), userid, name.c_str(), isDefault ? 1 : 0, layout_json.c_str());
	}
	else
	{
		if (bUpdateLayout)
		{
			safe_query(
				"UPDATE DashboardLayouts SET name='%q', isdefault=%d, layout='%q', updated=datetime('now','localtime') "
				"WHERE userid=%d AND id='%q'",
				name.c_str(), isDefault ? 1 : 0, layout_json.c_str(), userid, layoutid.c_str());
		}
		else
		{
			safe_query(
				"UPDATE DashboardLayouts SET name='%q', isdefault=%d, updated=datetime('now','localtime') "
				"WHERE userid=%d AND id='%q'",
				name.c_str(), isDefault ? 1 : 0, userid, layoutid.c_str());
		}
	}
	// Atomically set the new default and clear all others for this user in one statement,
	// after the layout row is guaranteed to exist.
	if (isDefault)
	{
		safe_query(
			"UPDATE [DashboardLayouts] SET [isdefault] = CASE WHEN [id]='%q' THEN 1 ELSE 0 END WHERE [userid]=%d",
			layoutid.c_str(), userid);
	}
	return true;
}

bool CSQLHelper::DeleteDashboardLayout(int userid, const std::string &layoutid)
{
	safe_query("DELETE FROM DashboardLayouts WHERE userid=%d AND id='%q'",
		userid, layoutid.c_str());
	return true;
}

bool CSQLHelper::CopyDashboardLayout(int userid, const std::string &srcid, const std::string &newid, const std::string &newname)
{
	auto dbresult = safe_query(
		"SELECT layout FROM DashboardLayouts WHERE userid=%d AND id='%q'",
		userid, srcid.c_str());
	if (dbresult.empty())
		return false;
	const std::string &layout_json = dbresult[0][0];
	safe_query(
		"INSERT INTO DashboardLayouts (id, userid, name, isdefault, layout, created, updated) "
		"VALUES ('%q', %d, '%q', 0, '%q', datetime('now','localtime'), datetime('now','localtime'))",
		newid.c_str(), userid, newname.c_str(), layout_json.c_str());
	return true;
}

bool CSQLHelper::DeleteUser(const std::string &idx)
{
	// Users.ID is an INTEGER PRIMARY KEY (a rowid alias), so SQLite can hand the same id
	// out again to a later user. Remove every row keyed by this user's id before removing
	// the user itself, so a newly created user does not silently inherit them.
	safe_query("DELETE FROM SharedDevices WHERE (SharedUserID == '%q')", idx.c_str());
	safe_query("DELETE FROM DashboardLayouts WHERE (userid == '%q')", idx.c_str());
	CThemeSettings::DeleteForUser(static_cast<unsigned long>(std::strtoul(idx.c_str(), nullptr, 10)));
	safe_query("DELETE FROM Users WHERE (ID == '%q')", idx.c_str());
	return true;
}

std::vector<CSQLHelper::_tAccessToken> CSQLHelper::GetAccessTokens()
{
	std::vector<_tAccessToken> result;
	auto rows = safe_query("SELECT ID, Name, Rights, Expiry, CreatedAt, LastUpdate FROM AccessTokens ORDER BY ID ASC");
	for (const auto& row : rows)
	{
		_tAccessToken t;
		t.ID = static_cast<unsigned long>(atol(row[0].c_str()));
		t.Name = row[1];
		t.Rights = atoi(row[2].c_str());
		t.Expiry = static_cast<time_t>(atol(row[3].c_str()));
		t.CreatedAt = row[4];
		t.LastUpdate = row[5];
		result.push_back(t);
	}
	return result;
}

bool CSQLHelper::GetAccessToken(unsigned long ID, _tAccessToken& token)
{
	auto rows = safe_query("SELECT ID, Name, Rights, Expiry, CreatedAt, LastUpdate FROM AccessTokens WHERE ID=%lu", ID);
	if (rows.empty())
		return false;
	token.ID = static_cast<unsigned long>(atol(rows[0][0].c_str()));
	token.Name = rows[0][1];
	token.Rights = atoi(rows[0][2].c_str());
	token.Expiry = static_cast<time_t>(atol(rows[0][3].c_str()));
	token.CreatedAt = rows[0][4];
	token.LastUpdate = rows[0][5];
	return true;
}

bool CSQLHelper::CreateAccessToken(const std::string& name, int rights, time_t expiry, const std::string& tokenHash, unsigned long& outID)
{
	safe_query("INSERT INTO AccessTokens (Name, Rights, Expiry, TokenHash) VALUES ('%q', %d, %lld, '%q')",
		name.c_str(), rights, static_cast<long long>(expiry), tokenHash.c_str());
	auto rows = safe_query("SELECT last_insert_rowid()");
	if (rows.empty() || rows[0][0].empty())
		return false;
	outID = static_cast<unsigned long>(atol(rows[0][0].c_str()));
	return true;
}

bool CSQLHelper::DeleteAccessToken(unsigned long ID)
{
	safe_query("DELETE FROM AccessTokens WHERE ID=%lu", ID);
	return true;
}


