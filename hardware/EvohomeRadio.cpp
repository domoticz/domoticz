/**
 * Evohome class for HGI80 gateway, evohome control, monitoring and integration with Domoticz
 *
 *  Copyright 2014 - fullTalgoRythm https://github.com/fullTalgoRythm/Domoticz-evohome
 *
 *  Licensed under GNU General Public License 3.0 or later.
 *  Some rights reserved. See COPYING, AUTHORS.
 *
 * @license GPL-3.0+ <http://spdx.org/licenses/GPL-3.0+>
 *
 * based in part on https://github.com/mouse256/evomon
 * and details available at http://www.domoticaforum.eu/viewtopic.php?f=7&t=5806&start=90#p72564
 */
#include "stdafx.h"
#include "EvohomeRadio.h"
#include "hardwaretypes.h"
#include "../main/Helper.h"
#include "../main/Logger.h"
#include "../main/mainworker.h"
#include "../main/RFXtrx.h"
#include "../main/SQLHelper.h"
#include "../main/WebServer.h"
#include <libwebem/cWebem.h>
#include <json/json.h>
#include <algorithm>

extern std::string szUserDataFolder;

enum evoCommands
{
	cmdSysInfo = 0x10e0,
	cmdZoneTemp = 0x30C9,
	cmdZoneName = 0x0004,
	cmdZoneHeatDemand = 0x3150,//Heat demand sent by an individual zone
	cmdZoneInfo = 0x000A,
	cmdZoneWindow = 0x12B0,//Open window/ventilation zone function
	cmdSetPoint = 0x2309,
	cmdSetpointOverride = 0x2349,
	cmdDHWState = 0x1F41,
	cmdDHWTemp = 0x1260,
        cmdDHWSettings = 0x10A0,//DHW settings sent between controller and DHW sensor can also be requested by the gateway
	cmdControllerMode = 0x2E04,
	cmdControllerHeatDemand = 0x0008,//Heat demand sent by the controller for CH / DHW / Boiler  (F9/FA/FC)
	cmdOpenThermBridge = 0x3220,//OT Bridge Status messages
	cmdOpenThermSetpoint = 0x22D9,//OT Bridge Control Setpoint
 	cmdActuatorState = 0x3EF0,
	cmdActuatorCheck = 0x3B00,
	cmdBinding = 0x1FC9,
	cmdExternalSensor = 0x0002,
	cmdDeviceInfo = 0x0418,
	cmdBatteryInfo = 0x1060,
	cmdSync = 0x1F09,
	cmdFanMode = 0x22F1,//Fan mode sent by a remote bound to a ventilation unit (HVAC)
	cmdFanState = 0x31D9,//Ventilation unit fan state (HVAC)
	cmdVentState = 0x31DA,//Ventilation unit extended state (HVAC)
	//0x10a0 //DHW settings sent between controller and DHW sensor can also be requested by the gateway <1:DevNo><2(uint16_t):SetPoint><1:Overrun?><2:Differential>
	//0x0005
	//0x0006
	//0x0404
};

const char  CEvohomeRadio::m_szNameErr[18] = { 0x7F,0x7F,0x7F,0x7F,0x7F,0x7F,0x7F,0x7F,0x7F,0x7F,0x7F,0x7F,0x7F,0x7F,0x7F,0x7F,0x7F,0x7F };
const int CEvohomeRadio::m_evoToDczControllerMode[8] = { 0,5,1,2,3,-1,-1,4 };//are the hidden modes actually valid?
const int  CEvohomeRadio::m_evoToDczOverrideMode[5] = { zmAuto,-1,zmPerm,-1,zmTmp };//are the hidden modes actually valid?
const uint8_t CEvohomeRadio::m_dczToEvoZoneMode[3] = { 0,2,4 };
const uint8_t CEvohomeRadio::m_dczToEvoControllerMode[6] = { 0,2,3,4,7,1 };

char const CEvohomeMsg::szPacketType[5][8] = { "Unknown","I","RQ","RP","W" };

CEvohomeRadio::CEvohomeRadio(const int ID, const std::string& UserContID)
{
	m_HwdID = ID;
	m_nDevID = 0;
	m_nMyID = 0;
	m_nOtbID = 0;
	m_nBindID = 0;
	m_bStartup.fill(true);
	m_nBufPtr = 0;
	m_nSendFail = 0;
	m_nZoneCount = 0;
	m_nControllerMode = 0;
	m_MaxDeviceID = 0;

	AllSensors = false;

	if (!UserContID.empty())
	{
		std::stringstream s_strid(UserContID);
		s_strid >> std::hex >> m_UControllerID;
	}

	RegisterDecoder(cmdZoneTemp, [this](auto &&msg) { return DecodeZoneTemp(msg); });
	RegisterDecoder(cmdSetPoint, [this](auto &&msg) { return DecodeSetpoint(msg); });
	RegisterDecoder(cmdSetpointOverride, [this](auto &&msg) { return DecodeSetpointOverride(msg); });
	RegisterDecoder(cmdDHWState, [this](auto &&msg) { return DecodeDHWState(msg); });
	RegisterDecoder(cmdDHWTemp, [this](auto &&msg) { return DecodeDHWTemp(msg); });
	RegisterDecoder(cmdDHWSettings, [this](auto &&msg) { return DecodeDHWSettings(msg); });
	RegisterDecoder(cmdControllerMode, [this](auto &&msg) { return DecodeControllerMode(msg); });
	RegisterDecoder(cmdSysInfo, [this](auto &&msg) { return DecodeSysInfo(msg); });
	RegisterDecoder(cmdZoneName, [this](auto &&msg) { return DecodeZoneName(msg); });
	RegisterDecoder(cmdZoneHeatDemand, [this](auto &&msg) { return DecodeHeatDemand(msg); });
	RegisterDecoder(cmdOpenThermBridge, [this](auto &&msg) { return DecodeOpenThermBridge(msg); });
	RegisterDecoder(cmdOpenThermSetpoint, [this](auto &&msg) { return DecodeOpenThermSetpoint(msg); });
	RegisterDecoder(cmdZoneInfo, [this](auto &&msg) { return DecodeZoneInfo(msg); });
	RegisterDecoder(cmdControllerHeatDemand, [this](auto &&msg) { return DecodeHeatDemand(msg); });
	RegisterDecoder(cmdBinding, [this](auto &&msg) { return DecodeBinding(msg); });
	RegisterDecoder(cmdActuatorState, [this](auto &&msg) { return DecodeActuatorState(msg); });
	RegisterDecoder(cmdActuatorCheck, [this](auto &&msg) { return DecodeActuatorCheck(msg); });
	RegisterDecoder(cmdZoneWindow, [this](auto &&msg) { return DecodeZoneWindow(msg); });
	RegisterDecoder(cmdExternalSensor, [this](auto &&msg) { return DecodeExternalSensor(msg); });
	RegisterDecoder(cmdDeviceInfo, [this](auto &&msg) { return DecodeDeviceInfo(msg); });
	RegisterDecoder(cmdBatteryInfo, [this](auto &&msg) { return DecodeBatteryInfo(msg); });
	RegisterDecoder(cmdSync, [this](auto &&msg) { return DecodeSync(msg); });
	RegisterDecoder(cmdFanMode, [this](auto &&msg) { return DecodeFanMode(msg); });
	RegisterDecoder(cmdFanState, [this](auto &&msg) { return DecodeFanState(msg); });
	RegisterDecoder(cmdVentState, [this](auto &&msg) { return DecodeVentState(msg); });
}

CEvohomeRadio::~CEvohomeRadio()
{
	m_bIsStarted = false;
}

void CEvohomeRadio::RegisterDecoder(unsigned int cmd, const fnc_evohome_decode &fndecoder)
{
	m_Decoders.insert(std::pair<int, fnc_evohome_decode >(cmd, fndecoder));
}

bool CEvohomeRadio::StartHardware()
{
	RequestStart();

	if (m_bDebug && !m_pEvoLog)
	{
		try
		{
			std::string debug_file = szUserDataFolder + "evoraw.log";
			m_pEvoLog = new std::ofstream(debug_file.c_str(), std::ios::out | std::ios::app);
		}
		catch (...)
		{
			Log(LOG_ERROR, "Could not open debug file!");
		}
	}

	std::vector<std::vector<std::string> > result;
	result = m_sql.safe_query("SELECT Name,DeviceID,nValue FROM DeviceStatus WHERE (HardwareID==%d) AND (Unit==0) AND (Type==%d)", m_HwdID, (int)pTypeEvohome);
	if (result.empty())
	{
		// The controller as a selector switch: its level is ten times the mode
		result = m_sql.safe_query("SELECT Name,DeviceID,CAST(sValue AS INTEGER)/10 FROM DeviceStatus WHERE (HardwareID==%d) AND (Unit==0) AND (Type==%d) AND (SubType==%d)",
					  m_HwdID, (int)pTypeGeneralSwitch, (int)sSwitchTypeSelector);
	}

	// What is stored is the mode as Domoticz numbers them, and what is kept here is as the controller does
	auto StoredMode = [](const std::string &sMode) {
		const int nMode = atoi(sMode.c_str());
		return (nMode >= 0 && nMode < 6) ? m_dczToEvoControllerMode[nMode] : static_cast<uint8_t>(0);
	};

	// A controller ID entered on the hardware settings page always takes precedence, so it can override a stale or
	// wrongly auto-detected controller DeviceID stored from an earlier run (for example when more than one controller
	// is in RF range). Without this, a stored DeviceID would be used instead and the manual entry would be ignored.
	if (m_UControllerID)
	{
		SetControllerID(m_UControllerID);
		Log(LOG_STATUS, "Controller ID specified (0x%x)", m_UControllerID);
		if (!result.empty())
			m_nControllerMode = StoredMode(result[0][2]);
	}
	else if (!result.empty())
	{
		std::vector<std::string> sd = result[0];
		std::stringstream s_strid;
		s_strid << std::hex << sd[1];
		if (!s_strid.str().empty())  // Check whether the controller's DeviceID has been set
		{
			s_strid >> m_nDevID;
			SetControllerID(m_nDevID);
			Log(LOG_STATUS, "Controller ID (0x%x)", GetControllerID());
		}
		else
			SetControllerID(0xFFFFFF);  // Dummy value to allow detection of multiple controllers
		m_nControllerMode = StoredMode(sd[2]);
	}
	else
		SetControllerID(0xFFFFFF);  // Dummy value to allow detection of multiple controllers

	//we'll put our custom relays in this range
	result = m_sql.safe_query("SELECT  Unit,Name,DeviceID,nValue,sValue FROM DeviceStatus WHERE (HardwareID==%d) AND (Type==%d) AND (Unit>=64) AND (Unit<96)", m_HwdID, (int)pTypeEvohomeRelay);
	m_RelayCheck.clear();
	for (auto &i : result)
	{
		Debug(DEBUG_HARDWARE, "Relay: devno=%d demmand=%d", atoi(i[0].c_str()), atoi(i[4].c_str()));
		m_RelayCheck.insert(
			tmap_relay_check_pair(static_cast<uint8_t>(atoi(i[0].c_str())),
					      _tRelayCheck(boost::get_system_time() - boost::posix_time::minutes(19),
							   static_cast<uint8_t>(atoi(i[4].c_str()))))); // allow 1 minute for startup before
													// trying to restore demand
	}

	//Start worker thread
	m_retrycntr = EVOHOME_RETRY_DELAY; //will force reconnect first thing
	m_thread = std::make_shared<std::thread>([this] { Do_Work(); });
	SetThreadNameInt(m_thread->native_handle());
	m_bIsStarted = true;

	return (m_thread != nullptr);
}

std::string CEvohomeMsg::Encode()
{
	std::string szRet;
	char szTmp[1024];
	// The gateway substitutes its own address for 18:730. HVAC units only accept commands from a
	// remote they have been bound to, so id[0] can be set to transmit as that remote instead.
	std::string szSrc = (id[0].GetID() != 0) ? GetStrID(0) : std::string("18:730");
	sprintf(szTmp, "%s - %s %s %s %04X %03d ", szPacketType[type], szSrc.c_str(), GetStrID(1).c_str(), GetStrID(2).c_str(), command, payloadsize);
	szRet = szTmp;
	for (int i = 0; i < payloadsize; i++)
	{
		sprintf(szTmp, "%02hhX", payload[i]);
		szRet += szTmp;
	}
	enccount++;
	return szRet;
}


bool CEvohomeRadio::WriteToHardware(const char* pdata, const unsigned char length)
{
	if (!pdata)
		return false;
	_tEVOHOME1 tmode;
	if (ControllerModeFromSwitch(pdata, length, GetControllerID(), tmode))
		return WriteToHardware((const char *)&tmode, sizeof(tmode));
	switch (static_cast<uint8_t>(pdata[1]))
	{
	case pTypeEvohome:
	{
		if (length < sizeof(_tEVOHOME1))
			return false;
		_tEVOHOME1* tsen = (_tEVOHOME1*)pdata;
		AddSendQueue(
			CEvohomeMsg(
				CEvohomeMsg::pktwrt,
				GetControllerID(),
				cmdControllerMode).Add(
					ConvertMode(
						m_dczToEvoControllerMode,
						tsen->status
					)
				).Add(
				(tsen->mode == 1) ? CEvohomeDateTime(tsen) : CEvohomeDateTime()
				).Add(
					tsen->mode
				)
		);
	}
	break;
	case pTypeEvohomeZone:
	{
		if (length < sizeof(_tEVOHOME2))
			return false;
		_tEVOHOME2* tsen = (_tEVOHOME2*)pdata;
		AddSendQueue(
			CEvohomeMsg(
				CEvohomeMsg::pktwrt,
				GetControllerID(),
				cmdSetpointOverride).Add(
				(uint8_t)(tsen->zone - 1)
				).Add(
					tsen->temperature
				).Add(
					ConvertMode(
						m_dczToEvoZoneMode,
						tsen->mode
					)
				).Add(
				(uint16_t)0xFFFF
				).Add(
				(uint8_t)0xFF
				).Add_if(
					CEvohomeDateTime(tsen),
					(tsen->mode == 2)
				)
		);
	}
	break;
	case pTypeEvohomeWater:
	{
		if (length < sizeof(_tEVOHOME2))
			return false;
		_tEVOHOME2* tsen = (_tEVOHOME2*)pdata;
		AddSendQueue(
			CEvohomeMsg(
				CEvohomeMsg::pktwrt,
				GetControllerID(),
				cmdDHWState
			).Add(
			(uint8_t)(tsen->zone - 1)
			).Add(
			(uint8_t)tsen->temperature).Add(
				ConvertMode(
					m_dczToEvoZoneMode,
					tsen->mode)
			).Add(
			(uint16_t)0
			).Add(
			(uint8_t)0
			).Add_if(
				CEvohomeDateTime(tsen),
				(tsen->mode == 2)
			)
		);
	}
	break;
	case pTypeEvohomeRelay:
	{
		if (length < sizeof(_tEVOHOME3))
			return false;
		_tEVOHOME3* tsen = (_tEVOHOME3*)pdata;
		SetRelayHeatDemand(tsen->devno, tsen->demand);
	}
	break;
	case pTypeGeneralSwitch:
	{
		if (length < sizeof(_tGeneralSwitch))
			return false;
		const _tGeneralSwitch* tsen = (const _tGeneralSwitch*)pdata;
		return SetFanMode(static_cast<unsigned int>(tsen->id), static_cast<uint8_t>(tsen->unitcode), tsen->level);
	}
	break;
	}
	return true;
}


void CEvohomeRadio::RequestZoneTemp(uint8_t nZone)
{
	AddSendQueue(CEvohomeMsg(CEvohomeMsg::pktreq, GetControllerID(), cmdZoneTemp).Add(nZone));
}


void CEvohomeRadio::RequestZoneName(uint8_t nZone)
{
	AddSendQueue(CEvohomeMsg(CEvohomeMsg::pktreq, GetControllerID(), cmdZoneName).Add(nZone).Add(uint8_t(0)));
}


void CEvohomeRadio::RequestZoneInfo(uint8_t nZone)
{
	AddSendQueue(CEvohomeMsg(CEvohomeMsg::pktreq, GetControllerID(), cmdZoneInfo).Add(nZone));
}


void CEvohomeRadio::RequestSetPointOverride(uint8_t nZone)
{
	AddSendQueue(CEvohomeMsg(CEvohomeMsg::pktreq, GetControllerID(), cmdSetpointOverride).Add(nZone));
}


void CEvohomeRadio::RequestDHWState()
{
	AddSendQueue(CEvohomeMsg(CEvohomeMsg::pktreq, GetControllerID(), cmdDHWState).Add(uint8_t(0)));
}


void CEvohomeRadio::RequestDHWTemp()
{
	AddSendQueue(CEvohomeMsg(CEvohomeMsg::pktreq, GetControllerID(), cmdDHWTemp).Add(uint8_t(0)));
}


void CEvohomeRadio::RequestDHWSettings()
{
        AddSendQueue(CEvohomeMsg(CEvohomeMsg::pktreq, GetControllerID(), cmdDHWSettings).Add(uint8_t(0)));
}


void CEvohomeRadio::RequestControllerMode()
{
	AddSendQueue(CEvohomeMsg(CEvohomeMsg::pktreq, GetControllerID(), cmdControllerMode).Add(uint8_t(0xFF)));
}


void CEvohomeRadio::RequestSysInfo()
{
	AddSendQueue(CEvohomeMsg(CEvohomeMsg::pktreq, GetControllerID(), cmdSysInfo).Add(uint8_t(0)));
}


void CEvohomeRadio::RequestZoneStartupInfo(uint8_t nZone)
{
	RequestZoneTemp(nZone);
	RequestSetPointOverride(nZone);
	RequestZoneInfo(nZone);
	RequestZoneName(nZone);
}


void CEvohomeRadio::RequestCurrentState()
{
	RequestSysInfo();
	RequestControllerMode();
	RequestDHWTemp();
	RequestDHWState();
        RequestDHWSettings();
	RequestZoneStartupInfo(0);
	RequestDeviceInfo(0);
}


void CEvohomeRadio::RequestZoneState()
{
	uint8_t nZoneCount = GetZoneCount();
	for (uint8_t i = 0; i < nZoneCount; i++)
		RequestSetPointOverride(i);
	//Trying this linked to DHW heat demand instead...that won't be adequate do it here too!
	RequestDHWState();
        RequestDHWSettings();
 	SendExternalSensor();
	SendZoneSensor();
}


void CEvohomeRadio::RequestZoneNames()
{
	uint8_t nZoneCount = GetZoneCount();
	for (uint8_t i = 0; i < nZoneCount; i++)
		RequestZoneName(i);
}


void CEvohomeRadio::RequestDeviceInfo(uint8_t nAddr)
{
	AddSendQueue(CEvohomeMsg(CEvohomeMsg::pktreq, GetControllerID(), cmdDeviceInfo).Add(uint8_t(0)).Add(uint8_t(0)).Add(nAddr));
}


void CEvohomeRadio::RequestOpenThermBridge()
{
	// Manual requests since the Controller no longer requests this information from the OT Bridge
	AddSendQueue(CEvohomeMsg(CEvohomeMsg::pktreq, GetOpenThermBridgeID(), cmdActuatorState).Add(uint8_t(0)));
	AddSendQueue(CEvohomeMsg(CEvohomeMsg::pktreq, GetOpenThermBridgeID(), cmdOpenThermSetpoint).Add(uint8_t(0)));
	AddSendQueue(CEvohomeMsg(CEvohomeMsg::pktreq, GetOpenThermBridgeID(), cmdOpenThermBridge).Add(uint8_t(0)).Add(uint8_t(0)).Add(uint8_t(0x00)).Add(uint8_t(0)).Add(uint8_t(0)));
 	AddSendQueue(CEvohomeMsg(CEvohomeMsg::pktreq, GetOpenThermBridgeID(), cmdOpenThermBridge).Add(uint8_t(0)).Add(uint8_t(0)).Add(uint8_t(0x05)).Add(uint8_t(0)).Add(uint8_t(0)));
	AddSendQueue(CEvohomeMsg(CEvohomeMsg::pktreq, GetOpenThermBridgeID(), cmdOpenThermBridge).Add(uint8_t(0)).Add(uint8_t(0)).Add(uint8_t(0x11)).Add(uint8_t(0)).Add(uint8_t(0)));
	AddSendQueue(CEvohomeMsg(CEvohomeMsg::pktreq, GetOpenThermBridgeID(), cmdOpenThermBridge).Add(uint8_t(0)).Add(uint8_t(0)).Add(uint8_t(0x12)).Add(uint8_t(0)).Add(uint8_t(0)));
	AddSendQueue(CEvohomeMsg(CEvohomeMsg::pktreq, GetOpenThermBridgeID(), cmdOpenThermBridge).Add(uint8_t(0)).Add(uint8_t(0)).Add(uint8_t(0x13)).Add(uint8_t(0)).Add(uint8_t(0)));
	AddSendQueue(CEvohomeMsg(CEvohomeMsg::pktreq, GetOpenThermBridgeID(), cmdOpenThermBridge).Add(uint8_t(0)).Add(uint8_t(0)).Add(uint8_t(0x19)).Add(uint8_t(0)).Add(uint8_t(0)));
	AddSendQueue(CEvohomeMsg(CEvohomeMsg::pktreq, GetOpenThermBridgeID(), cmdOpenThermBridge).Add(uint8_t(0)).Add(uint8_t(0)).Add(uint8_t(0x1a)).Add(uint8_t(0)).Add(uint8_t(0)));
	AddSendQueue(CEvohomeMsg(CEvohomeMsg::pktreq, GetOpenThermBridgeID(), cmdOpenThermBridge).Add(uint8_t(0)).Add(uint8_t(0)).Add(uint8_t(0x1b)).Add(uint8_t(0)).Add(uint8_t(0)));
	AddSendQueue(CEvohomeMsg(CEvohomeMsg::pktreq, GetOpenThermBridgeID(), cmdOpenThermBridge).Add(uint8_t(0)).Add(uint8_t(0)).Add(uint8_t(0x1c)).Add(uint8_t(0)).Add(uint8_t(0)));
	AddSendQueue(CEvohomeMsg(CEvohomeMsg::pktreq, GetOpenThermBridgeID(), cmdOpenThermBridge).Add(uint8_t(0)).Add(uint8_t(0)).Add(uint8_t(0x73)).Add(uint8_t(0)).Add(uint8_t(0))); 
}


void CEvohomeRadio::SendRelayHeatDemand(uint8_t nDevNo, uint8_t nDemand)
{
	AddSendQueue(CEvohomeMsg(CEvohomeMsg::pktinf, 0, GetGatewayID(), cmdControllerHeatDemand).Add(nDevNo).Add(nDemand));
}

void CEvohomeRadio::UpdateRelayHeatDemand(uint8_t nDevNo, uint8_t nDemand)
{
	SendRelayHeatDemand(nDevNo, nDemand);
	m_RelayCheck[nDevNo] = _tRelayCheck(boost::get_system_time(), nDemand);
}


void CEvohomeRadio::SetRelayHeatDemand(uint8_t nDevNo, uint8_t nDemand)
{
	if (nDevNo < 64 || nDevNo >= 96 || GetGatewayID() == 0) //atm no reason to interfere with non custom relays
		return;
	std::lock_guard<std::mutex> l(m_mtxRelayCheck);
	UpdateRelayHeatDemand(nDevNo, nDemand);
}


void CEvohomeRadio::CheckRelayHeatDemand()
{
	for (const auto& it : m_RelayCheck)
	{
		if ((boost::get_system_time() - it.second.m_stLastCheck) > boost::posix_time::seconds(1202)) //avg seems around 1202-1203 but not clear how reference point derived
		{
			Debug(DEBUG_HARDWARE, "Relay: Refreshing heat demand devno=%d demand=%d", it.first, it.second.m_nDemand);
			UpdateRelayHeatDemand(it.first, it.second.m_nDemand);
		}
	}
}


void CEvohomeRadio::SendRelayKeepAlive()
{
	Debug(DEBUG_HARDWARE, "Relay: Sending keep alive");
	AddSendQueue(CEvohomeMsg(CEvohomeMsg::pktinf, 0, GetGatewayID(), cmdActuatorCheck).Add((uint8_t)0xFC).Add((uint8_t)0xC8));
}


void CEvohomeRadio::SendExternalSensor()
{
	if (GetGatewayID() == 0)
		return;
	double dbTemp = 0.0, dbUV = 0.0;
	std::vector<std::vector<std::string> > result;
	result = m_sql.safe_query("SELECT sValue FROM DeviceStatus WHERE (Name=='Outside')");//There could be different types depending on how data is received from WU etc.
	if (!result.empty())
	{
		std::vector<std::string> strarray;
		StringSplit(result[0][0], ";", strarray);
		if (!strarray.empty()) {
			dbTemp = atof(strarray[0].c_str());
			AddSendQueue(CEvohomeMsg(CEvohomeMsg::pktinf, 0, GetGatewayID(), cmdExternalSensor).Add((uint8_t)2).Add(static_cast<int16_t>(dbTemp * 100.0)).Add((uint8_t)1));
		}
		else
			return;
	}
	else
		return;

	//FIXME no light level data available UV from WU is only thing vaguely close (on dev system) without a real sensor
	result = m_sql.safe_query("SELECT sValue FROM DeviceStatus WHERE (Type==%d)", (int)pTypeUV);
	if (!result.empty()) {
		dbUV = atof(result[0][0].c_str());
		AddSendQueue(CEvohomeMsg(CEvohomeMsg::pktinf, 0, GetGatewayID(), cmdExternalSensor).Add((uint8_t)0).Add(static_cast<uint16_t>(dbUV * 39)).Add((uint8_t)2));
	}
	else
		return;
}


void CEvohomeRadio::SendZoneSensor()
{
	unsigned int ID;

	if (GetGatewayID() == 0)
		return;
	double dbTemp = 0.0;
	std::vector<std::vector<std::string> > result;
	result = m_sql.safe_query("SELECT Max(Unit) FROM DeviceStatus WHERE (HardwareID==%d) AND (Type==%d) AND (Unit>=40) AND (Unit<52)", m_HwdID, (int)pTypeEvohomeZone);

	int nDevCount = 0;
	if (!result.empty())
	{
		nDevCount = atoi(result[0][0].c_str());
	}
	else return;
	for (int i = 40; i <= nDevCount; ++i)
	{
		result = m_sql.safe_query("SELECT DeviceID, Name  FROM DeviceStatus WHERE (HardwareID==%d) AND (Type==%d) AND (Unit==%d)", m_HwdID, (int)pTypeEvohomeZone, i); // Get Zone Name and DeviceID
		if (!result.empty()) //Check that sensor number exists - this allows for deletion
		{
			//std::vector<std::string> sd = result[0];
			std::stringstream s_strid;
			std::string SensorName = result[0][1];
			//s_strid << std::hex << sd[0].c_str();
			s_strid << std::hex << result[0][0].c_str();
			s_strid >> ID;
			result = m_sql.safe_query("SELECT sValue FROM DeviceStatus WHERE (Type !=%d) AND (Name=='%q')", (int)pTypeEvohomeZone, SensorName.c_str()); // Get temperature from external sensor with matching Name
			if (result.size() == 1)
			{
				std::vector<std::string> strarray;
				StringSplit(result[0][0], ";", strarray);
				if (!strarray.empty())
					dbTemp = atof(strarray[0].c_str());
				Debug(DEBUG_HARDWARE, "Send Temp Zone msg Zone: %d DeviceID: 0x%x Name:%s Temp:%f ", i, ID, SensorName.c_str(), dbTemp);
				AddSendQueue(CEvohomeMsg(CEvohomeMsg::pktinf, 0, ID, cmdZoneTemp).Add((uint8_t)0).Add(static_cast<int16_t>(dbTemp * 100.0)));
				// Update the dummy Temp Zone device with the new temperature
				_tEVOHOME2 tsen;
				memset(&tsen, 0, sizeof(_tEVOHOME2));
				tsen.len = sizeof(_tEVOHOME2) - 1;
				tsen.type = pTypeEvohomeZone;
				tsen.subtype = sTypeEvohomeZone;
				tsen.zone = (uint8_t)i;
				tsen.temperature = static_cast<uint16_t>(dbTemp * 100);
				RFX_SETID3(ID, tsen.id1, tsen.id2, tsen.id3);
				sDecodeRXMessage(this, (const unsigned char *)&tsen, "Zone Temp", -1, nullptr);
			}
		}
	}
}

bool CEvohomeRadio::HandleLoopData(const char* data, size_t len)
{
	if (m_nBufPtr + len >= m_nBufSize)
	{
		Log(LOG_ERROR, "Buffer overflow");
		m_nBufPtr = 0;
		return false;
	}
	memcpy(m_buf + m_nBufPtr, data, len);
	m_nBufPtr += (int)len;
	m_nBufPtr = ProcessBuf(m_buf, m_nBufPtr);
	return true;
}

int CEvohomeRadio::ProcessBuf(char* buf, int size)
{
	int start = 0;

	for (int i = 0; i < size; ++i)
	{
		if (buf[i] == 0x11)//this appears to be a break character?
			start = i + 1;
		else if (buf[i] == 0x0A)//this is the end of packet marker...not sure if there is a CR before this?
		{
			if (i - start >= 2048) {
				Log(LOG_ERROR, "Message length exceeds max message size");
				start = i + 1;
				continue;
			}
			if (i != start) //skip empty messages
			{
				std::string msg = std::string(buf + start, i - start - 1);
				ProcessMsg(msg.c_str());
			}
			start = i + 1;
		}
	}
	if (start > 0)
		memmove(buf, buf + start, size - start);
	return size - start;
}


bool CEvohomeMsg::DecodePacket(const char* rawmsg)
{
	int cmdidx = 0;
	int nid = 0;
	std::string line(rawmsg);
	std::vector<std::string> tkns;
	boost::split(tkns, line, boost::is_any_of(" "), boost::token_compress_on);//There are sometimes 2 spaces between token 1 and 2 so we use token_compress_on to avoid an additional empty token
	for (int i = 0; i < (int)tkns.size(); i++)
	{
		std::string tkn(tkns[i]);
		if (i == 0)//this is some sort of status or flags but not sure what exactly
		{
		}
		else if (i == 1)
		{
			if (SetPacketType(tkn) != pktunk)
				SetFlag(flgpkt);
		}
		else if (cmdidx && i == cmdidx + 2) //payload starts 2 after command idx
		{
			if (!GetFlag(flgps))
			{
				//Log(LOG_ERROR, "No payload size - possible corrupt message");
				return false;
			}
			if (tkn.length() % 2)
			{
				//Log(LOG_ERROR, "Uneven payload - possible corrupt message");
				return false;
			}
			if (tkn.length() / 2 > m_nBufSize)
			{
				//Log(LOG_ERROR, "Payload exceeds max buffer size");
				return false;
			}
			int ps = 0;
			for (size_t j = 0; j < tkn.length(); j += 2)
			{
				unsigned int nHex;
				sscanf(tkn.substr(j, 2).c_str(), "%02x", &nHex);
				payload[ps++] = static_cast<uint8_t>(nHex);
			}
			if (ps == payloadsize)
			{
				SetFlag(flgpay);
			}
			else
			{
				//Log(LOG_ERROR, "Payload size does not match specified size from packet header");
				return false;
			}

		}
		else if (tkn.length() == 4)
		{
			sscanf(tkn.c_str(), "%04x", &command);
			SetFlag(flgcmd);
			if (!cmdidx)
				cmdidx = i;
		}
		else if (tkn.length() == 3)
		{
			if (tkn.find('-') == std::string::npos)
			{
				if (i == 2)
				{
					timestamp = (uint8_t)atoi(tkn.c_str());
					SetFlag(flgts);
				}
				else if (cmdidx && i == cmdidx + 1)
				{
					payloadsize = (uint8_t)atoi(tkn.c_str());
					SetFlag(flgps);
				}
			}
		}
		else
		{
			size_t nPos = tkn.find(':');
			if (nPos != std::string::npos)
			{
				if (nid >= 3)
				{
					//Log(LOG_ERROR, "Too many message ids - possible corrupt message");
					continue;
				}
				if (tkn.find('-') == std::string::npos)
				{
					id[nid] = tkn;
					SetFlag(flgid1 << nid);
				}
				nid++;
			}
			//else
				//Log(false, LOG_STATUS, "WARNING unrecognised message structure - possible corrupt message '%s' (%d)", tkn.c_str(), i);
		}
	}
	return IsValid();
}


void CEvohomeRadio::ProcessMsg(const char* rawmsg)
{
	CEvohomeMsg msg(rawmsg);
	Debug(DEBUG_HARDWARE, "RawMsg: .%s.", rawmsg);
	if (msg.IsValid())
	{
		if (GetControllerID() == 0xFFFFFF) // If we still have a dummy controller update the controller DeviceID list
		{
			for (int n = 0; n < 3; n++)
			{
				if (msg.id[n].GetIDType() == CEvohomeID::devController)//id type 1 is for controllers
				{
					for (unsigned int &i : MultiControllerID)
					{
						if (i == msg.GetID(n))
							break;
						if (i == 0)
						{
							i = msg.GetID(n);
							Log(LOG_STATUS, "Controller detected, ID:0x%x", i);
							break;
						}
					}
				}
			}
		}
		if (msg.id[0].GetIDType() == CEvohomeID::devBridge) //if we get a message from the OT Bridge capture it's ID
		{
                        if (!m_nOtbID)
                        {
                                m_nOtbID = msg.GetID(0);
                                Log(LOG_STATUS, "Opentherm bridge detected, ID:0x%x", m_nOtbID);
                         }		
		}
		if (msg.id[0].GetIDType() == CEvohomeID::devGateway) //if we just got an echo of a sent packet we don't need to process it
		{
			if (!m_nMyID)//If we haven't got our own id trap it here just in case we need it later on
				m_nMyID = msg.GetID(0);
			PopSendQueue(msg);
		}
		else
			DecodePayload(msg);
	}
	else
		Log(LOG_ERROR, "Invalid message structure - possible corrupt message");
}


bool CEvohomeRadio::DecodePayload(CEvohomeMsg& msg)
{
	auto pf = m_Decoders.find(msg.command);
	if (pf != m_Decoders.end())
	{
		bool ret = pf->second(msg);
		if (!ret)
			Log(LOG_ERROR, "Unable to decode payload for command %04x", msg.command);
		return ret;
	}
	Log(LOG_ERROR, "Unknown command %04x", msg.command);
	return false;
}


bool CEvohomeRadio::DumpMessage(CEvohomeMsg& msg)
{
	char tag[] = "DUMP_MSG";
	Debug(DEBUG_HARDWARE, "%s: CMD=%04x Len=%d", tag, msg.command, msg.payloadsize);
	std::string strpayload, strascii;
	char szTmp[1024];
	for (int i = 0; i < msg.payloadsize; i++)
	{
		sprintf(szTmp, "%02hhx", msg.payload[i]);
		strpayload += szTmp;
		sprintf(szTmp, "%c", msg.payload[i]);
		strascii += szTmp;
	}
	Debug(DEBUG_HARDWARE, "%s: payload=%s (ASCII)=%s", tag, strpayload.c_str(), strascii.c_str());
	return true;
}


int CEvohomeRadio::Bind(uint8_t nDevNo, unsigned char nDevType)//use CEvohomeID::devType atm but there could be additional specialisations
{
	int nGatewayID = GetGatewayID();
	if (nGatewayID == 0)
		return 0;
	uint8_t ID1;
	uint8_t ID2;
	uint8_t ID3;

	if (nDevType == CEvohomeID::devRelay)//Binding a relay to the HGI80
	{
		std::unique_lock<std::mutex> lock(m_mtxBindNotify);
		m_nBindID = 0;
		m_nBindIDType = nDevType;
		/*if(!m_cndBindNotify.wait_for(lock,boost::posix_time::seconds(60)))
			return 0;*/
		boost::system_time const timeout = boost::get_system_time() + boost::posix_time::seconds(60);//monotonic?
		while (m_nBindID == 0)
		{
			AddSendQueue(CEvohomeMsg(CEvohomeMsg::pktinf, 0, nGatewayID, cmdBinding).Add(nDevNo).Add((uint16_t)cmdControllerHeatDemand).Add(CEvohomeID(nGatewayID)).Add((uint8_t)0xFC).Add((uint16_t)cmdActuatorCheck).Add(CEvohomeID(nGatewayID)).Add((uint8_t)nDevNo).Add((uint16_t)cmdBinding).Add(CEvohomeID(nGatewayID)));
			if (m_cndBindNotify.wait_for(lock, std::chrono::duration<int>(5)) == std::cv_status::timeout && boost::get_system_time() > timeout)
				return 0;
		}

		AddSendQueue(CEvohomeMsg(CEvohomeMsg::pktinf, m_nBindID, cmdBinding).Add((uint8_t)0).Add((uint16_t)0xFFFF).Add(CEvohomeID(nGatewayID)));
		AddSendQueue(CEvohomeMsg(CEvohomeMsg::pktinf, 0, nGatewayID, 0x0009).Add(nDevNo).Add((uint8_t)0).Add((uint8_t)0xFF)); //not sure if 1st byte is devno 2nd byte can be 00 or 01
		AddSendQueue(CEvohomeMsg(CEvohomeMsg::pktinf, 0, nGatewayID, 0x1100).Add((uint8_t)0xFC).Add((uint16_t)0x1804).Add((uint16_t)0).Add((uint16_t)0x7FFF).Add((uint8_t)0x01)); //probably relay settings.. usually sent after cmd 0x0009

		return m_nBindID;
	}
	if (nDevType == CEvohomeID::devSensor) // Binding the HGI80 to the evohome controller as an outdoor sensor (there are other sensors)
	{
		std::unique_lock<std::mutex> lock(m_mtxBindNotify);
		m_nBindID = 0;
		m_nBindIDType = CEvohomeID::devController;

		boost::system_time const timeout = boost::get_system_time() + boost::posix_time::seconds(60);//monotonic?
		while (m_nBindID == 0)
		{
			AddSendQueue(CEvohomeMsg(CEvohomeMsg::pktinf, 0, nGatewayID, cmdBinding).Add((uint8_t)0).Add((uint16_t)cmdExternalSensor).Add(CEvohomeID(nGatewayID)).Add((uint8_t)2).Add((uint16_t)cmdExternalSensor).Add(CEvohomeID(nGatewayID)).Add((uint8_t)0).Add((uint16_t)cmdBinding).Add(CEvohomeID(nGatewayID)));
			if (m_cndBindNotify.wait_for(lock, std::chrono::duration<int>(5)) == std::cv_status::timeout && boost::get_system_time() > timeout)
				return 0;
		}
		AddSendQueue(CEvohomeMsg(CEvohomeMsg::pktinf, m_nBindID, cmdBinding).Add((uint8_t)0).Add((uint16_t)0xFFFF).Add(CEvohomeID(nGatewayID)));
		return m_nBindID;
	}
	if (nDevType == CEvohomeID::devZone) // Binding the HGI80 to the evohome controller as a zone temperature sensor
	{
		// Check that the max Device ID includes the zone temperature sensors
		std::vector<std::vector<std::string> > result;

		result = m_sql.safe_query("SELECT MAX(DeviceID) FROM DeviceStatus WHERE (HardwareID==%d) AND (Type==%d) AND (Unit>=40) AND (Unit<52)", m_HwdID, (int)pTypeEvohomeZone);
		unsigned int ID = 0;
		if (!result.empty())
		{
			std::stringstream s_strid;
			s_strid << std::hex << result[0][0].c_str();
			s_strid >> ID;
		}
		if (ID > m_MaxDeviceID)
			m_MaxDeviceID = ID + 1;
		else
			m_MaxDeviceID++;
		std::unique_lock<std::mutex> lock(m_mtxBindNotify);
		m_nBindID = 0;
		m_nBindIDType = CEvohomeID::devController;
		RFX_SETID3(m_MaxDeviceID, ID1, ID2, ID3);

		boost::system_time const timeout = boost::get_system_time() + boost::posix_time::seconds(60);//monotonic?
		while (m_nBindID == 0)
		{
			AddSendQueue(CEvohomeMsg(CEvohomeMsg::pktinf, 0, nGatewayID, cmdBinding).Add((uint8_t)0).Add((uint16_t)cmdZoneTemp).Add(ID1).Add(ID2).Add(ID3).Add((uint8_t)2).Add((uint16_t)cmdZoneTemp).Add(ID1).Add(ID2).Add(ID3).Add((uint8_t)0).Add((uint16_t)cmdBinding).Add(CEvohomeID(nGatewayID)));
			if (m_cndBindNotify.wait_for(lock, std::chrono::duration<int>(5)) == std::cv_status::timeout && boost::get_system_time() > timeout)
				return 0;
		}
		AddSendQueue(CEvohomeMsg(CEvohomeMsg::pktinf, m_nBindID, cmdBinding).Add((uint8_t)0).Add((uint16_t)0x30C9).Add(ID1).Add(ID2).Add(ID3));
		return m_MaxDeviceID;
	}
	return 0;
}


bool CEvohomeRadio::DecodeSetpoint(CEvohomeMsg& msg)//0x2309
{
	char tag[] = "ZONE_SETPOINT";

	if (msg.GetID(0) != GetControllerID() && msg.GetID(2) != GetControllerID()) // Filter out messages from other controllers
		return true;

	if (msg.payloadsize == 1) {
		Debug(DEBUG_HARDWARE, "%s: Request for zone %d", tag, msg.payload[0]);
		return true;
	}
	if (msg.payloadsize % 3 != 0) {
		Log(LOG_ERROR, "%s: Error decoding zone setpoint payload, size incorrect: %d", tag, msg.payloadsize);
		return false;
	}
	_tEVOHOME2 tsen;
	memset(&tsen, 0, sizeof(_tEVOHOME2));
	tsen.len = sizeof(_tEVOHOME2) - 1;
	tsen.type = pTypeEvohomeZone;
	tsen.subtype = sTypeEvohomeZone;
	RFX_SETID3(msg.GetID(0), tsen.id1, tsen.id2, tsen.id3) //this message can be received from other than the controller...is zone always valid though? (when a local override is in action we get different values one from the controller the other from the zone valve but the zone number is still ok)
		tsen.mode = zmNotSp;
	tsen.updatetype = updSetPoint;//setpoint

	for (int i = 0; i < msg.payloadsize; i += 3) {
		tsen.zone = msg.payload[i] + 1;
		tsen.temperature = msg.payload[i + 1] << 8 | msg.payload[i + 2];
		if (tsen.temperature == 0x7FFF)
		{
			Debug(DEBUG_HARDWARE, "%s: Warning setpoint not set for zone %d", tag, msg.payload[0]);
			continue;
		}
		SetMaxZoneCount(tsen.zone);//this should increase on startup as we poll all zones so we don't respond to changes here
		Debug(DEBUG_HARDWARE, "%s: Setting: %d: %d", tag, tsen.zone, tsen.temperature);
		//It appears that the controller transmits the current setpoint for all zones periodically this is presumably so
		//the zone controller can update to any changes as required
		//The zone controllers also individually transmit their own setpoint as it is currently set
		//presumably this will ordinarily update to correspond to the transmitted value from the controller
		//The exception appears to be for local overrides which may be possible to track by seeing if a change
		//occurs that does not correspond to the controller setpoint for a given zone
		if (msg.GetID(0) == GetControllerID())
			sDecodeRXMessage(this, (const unsigned char*)&tsen, "Setpoint", -1, m_Name.c_str());
		else if (AllSensors)
		{
			char zstrname[40];
			sprintf(zstrname, "Zone %d", tsen.zone);
			tsen.zone += 12; //zone number offset by 12
			Debug(DEBUG_HARDWARE, "%s: Setting: %d (0x%x): %d", tag, tsen.zone, msg.GetID(0), tsen.temperature);
			sDecodeRXMessage(this, (const unsigned char *)&tsen, zstrname, -1, nullptr);
		}
	}
	return true;
}


bool CEvohomeRadio::DecodeSetpointOverride(CEvohomeMsg& msg)//0x2349
{
	char tag[] = "ZONE_SETPOINT_MODE";

	if (msg.GetID(0) != GetControllerID()) // Filter out messages from other controllers
		return true;

	if (msg.payloadsize == 1) {
		Debug(DEBUG_HARDWARE, "%s: Request for zone %d", tag, msg.payload[0]);
		return true;
	}
	//reply is 7 bytes or 13 bytes with a date?
	if (msg.payloadsize != 7 && msg.payloadsize != 13) {
		Log(LOG_ERROR, "%s: Error decoding payload unknown size: %d", tag, msg.payloadsize);
		return false;
	}
	_tEVOHOME2 tsen;
	memset(&tsen, 0, sizeof(_tEVOHOME2));
	tsen.len = sizeof(_tEVOHOME2) - 1;
	tsen.type = pTypeEvohomeZone;
	tsen.subtype = sTypeEvohomeZone;
	RFX_SETID3(msg.GetID(0), tsen.id1, tsen.id2, tsen.id3) //will be id of controller so must use zone number

		tsen.zone = msg.payload[0] + 1;//controller is 0 so let our zones start from 1...
	if (tsen.zone > m_nMaxZones)
	{
		Log(LOG_ERROR, "%s: Error zone number out of bounds: %d", tag, tsen.zone);
		return false;
	}
	tsen.updatetype = updSetPoint;//setpoint
	tsen.temperature = msg.payload[1] << 8 | msg.payload[2];
	if (tsen.temperature == 0x7FFF)
	{
		Debug(DEBUG_HARDWARE, "%s: Warning setpoint not set for zone %d", tag, tsen.zone);
		return true;
	}
	SetMaxZoneCount(tsen.zone);//this should increase on startup as we poll all zones so we don't respond to changes here
	if (m_ZoneOverrideLocal[tsen.zone - 1] == zmWind || m_ZoneOverrideLocal[tsen.zone - 1] == zmLocal)
	{
		Debug(DEBUG_HARDWARE, "%s: A local override is in effect for zone %d", tag, tsen.zone);
		return true;
	}
	int nMode = ConvertMode(m_evoToDczOverrideMode, msg.payload[3]);
	if (nMode == -1)
	{
		Log(LOG_STATUS, "%s: WARNING unexpected mode %d", tag, msg.payload[3]);
		return false;
	}
	tsen.mode = static_cast<uint8_t>(nMode);
	tsen.controllermode = (uint8_t)ConvertMode(m_evoToDczControllerMode, GetControllerMode());
	if (msg.payloadsize == 13)
	{
		CEvohomeDateTime::DecodeDateTime(tsen, msg.payload, 7);
		Debug(DEBUG_HARDWARE, "%s: Setting: %d (0x%x): %d (%d=%s) %s", tag, tsen.zone, msg.GetID(0), tsen.temperature, tsen.mode, GetZoneModeName(tsen.mode), CEvohomeDateTime::GetStrDate(tsen).c_str());
	}
	else
	{
		Debug(DEBUG_HARDWARE, "%s: Setting: %d (0x%x): %d (%d=%s)", tag, tsen.zone, msg.GetID(0), tsen.temperature, tsen.mode, GetZoneModeName(tsen.mode));
	}

	sDecodeRXMessage(this, (const unsigned char *)&tsen, "Setpoint", -1, nullptr);
	return true;
}


bool CEvohomeRadio::DecodeZoneTemp(CEvohomeMsg& msg)//0x30C9
{
	char tag[] = "ZONE_TEMP";
	std::vector<std::vector<std::string> > result;

	if (msg.GetID(0) != GetControllerID()) // Filter out messages from other controllers
	{
		std::string zstrid(CEvohomeID::GetHexID(msg.GetID(0)));
		result = m_sql.safe_query("SELECT Unit FROM DeviceStatus WHERE (HardwareID==%d) AND (DeviceID == '%q')", m_HwdID, zstrid.c_str());
		if (result.empty()) // Check whether DeviceID has already been registered
			return true;
	}


	if (msg.payloadsize == 1) {
		Debug(DEBUG_HARDWARE, "%s: Request for zone temp %d", tag, msg.payload[0]);
		return true;
	}
	//blocks of 3 bytes
	if (msg.payloadsize < 3) {//check below does not trap 0 byte payload
		Log(LOG_ERROR, "%s: Error decoding zone temperature payload, size too small: %d", tag, msg.payloadsize);
		return false;
	}
	if (msg.payloadsize % 3 != 0) {
		Log(LOG_ERROR, "%s: Error decoding zone temperature payload, size incorrect: %d", tag, msg.payloadsize);
		return false;
	}

	bool bRefresh = false;
	_tEVOHOME2 tsen;
	memset(&tsen, 0, sizeof(_tEVOHOME2));
	tsen.len = sizeof(_tEVOHOME2) - 1;
	tsen.type = pTypeEvohomeZone;
	tsen.subtype = sTypeEvohomeZone;
	RFX_SETID3(msg.GetID(0), tsen.id1, tsen.id2, tsen.id3);
	for (int i = 0; i < msg.payloadsize; i += 3) {
		//if this is broadcast direct from the sensor then the zoneID is always 0 and we need to match on the device id if possible (use zone 0 to indicate this)
		//otherwise use the zone number...controller is 0 so let our zones start from 1...
		if (msg.GetID(0) == GetControllerID())
			tsen.zone = msg.payload[i] + 1;
		else
			tsen.zone = 0;
		tsen.temperature = msg.payload[i + 1] << 8 | msg.payload[i + 2];
		//this is sent for zones that use a zone temperature instead of the internal sensor.
		Debug(DEBUG_HARDWARE, "%s: Zone sensor msg: 0x%x: %d: %d", tag, msg.GetID(0), tsen.zone, tsen.temperature);
		if (tsen.temperature != 0x7FFF)//afaik this is the error value just ignore it right now as we have no way to report errors...also perhaps could be returned if DHW is not installed?
		{
			sDecodeRXMessage(this, (const unsigned char *)&tsen, "Zone Temp", -1, nullptr);
			if (msg.GetID(0) == GetControllerID())
				bRefresh = SetMaxZoneCount(tsen.zone);//this should increase on startup as we poll all zones so we don't respond to changes here
		}
	}

	if (msg.GetID(0) == GetControllerID()) {
		//msg from main unit..will be id of controller so must use zone number
		//DHW broadcasts on change?...I think DHW temp broadcasts when it changes but not the DHW state unless it's been manually changed on the controller
		if (msg.type == CEvohomeMsg::pktinf)
		{
			if (bRefresh) //this should only change when we're running normally to allow detection of new zones
				RequestZoneNames();//This can conflict with our startup polling but will still succeed ok
			RequestZoneState();//This can conflict with our startup polling but will still succeed ok
		}
	}
	else {//no zone number here so we'd need to do a lookup based on the ID to use this
		//msg from sensor itself
		if (AllSensors)
		{
			std::string zstrid(CEvohomeID::GetHexID(msg.GetID(0)));

			result = m_sql.safe_query("SELECT Unit FROM DeviceStatus WHERE (HardwareID==%d) AND (DeviceID == '%q') AND (Type == %d)", m_HwdID, zstrid.c_str(), (int)pTypeEvohomeZone);
			if (!result.empty()) // Update existing temp sensor with value directly from sensor
			{
				tsen.zone = (uint8_t)atoi(result[0][0].c_str());
				Debug(DEBUG_HARDWARE, "%s: Zone sensor msg: 0x%x: %d: %d", tag, msg.GetID(0), tsen.zone, tsen.temperature);
				sDecodeRXMessage(this, (const unsigned char *)&tsen, "Zone Temp", -1, nullptr);
			}
			else // If matching relay with same deviceID then create a new Zone Temp sensor with zone number offset by 12
			{
				result = m_sql.safe_query("SELECT Unit FROM DeviceStatus WHERE (HardwareID==%d) AND (DeviceID == '%q') AND (Type == %d)", m_HwdID, zstrid.c_str(), (int)pTypeEvohomeRelay);
				if (!result.empty())
				{
					tsen.zone = (uint8_t)(atoi(result[0][0].c_str()) + 12);
					char zstrname[40];
					sprintf(zstrname, "Zone %d", atoi(result[0][0].c_str()));
					Debug(DEBUG_HARDWARE, "%s: Zone sensor msg: 0x%x: %d: %d", tag, msg.GetID(0), tsen.zone, tsen.temperature);
					sDecodeRXMessage(this, (const unsigned char *)&tsen, zstrname, -1, nullptr);
				}
			}
		}
		if (msg.payloadsize != 3) {
			Debug(DEBUG_HARDWARE, "%s: WARNING: got a sensor temperature msg with an unexpected payload size: %d", tag, msg.payloadsize);
		}
		//in this case the zoneID is always 0 and hence is worthless
		if (msg.payload[0] != 0) {
			Debug(DEBUG_HARDWARE, "%s: WARNING: sensor reading with zone != 0: 0x%x - %d", tag, msg.GetID(0), msg.payload[0]);
		}
	}
	if ((msg.GetID(0) > m_MaxDeviceID))
		m_MaxDeviceID = msg.GetID(0);

	return true;
}


bool CEvohomeRadio::DecodeDHWState(CEvohomeMsg& msg)//1F41
{
	char tag[] = "DHW_STATE";

	if (msg.GetID(0) != GetControllerID()) // Filter out messages from other controllers
		return true;

	if (msg.payloadsize == 1) {
		Debug(DEBUG_HARDWARE, "%s: Request for DHW state %d", tag, msg.payload[0]);
		return true;
	}
	if (msg.payloadsize != 6 && msg.payloadsize != 12) {
		Log(LOG_ERROR, "%s: Error decoding DHW state / mode, size incorrect: %d", tag, msg.payloadsize);
		return false;
	}

	_tEVOHOME2 tsen;
	memset(&tsen, 0, sizeof(_tEVOHOME2));
	tsen.len = sizeof(_tEVOHOME2) - 1;
	tsen.type = pTypeEvohomeWater;
	tsen.subtype = sTypeEvohomeWater;
	RFX_SETID3(msg.GetID(0), tsen.id1, tsen.id2, tsen.id3) //will be id of controller so must use zone number

	tsen.zone = msg.payload[0] + 1;////NA to DHW...controller is 0 so let our zones start from 1...
	tsen.updatetype = updSetPoint;//state
        // m_DHWSetpoint defaults to 6000 until a value is read and stored
	tsen.temperature = msg.payload[1] ? m_DHWSetpoint : 0;//no longer just on or off for DHW
	if (tsen.temperature == 0xFF)// temperature = 255 if DHW not installed
		return true;
	int nMode = ConvertMode(m_evoToDczOverrideMode, msg.payload[2]);
	if (nMode == -1)
	{
		Log(LOG_STATUS, "%s: WARNING unexpected mode %d", tag, msg.payload[2]);
		return false;
	}
	tsen.mode = static_cast<uint8_t>(nMode);
	tsen.controllermode = (uint8_t)ConvertMode(m_evoToDczControllerMode, GetControllerMode());
	if (msg.payloadsize == 12)
	{
		CEvohomeDateTime::DecodeDateTime(tsen, msg.payload, 6);
		Debug(DEBUG_HARDWARE, "%s: Setting: %d: %d (%d=%s) %s", tag, tsen.zone, tsen.temperature, tsen.mode, GetZoneModeName(tsen.mode), CEvohomeDateTime::GetStrDate(tsen).c_str());
	}
	else
	{
		Debug(DEBUG_HARDWARE, "%s: Setting: %d: %d (%d=%s)", tag, tsen.zone, tsen.temperature, tsen.mode, GetZoneModeName(tsen.mode));
	}

	sDecodeRXMessage(this, (const unsigned char *)&tsen, "DHW", -1, nullptr);
	return true;
}


bool CEvohomeRadio::DecodeDHWTemp(CEvohomeMsg& msg)//1260
{
	char tag[] = "DHW_TEMP";

	// Filter out messages from other controllers
	// This also filters out messages sent direct from sensor as can't uniquely identify its DeviceID so added workaround of regularly requesting temp from controller
	if (msg.GetID(0) != GetControllerID())
		return true;

	if (msg.payloadsize == 1) {
		Debug(DEBUG_HARDWARE, "%s: Request for DHW temp %d", tag, msg.payload[0]);
		return true;
	}
	//blocks of 3 bytes...only ever seen a 3 byte message with DevNo 0x00
	if (msg.payloadsize < 3) {//check below does not trap 0 byte payload
		Log(LOG_ERROR, "%s: Error decoding DHW temperature payload, size too small: %d", tag, msg.payloadsize);
		return false;
	}
	if (msg.payloadsize % 3 != 0) {
		Log(LOG_ERROR, "%s: Error decoding DHW temperature payload, size incorrect: %d", tag, msg.payloadsize);
		return false;
	}
	if (msg.payloadsize != 3) {
		Debug(DEBUG_HARDWARE, "%s: WARNING: got a sensor temperature msg with an unexpected payload size: %d", tag, msg.payloadsize);
	}
	//for DHW DevNo is always 0 and not relevant
	if (msg.payload[0] != 0) {
		Debug(DEBUG_HARDWARE, "%s: WARNING: sensor reading with zone != 0: 0x%x - %d", tag, msg.GetID(0), msg.payload[0]);
	}

	_tEVOHOME2 tsen;
	memset(&tsen, 0, sizeof(_tEVOHOME2));
	tsen.len = sizeof(_tEVOHOME2) - 1;
	tsen.type = pTypeEvohomeWater;
	tsen.subtype = sTypeEvohomeWater;
	RFX_SETID3(msg.GetID(0), tsen.id1, tsen.id2, tsen.id3);

	for (int i = 0; i < msg.payloadsize; i += 3) {
		tsen.zone = msg.payload[i] + 1;//we're using zone 0 to trigger a lookup on ID rather than zone number (not relevant for DHW)
		tsen.temperature = msg.payload[i + 1] << 8 | msg.payload[i + 2];
		Debug(DEBUG_HARDWARE, "%s: DHW sensor msg: 0x%x: %d: %d", tag, msg.GetID(0), tsen.zone, tsen.temperature);
		if (tsen.temperature != 0x7FFF)// DHW is not installed, discard value
			sDecodeRXMessage(this, (const unsigned char *)&tsen, "DHW Temp", -1, nullptr);
	}

	return true;
}


bool CEvohomeRadio::DecodeDHWSettings(CEvohomeMsg& msg)//10a0
{
        char tag[] = "DHW_SETTINGS";

        // Filter out messages from other controllers
        // This also filters out messages sent direct from sensor as can't uniquely identify its DeviceID so added workaround of regularly requesting temp from control$
        if (msg.GetID(0) != GetControllerID())
                return true;

        if (msg.payloadsize != 6) {
                Log(LOG_STATUS, "%s: ERROR: DHW settings msg with an unexpected payload size: %d", tag, msg.payloadsize);
                return false;
        }

        //for DHW DevNo is always 0 and not relevant
        if (msg.payload[0] != 0) {
                Debug(DEBUG_HARDWARE, "%s: WARNING: sensor reading with zone != 0: 0x%x - %d", tag, msg.GetID(0), msg.payload[0]);
		return true;
        }

	// Store the m_DHWSetpoint for whenever the DHW Setpoint is used
        m_DHWSetpoint = msg.payload[1] << 8 | msg.payload[2];
        Debug(DEBUG_HARDWARE, "%s: DHW Setpoint Stored = %d C", tag, m_DHWSetpoint);

        // The DHW Overrun time is in byte 4
        Debug(DEBUG_HARDWARE, "%s: DHW Overrun Time = %d mins", tag, msg.payload[3]);
        // The DHW Differential is in byte 5 and 6
        Debug(DEBUG_HARDWARE, "%s: DHW Differential Temperature = %d C", tag, msg.payload[4] << 8 | msg.payload[5]);

        return true;
}


bool CEvohomeRadio::DecodeControllerMode(CEvohomeMsg& msg)//2E04
{
	char tag[] = "CONTROLLER_MODE";

	if (msg.GetID(0) != GetControllerID()) // Filter out messages from other controllers
		return true;

	if (msg.payloadsize == 1) {
		Debug(DEBUG_HARDWARE, "%s: Request for controller mode %d", tag, msg.payload[0]);
		return true;
	}
	if (msg.payloadsize != 8) {
		Log(LOG_ERROR, "%s: Error decoding controller mode, size incorrect: %d", tag, msg.payloadsize);
		return false;
	}

	_tEVOHOME1 tsen;
	memset(&tsen, 0, sizeof(_tEVOHOME1));
	tsen.len = sizeof(_tEVOHOME1) - 1;
	tsen.type = pTypeEvohome;
	tsen.subtype = sTypeEvohome;
	RFX_SETID3(msg.GetID(0), tsen.id1, tsen.id2, tsen.id3);

	int nControllerMode = msg.payload[0];
	int nMode = ConvertMode(m_evoToDczControllerMode, (uint8_t)nControllerMode);//this converts to the modes originally setup with the web client ver
	if (nMode == -1)
	{
		Log(LOG_STATUS, "%s: WARNING unexpected mode %d", tag, nControllerMode);
		return false;
	}
	tsen.status = static_cast<uint8_t>(nMode);
	CEvohomeDateTime::DecodeDateTime(tsen, msg.payload, 1);
	tsen.mode = msg.payload[7];//1 is tmp 0 is perm
	Debug(DEBUG_HARDWARE, "%s: Setting: (%d=%s) (%d=%s) %s", tag, tsen.status, GetControllerModeName(tsen.status), tsen.mode, tsen.mode ? "Temporary" : "Permanent", CEvohomeDateTime::GetStrDate(tsen).c_str());
	SendControllerMode(tsen, "Controller Mode");

	if (SetControllerMode((uint8_t)nControllerMode))//if only the until time changed we should be ok as the unit will broadcast a new controller mode when the current mode ends
		RequestZoneState();//This can conflict with our startup polling but will still succeed ok
	return true;
}


bool CEvohomeRadio::DecodeSysInfo(CEvohomeMsg& msg)//10e0
{
	char tag[] = "SYSINFO";

	if (msg.GetID(0) != GetControllerID()) // Filter out messages from other controllers
		return true;

	if (msg.payloadsize == 1) {
		Debug(DEBUG_HARDWARE, "%s: Request for sysinfo %d", tag, msg.payload[0]);
		return true;
	}
	if (msg.payloadsize != 38) {
		Log(LOG_ERROR, "%s: Error decoding sysinfo, unknown packet size: %d", tag, msg.payloadsize);
		return false;
	}
	//Not sure what the first 10 bytes are for..some are masked anyway...the first bytes were always 000002FF in the captures I saw
	int nAppVer = msg.payload[5]; // does byte 4 go with the 1st date
	CEvohomeDate edt, edtp2;
	msg.Get(edt, 10).Get(edtp2);
	msg.payload[38] = '\0';//presumably not null terminated if name consumes all available bytes in the payload
	SetControllerName((const char*)&msg.payload[msg.GetPos()]);
	Log(LOG_STATUS, "%s: d1 %s App Ver %d (%s) Name %s", tag, edt.GetStrDate().c_str(), nAppVer, edtp2.GetStrDate().c_str(), &msg.payload[msg.GetPos()]);
	return true;
}


bool CEvohomeRadio::DecodeZoneName(CEvohomeMsg& msg)
{
	char tag[] = "ZONE_NAME";
	std::vector<std::vector<std::string> > result;

	if (msg.GetID(0) != GetControllerID()) // Filter out messages from other controllers
		return true;

	if (msg.payloadsize == 2) {
		Debug(DEBUG_HARDWARE, "%s: Request for zone name %d", tag, msg.payload[0]);
		return true;
	}
	if (msg.payloadsize != 22) {
		Log(LOG_ERROR, "%s: Error decoding zone name, unknown packet size: %d", tag, msg.payloadsize);
		return false;
	}
	if (memcmp(&msg.payload[2], m_szNameErr, 18) == 0)
	{
		Debug(DEBUG_HARDWARE, "%s: Warning zone name not set: %d", tag, msg.payload[0] + 1);
		m_bStartup[0] = false;
		return true;
	}
	msg.payload[22] = '\0';//presumably not null terminated if name consumes all available bytes in the payload
	int nZone = msg.payload[0] + 1;
	SetMaxZoneCount((uint8_t)nZone);//this should increase on startup as we poll all zones so we don't respond to changes here
	SetZoneName(msg.payload[0], (const char*)&msg.payload[2]);
	Debug(DEBUG_HARDWARE, "%s: %d: Name %s", tag, nZone, &msg.payload[2]);
	if (m_bStartup[0] && nZone < m_nMaxZones)
		RequestZoneStartupInfo((uint8_t)nZone);

	// Update any zone names which are still the defaults
	result = m_sql.safe_query("SELECT Name FROM Devicestatus WHERE ((HardwareID==%d) AND (Type==%d) AND (Unit == %d) AND (Name == 'Zone Temp')) OR ((HardwareID==%d) AND (Type==%d) AND (Unit == %d) AND (Name == 'Setpoint'))", m_HwdID, (int)pTypeEvohomeZone, nZone, m_HwdID, (int)pTypeEvohomeZone, nZone);
	if (!result.empty())
		m_sql.safe_query("UPDATE Devicestatus SET Name='%q' WHERE (HardwareID==%d) AND (Type==%d) AND (Unit == %d)", (const char*)&msg.payload[2], m_HwdID, (int)pTypeEvohomeZone, nZone);
	result = m_sql.safe_query("SELECT Name FROM Devicestatus WHERE (HardwareID==%d) AND (Type==%d) AND (Unit == %d) AND (Name == 'Zone')", m_HwdID, (int)pTypeEvohomeRelay, nZone);
	if (!result.empty())
		m_sql.safe_query("UPDATE Devicestatus SET Name='%q' WHERE (HardwareID==%d) AND (Type==%d) AND (Unit == %d)", (const char*)&msg.payload[2], m_HwdID, (int)pTypeEvohomeRelay, nZone);

	return true;
}


bool CEvohomeRadio::DecodeZoneInfo(CEvohomeMsg& msg)
{
	char tag[] = "ZONE_INFO";

	if (msg.GetID(0) != GetControllerID()) // Filter out messages from other controllers
		return true;

	if (msg.payloadsize == 1) {
		Debug(DEBUG_HARDWARE, "%s: Request for zone info %d", tag, msg.payload[0]);
		return true;
	}
	if (msg.payloadsize < 6) {
		Log(LOG_ERROR, "%s: Error decoding zone info, packet size too small: %d", tag, msg.payloadsize);
		return false;
	}
	if (msg.payloadsize % 6 != 0) {
		Log(LOG_ERROR, "%s: Error decoding zone info, incorrect packet size: %d", tag, msg.payloadsize);
		return false;
	}
	for (int i = 0; i < msg.payloadsize; i += 6) {
		uint8_t nZone, nFlags;
		CEvohomeTemp min, max;
		msg.Get(nZone).Get(nFlags).Get(min).Get(max);
		nZone++;
		if (!min.IsValid() && !max.IsValid())
		{
			Debug(DEBUG_HARDWARE, "%s: Warning zone info not set %d", tag, nZone);
			continue;
		}
		SetMaxZoneCount(nZone);//this should increase on startup as we poll all zones so we don't respond to changes here
		Debug(DEBUG_HARDWARE, "%s: %d: Min %.1f Max %.1f Flags %d %s", tag, nZone, min.GetTemp(), max.GetTemp(), nFlags, CEvohomeZoneFlags::GetFlags(nFlags).c_str());
	}

	return true;
}


bool CEvohomeRadio::DecodeZoneWindow(CEvohomeMsg& msg)
{
	char tag[] = "ZONE_WINDOW";

	if (msg.GetID(0) != GetControllerID() && msg.GetID(2) != GetControllerID()) // Filter out messages from other controllers
		return true;

	if (msg.payloadsize == 1) {
		Debug(DEBUG_HARDWARE, "%s: Request for zone window %d", tag, msg.payload[0]);
		return true;
	}
	if (msg.payloadsize < 3) {
		Log(LOG_ERROR, "%s: Error decoding command, packet size too small: %d", tag, msg.payloadsize);
		return false;
	}
	_tEVOHOME2 tsen;
	memset(&tsen, 0, sizeof(_tEVOHOME2));
	tsen.len = sizeof(_tEVOHOME2) - 1;
	tsen.type = pTypeEvohomeZone;
	tsen.subtype = sTypeEvohomeZone;
	RFX_SETID3(msg.GetID(0), tsen.id1, tsen.id2, tsen.id3)

		uint8_t nWindow, nMisc;
	msg.Get(tsen.zone).Get(nWindow).Get(nMisc);//not sure what the last byte is seems to always be 0
	if (tsen.zone >= m_nMaxZones)
	{
		Log(LOG_ERROR, "%s: Error zone number out of bounds: %d", tag, tsen.zone + 1);
		return false;
	}
	tsen.mode = (uint8_t)(nWindow ? zmWind : zmAuto);
	tsen.updatetype = updOverride;//zone modde override (window / local)
	m_ZoneOverrideLocal[tsen.zone] = static_cast<zoneModeType>(tsen.mode);

	tsen.zone++;
	SetMaxZoneCount(tsen.zone);//this should increase on startup as we poll all zones so we don't respond to changes here

	if (nWindow != 0 && nWindow != 0xC8)
		Debug(DEBUG_HARDWARE, "%s: Unexpected zone state Window=%d", tag, nWindow);
	if (nMisc != 0)
		Debug(DEBUG_HARDWARE, "%s: Unexpected zone state nMisc=%d", tag, nMisc);
	Debug(DEBUG_HARDWARE, "%s: %d: Window %d", tag, tsen.zone, nWindow);

	if (msg.GetID(0) == GetControllerID())
		sDecodeRXMessage(this, (const unsigned char *)&tsen, "Zone Window", -1, nullptr);

	return true;
}


bool CEvohomeRadio::DecodeBinding(CEvohomeMsg& msg)
{
	char tag[] = "BINDING";
	if (msg.payloadsize < 6) {
		Log(LOG_ERROR, "%s: Error decoding binding, packet size too small: %d", tag, msg.payloadsize);
		return false;
	}
	if (msg.payloadsize % 6 != 0) {
		Log(LOG_ERROR, "%s: Error decoding binding, incorrect packet size: %d", tag, msg.payloadsize);
		return false;
	}
	for (int i = 0; i < msg.payloadsize; i += 6) {
		uint8_t nDevNo;
		uint16_t nCmd;
		CEvohomeID idDev;
		msg.Get(nDevNo).Get(nCmd).Get(idDev);
		Debug(DEBUG_HARDWARE, "%s: Dev No %d: Cmd 0x%04x DeviceID 0x%06x (%s)", tag, nDevNo, nCmd, idDev.GetID(), idDev.GetStrID().c_str());
	}
	if (msg.type == CEvohomeMsg::pktwrt)
	{
		std::lock_guard<std::mutex> lock(m_mtxBindNotify);
		if (msg.id[0].GetIDType() == m_nBindIDType)
		{
			m_nBindID = msg.GetID(0);
			m_cndBindNotify.notify_one();
		}
	}

	return true;
}


void CEvohomeRadio::RXRelay(uint8_t nDevNo, uint8_t nDemand, int nID)
{
	_tEVOHOME3 tsen;
	memset(&tsen, 0, sizeof(_tEVOHOME3));
	tsen.len = sizeof(_tEVOHOME3) - 1;
	tsen.type = pTypeEvohomeRelay;
	tsen.subtype = sTypeEvohomeRelay;
	RFX_SETID3(nID, tsen.id1, tsen.id2, tsen.id3);
	tsen.devno = nDevNo;
	tsen.demand = nDemand;
	tsen.updatetype = CEvohomeRadio::updDemand;
	sDecodeRXMessage(this, (const unsigned char *)&tsen, nullptr, -1, m_Name.c_str());
}

bool CEvohomeRadio::DecodeHeatDemand(CEvohomeMsg& msg)
{
	//there is an interesting page on temperature control @ http://newton.ex.ac.uk/teaching/cdhw/Feedback/ControlTypes.html
	char tag[] = "HEAT_DEMAND";

	if (msg.GetID(0) != GetControllerID() && msg.GetID(2) != GetControllerID()) // Filter out messages from other controllers
		return true;

	if (msg.payloadsize != 2) {
		Log(LOG_ERROR, "%s: Error decoding heat demand, unknown packet size: %d", tag, msg.payloadsize);
		return false;
	}
	int nDevNo = msg.payload[0];
	int nDemand = msg.payload[1];
	std::string szSourceType("Unknown"), szDevType("Unknown");
	if (msg.command == 0x0008)
	{
		//Demand (0x0008 for relays) is handled as a % (i.e. nDemand/200*100) (200=0xc8) where 200/200 corresponds to 100% of the cycle period (start of period determined by 3B00 ACTUATOR_CHECK message)
		//So where 100% is always on then 50% is half on half off per cycle i.e. 6 cycles per hour = 10 minutes per cycle with 5 mins on & 5 mins off etc,
		//presumably there are some settings (0x1100) that give the number of cycles per hour which would determine the length of each period
		if (msg.GetID(0) == GetControllerID())
			szSourceType = "Controller";
		else if (msg.GetID(0) == GetGatewayID())
			szSourceType = "Gateway";
	}
	else if (msg.command == 0x3150) //heat demand for zone is also a % (as above) of the proportional band (a temperature difference) so if the proportional band is 2 degrees and we are 1 degree from set point the demand is 50%
	{
		if (nDevNo <= 12)
			nDevNo++; //Need to add 1 to give correct zone numbers
		RXRelay(static_cast<uint8_t>(nDevNo), static_cast<uint8_t>(nDemand), msg.GetID(0)); // adding DeviceID creates multiple devices for zones with mutiple sensors
		szSourceType = "Zone";
	}

	if (nDevNo == 0xfc)//252...afaik this is also some sort of broadcast channel so maybe there is more to this device number than representing the boiler
	{
		szDevType = "Boiler"; //Boiler demand
		if (msg.command == 0x0008) //discard this type of boiler demand message sent from the controller as they are always zero and the 0x3150 messages contain actual demand
			return true;
	}
	else if (nDevNo == 0xfa)//250
	{
		szDevType = "DHW"; //DHW zone valve
		RequestDHWState();//Trying to link the DHW state refresh to the heat demand...will be broadcast when the controller turns on or off DHW but maybe not if the heat demand doesn't change? (e.g. no heat demand but controller DHW state goes from off to on)
	        RequestDHWSettings();
 	}
	else if (nDevNo == 0xf9)//249
		szDevType = "Heating"; //Central Heating zone valve

	if (msg.command == 0x0008)
	{
		if (nDevNo < 12)
			nDevNo++; //Need to add 1 to give correct zone numbers
		RXRelay(static_cast<uint8_t>(nDevNo), static_cast<uint8_t>(nDemand), msg.GetID(0));
	}

	Debug(DEBUG_HARDWARE, "%s: %s (0x%x) DevNo 0x%02x %d (0x%x)", tag, szSourceType.c_str(), msg.GetID(0), nDevNo, nDemand, msg.command);

	return true;
}

void CEvohomeRadio::UpdateSwitch(const unsigned char Idx, const bool bOn, const std::string& defaultname)
{
	char szIdx[10];
	sprintf(szIdx, "%X%02X%02X%02X", 0, 0, 0, Idx);
	std::vector<std::vector<std::string> > result;
	result = m_sql.safe_query("SELECT Name,nValue,sValue FROM DeviceStatus WHERE (HardwareID==%d) AND (DeviceID=='%q')", m_HwdID, szIdx);
	if (!result.empty())
	{
		//check if we have a change, if not do not update it
		int nvalue = atoi(result[0][1].c_str());
		if ((!bOn) && (nvalue == 0))
			return;
		if ((bOn && (nvalue != 0)))
			return;
	}

	//Send as Lighting 2
	tRBUF lcmd;
	memset(&lcmd, 0, sizeof(RBUF));
	lcmd.LIGHTING2.packetlength = sizeof(lcmd.LIGHTING2) - 1;
	lcmd.LIGHTING2.packettype = pTypeLighting2;
	lcmd.LIGHTING2.subtype = sTypeAC;
	lcmd.LIGHTING2.id1 = 0;
	lcmd.LIGHTING2.id2 = 0;
	lcmd.LIGHTING2.id3 = 0;
	lcmd.LIGHTING2.id4 = Idx;
	lcmd.LIGHTING2.unitcode = 1;
	int level = 15;
	if (!bOn)
	{
		level = 0;
		lcmd.LIGHTING2.cmnd = light2_sOff;
	}
	else
	{
		level = 15;
		lcmd.LIGHTING2.cmnd = light2_sOn;
	}
	lcmd.LIGHTING2.level = (uint8_t)level;
	lcmd.LIGHTING2.filler = 0;
	lcmd.LIGHTING2.rssi = 12;
	sDecodeRXMessage(this, (const unsigned char*)&lcmd.LIGHTING2, defaultname.c_str(), 255, m_Name.c_str());
}

bool CEvohomeRadio::DecodeActuatorCheck(CEvohomeMsg& msg)
{
	char tag[] = "ACTUATOR_CHECK"; //this is used to synchronise time periods for each relay bound to a controller i.e. all relays get this message and use it to determine when to start each cycle (demand is just a % of the cycle length)
	if (msg.payloadsize != 2) {
		Log(LOG_ERROR, "%s: Error decoding command, unknown packet size: %d", tag, msg.payloadsize);
		return false;
	}
	int nDevNo = msg.payload[0];
	int nDemand = msg.payload[1];
	std::string szDevType("Unknown");

	if (nDevNo == 0xfc)//252...afaik this is also some sort of broadcast channel so maybe there is more to this device number than representing the boiler
		szDevType = "All";// not sure if any other device would be valid here??

	Debug(DEBUG_HARDWARE, "%s: DevNo 0x%02x %s: %d", tag, nDevNo, szDevType.c_str(), nDemand);
	return true;
}


bool CEvohomeRadio::DecodeActuatorState(CEvohomeMsg& msg)
{
	char tag[] = "ACTUATOR_STATE";
	// If there is an OT Bridge the controller RQs the OT Bridge every minute with a payload size of 1
	if (msg.payloadsize == 1) {
		//      A payload of size 1 is normally just 0x00
		return true;
	}
	// The R8810A OT Bridge responds to the RQ with a RP with payload size of 6
	// The R8820A OT Bridge responds to the RQ with a RP with payload side of 9
	if ((msg.payloadsize == 6) || (msg.payloadsize == 9)) {
		// msg.payload[1] is the Relative modulation level
		bool bExists = CheckPercentageSensorExists(17, 1);
		if ((msg.payload[1] != 0) || (bExists))
		{
			SendPercentageSensor(17, 1, 255, static_cast<float>(msg.payload[1]), "Relative modulation level");
		}
		// msg.payload[3] contains the Flame Status as a bit mask on Bit 3
		bool bFlameOn{ false };
		if (msg.payload[3] & (1 << 3)) {
			bFlameOn = true;
		}
		// Record the Flame status in the same way that the OTGW hardware device currently does
		UpdateSwitch(113, bFlameOn, "FlameOn");

		if (msg.payloadsize == 9) {
			// The CH Setpoint is returned back in the R8820A OT Bridge
			SendTempSensor(1, 255, msg.payload[7], "Control Setpoint");
		}

		if (msg.payloadsize == 6)
			Debug(DEBUG_HARDWARE, "%s: R8810A OT Bridge full payload %02X%02X%02X%02X%02X%02X, packet size: %d", tag, msg.payload[0], msg.payload[1], msg.payload[2], msg.payload[3], msg.payload[4], msg.payload[5], msg.payloadsize);
		else if (msg.payloadsize == 9)
			Debug(DEBUG_HARDWARE, "%s: R8820A OT Bridge full payload %02X%02X%02X%02X%02X%02X%02X%02X%02X, packet size: %d", tag, msg.payload[0], msg.payload[1], msg.payload[2], msg.payload[3], msg.payload[4], msg.payload[5], msg.payload[6], msg.payload[7], msg.payload[8], msg.payloadsize);

		return true;
	}
	// All other relays should have a payload size of 3	
	if (msg.payloadsize != 3) {
		Log(LOG_ERROR, "%s: Error decoding command, unknown packet size: %d", tag, msg.payloadsize);
		return false;
	}
	int nDevNo = msg.payload[0];
	int nDemand = msg.payload[1]; //(0 for off or 0xc8 i.e. 100% for on)
	//The relay does not appear to always announce its state but this is probably due to the wireless signal and collisions etc

	Debug(DEBUG_HARDWARE, "%s: ID:0x%06x (%s) DevNo 0x%02x: %d", tag, msg.GetID(0), msg.GetStrID(0).c_str(), nDevNo, nDemand);
	RXRelay(static_cast<uint8_t>(0xFF), static_cast<uint8_t>(nDemand));//devno is always 0 and therefore not valid
	
	//Log all received relay activity (green led) to a device, note this is different from Heat Demand
        bool bRelayOn( false );
        if (nDemand == 0xc8) {
                bRelayOn = true;
        }
        char zstrname[40];
        sprintf(zstrname, "Zone Relay %06x", msg.GetID(0));
        UpdateSwitch(msg.GetID(0), bRelayOn, zstrname);

	return true;
}

bool CEvohomeRadio::DecodeOpenThermBridge(CEvohomeMsg& msg)
{
	char tag[] = "OPENTHERM_BRIDGE";

	// Only look for responses from the OT Bridge 
	if (msg.GetID(0) != GetOpenThermBridgeID())
		return true;

	// All OT messages should have a payload size of 5	
	if (msg.payloadsize != 5) {
		Log(LOG_ERROR, "%s: Error decoding command, unknown packet size: %d", tag, msg.payloadsize);
		return false;
	}
	// The OT command response is in byte 4 and 5
	int nOTResponse = msg.payload[3] << 8 | msg.payload[4];
	// Check if f8.8 field is negative. Bit 15 will be 1 if negative
	if (nOTResponse & (1 << 15)) {
		nOTResponse = - (0x10000 - nOTResponse);
	}
	float fOTResponse = static_cast<float>(nOTResponse) / 256.0F;

	// The OT commands are as per the OT Specification
        // 00 (ID.00) = Status
        if (msg.payload[2] == 0x00) {
		// Record all status flags in the same way that the OTGW hardware device currently does
		// However Evohome seems not to use all of them
		bool bCH_enabled=(nOTResponse & (1 << 8));
			UpdateSwitch(101,bCH_enabled,"CH_enabled");
		bool bDHW_enabled=(nOTResponse & (1 << 9));
			UpdateSwitch(102,bDHW_enabled,"DHW_enabled");
		bool bCooling_enable=(nOTResponse & (1 << 10));
			UpdateSwitch(103,bCooling_enable,"Cooling_enable");
		bool bOTC_active=(nOTResponse & (1 << 11));
			UpdateSwitch(104,bOTC_active,"OTC_active");
		bool bCH2_enabled=(nOTResponse & (1 << 12));
			UpdateSwitch(105,bCH2_enabled,"CH2_enabled");

		bool bFault_indication=(nOTResponse & (1 << 0));
			UpdateSwitch(110,bFault_indication,"Fault_indication");
		bool bCH_active=(nOTResponse & (1 << 1));
			UpdateSwitch(111,bCH_active,"CH_active");
		bool bDHW_active=(nOTResponse & (1 << 2));
			UpdateSwitch(112,bDHW_active,"DHW_active");
		bool bFlameOn=(nOTResponse & (1 << 3));
			UpdateSwitch(113,bFlameOn,"FlameOn");
		bool bCooling_Mode_Active=(nOTResponse & (1 << 4));
			UpdateSwitch(114,bCooling_Mode_Active,"Cooling_Mode_Active");
		bool bCH2_Active=(nOTResponse & (1 << 5));
			UpdateSwitch(115,bCH2_Active,"CH2_Active");
		bool bDiagnosticEvent=(nOTResponse & (1 << 6));
			UpdateSwitch(116,bDiagnosticEvent,"DiagnosticEvent");

                Debug(DEBUG_HARDWARE, "%s: Master Status %02X Slave Status %02X", tag, msg.payload[3], msg.payload[4]);
                return true;
        }
	// 05 (ID.05) = Fault Code
	if (msg.payload[2] == 0x05) {
		SendCustomSensor(0, 5, 255, static_cast<float>(msg.payload[3]), "Application fault flags", "");
		SendCustomSensor(1, 5, 255, static_cast<float>(msg.payload[4]), "OEM fault code", "");

		Debug(DEBUG_HARDWARE, "%s: Application-specific flags %02X OEM fault code %02X", tag, msg.payload[3], msg.payload[4]);
		return true;
	}
	// 11 (ID.17) = Relative modulation level
	if (msg.payload[2] == 0x11) {
		bool bExists = CheckPercentageSensorExists(17, 1);
		if ((fOTResponse != 0) || (bExists))
		{
			SendPercentageSensor(17, 1, 255, fOTResponse, "Relative modulation level");
		}
		Debug(DEBUG_HARDWARE, "%s: Relative modulation level = %.2f %%", tag, fOTResponse);
		return true;
	}
	// 12 (ID.18) = CH water pressure
	if (msg.payload[2] == 0x12) {
		SendPressureSensor(0, 18, 255, fOTResponse, "CH Water Pressure");

		Debug(DEBUG_HARDWARE, "%s: CH water pressure = %.2f bar", tag, fOTResponse);
		return true;
	}
	// 13 (ID.19) = DHW flow rate
	if (msg.payload[2] == 0x13) {
		SendWaterflowSensor(0, 19, 255, fOTResponse, "DHW flow rate");

		Debug(DEBUG_HARDWARE, "%s: DHW flow rate = %.2f l/min", tag, fOTResponse);
		return true;
	}
	// 19 (ID.25) = Boiler Water Temperature
	if (msg.payload[2] == 0x19) {
		SendTempSensor(25, 255, fOTResponse, "Boiler Water Temperature");

		Debug(DEBUG_HARDWARE, "%s: Boiler Water Temperature = %.2f C", tag, fOTResponse);
		return true;
	}
	// 1A (ID.26) = DHW Temperature
	if (msg.payload[2] == 0x1a) {
		SendTempSensor(26, 255, fOTResponse, "DHW Temperature");

		Debug(DEBUG_HARDWARE, "%s: DHW Temperature = %.2f C", tag, fOTResponse);
		return true;
	}
        // 1B (ID.27) = Outside Temperature
        if (msg.payload[2] == 0x1b) {
                SendTempSensor(27, 255, fOTResponse, "Outside Temperature");

                Debug(DEBUG_HARDWARE, "%s: Outside Temperature = %.2f C %02X %02X", tag, fOTResponse, msg.payload[3], msg.payload[4]);
                return true;
        }
	// 1C (ID.28) = Return Water Temperature
	if (msg.payload[2] == 0x1c) {
		SendTempSensor(28, 255, fOTResponse, "Return Water Temperature");

		Debug(DEBUG_HARDWARE, "%s: Return Water Temperature = %.2f C", tag, fOTResponse);
		return true;
	}
	// 73 (ID.115) = OEM diagnostic code
	if (msg.payload[2] == 0x73) {
		SendCustomSensor(0, 115, 255, static_cast<float>(nOTResponse), "OEM diagnostic code", "");

		Debug(DEBUG_HARDWARE, "%s: OEM diagnostic code = %d", tag, nOTResponse);
		return true;
	}
	return true;
}

bool CEvohomeRadio::DecodeOpenThermSetpoint(CEvohomeMsg& msg)
{
	char tag[] = "OPENTHERM_SETPOINT";

        // Only look for responses from the OT Bridge
        if (msg.GetID(0) != GetOpenThermBridgeID())
                return true;

	// All OT messages should have a payload size of 3
	if (msg.payloadsize != 3) {
		Log(LOG_ERROR, "%s: Error decoding command, unknown packet size: %d", tag, msg.payloadsize);
		return false;
	}

	// The OT Control Setpoint is in byte 2 and 3
	float fOTSetpoint = static_cast<float>(msg.payload[1] << 8 | msg.payload[2]) / 100.0F;

	SendTempSensor(1, 255, fOTSetpoint, "Control Setpoint");
	Debug(DEBUG_HARDWARE, "%s: Boiler Setpoint Temperature = %.2f C", tag, fOTSetpoint);

	return true;
}

bool CEvohomeRadio::DecodeExternalSensor(CEvohomeMsg& msg)
{
	char tag[] = "EXTERNAL_SENSOR";
	if (msg.payloadsize < 4) {
		Log(LOG_ERROR, "%s: Error decoding command, packet size too small: %d", tag, msg.payloadsize);
		return false;
	}
	if (msg.payloadsize % 4 != 0) {
		Log(LOG_ERROR, "%s: Error decoding command, incorrect packet size: %d", tag, msg.payloadsize);
		return false;
	}
	for (int i = 0; i < msg.payloadsize; i += 4) {
		uint8_t nDevNo, nType;
		CEvohomeTemp temp;
		msg.Get(nDevNo).Get(temp).Get(nType);
		Debug(DEBUG_HARDWARE, "%s: %d: Temp %.1f Type %d", tag, nDevNo, temp.GetTemp(), nType);
	}
	return true;
}


bool CEvohomeRadio::DecodeDeviceInfo(CEvohomeMsg& msg)
{
	char tag[] = "DEVICE_INFO";
	if (msg.payloadsize == 3) {
		Debug(DEBUG_HARDWARE, "%s: Request for device info %d", tag, msg.payload[2]);
		return true;
	}
	if (msg.payloadsize != 22) {
		Log(LOG_ERROR, "%s: Error decoding command, unknown packet size: %d", tag, msg.payloadsize);
		return false;
	}
	uint8_t nAddr, nDevNo, nDevType;
	CEvohomeID idDev;
	msg.Get(nAddr, 2).Get(nDevNo, 5).Get(nDevType).Get(idDev, 19);
	if (!idDev.IsValid())
	{
		m_bStartup[1] = false;
		return true;
	}
	Debug(DEBUG_HARDWARE, "%s: %d: Addr=%d Type=%d ID:0x%06x (%s)", tag, nDevNo, nAddr, nDevType, idDev.GetID(), idDev.GetStrID().c_str());

	// Report the Fault Log entries for the devices
	sprintf(tag, "FAULT_LOG");

	uint8_t nFaultType, nFaultCode, nFaultYear, nFaultMonth, nFaultDay, nFaultHour, nFaultMinute, nFaultSecond;
	uint64_t nFaultDateTime;
	uint8_t nAlertType;
	char sFaultType[15], sFaultCode[20], sDevType[15], sFaultDateTime[21];

	msg.Get(nFaultType, 1).Get(nFaultCode, 4);
	nFaultDateTime = static_cast<int64_t>(msg.payload[10]) << 32 | static_cast<int64_t>(msg.payload[11]) << 24 | msg.payload[12] << 16 | msg.payload[13] << 8 | msg.payload[14];

	nFaultYear = static_cast<uint8_t>((nFaultDateTime >> 24) & 127);
	nFaultMonth = static_cast<uint8_t>((nFaultDateTime >> 36) & 15);
	nFaultDay = static_cast<uint8_t>((nFaultDateTime >> 31) & 31);
	nFaultHour = static_cast<uint8_t>((nFaultDateTime >> 19) & 31);
	nFaultMinute = static_cast<uint8_t>((nFaultDateTime >> 13) & 63);
	nFaultSecond = static_cast<uint8_t>((nFaultDateTime >> 7) & 63);
	sprintf(sFaultDateTime, "20%02d-%02d-%02d %02d:%02d:%02d", nFaultYear, nFaultMonth, nFaultDay, nFaultHour, nFaultMinute, nFaultSecond);

	// Code to plain speak as used on the Controller Fault Logbook
	if ((nFaultType == 0x00) || (nFaultType == 0xc0)) {
		sprintf(sFaultType, "FAULT");
		nAlertType = 4;
	}
	else if (nFaultType == 0x40) {
		sprintf(sFaultType, "RESTORE");
		nAlertType = 0;
	}
	else { 
		sprintf(sFaultType, "UNKNOWN(%02x)", nFaultType);
		nAlertType = 2;
	}

	if (nFaultCode == 0x03) { sprintf(sFaultCode, "MAINS LOW"); }
	else if (nFaultCode == 0x04)
	{
		sprintf(sFaultCode, "BATTERY LOW");
	}
	else if (nFaultCode == 0x06)
	{
		sprintf(sFaultCode, "COMMS FAULT");
	}
	else if (nFaultCode == 0x0a) { sprintf(sFaultCode, "SENSOR ERROR"); }
	else { sprintf(sFaultCode, "UNKNOWN(%02x)", nFaultCode); }

	if (nDevType == 0x04) { sprintf(sDevType, "ACTUATOR"); }
	else if (nDevType == 0x01) { sprintf(sDevType, "SENSOR"); }
	else if (nDevType == 0x05) { sprintf(sDevType, "HOT WATER"); }
	else if (nDevType == 0x06)
	{
		sprintf(sDevType, "REMOTE GW");
	}
	else if (nDevType == 0x00)
	{
		sprintf(sDevType, "CONTROLLER");
	}
	else
	{
		sprintf(sDevType, "UNKNOWN(%02x)", nDevType);
	}

	// Log all Fault Logbook entries to the Status log
        Log(LOG_STATUS, "%s: %s %s Device:%06x %s %s", tag, sFaultDateTime, sFaultType, idDev.GetID(), sDevType, sFaultCode);

	// Log current error condition to an Alert device
        if (nAddr == 0x00) {
		char szAlertMsg[200];
		sprintf(szAlertMsg, "%s: %s on %s(%06x) at %s", sFaultType, sFaultCode, sDevType, idDev.GetID(), sFaultDateTime);
		SendAlertSensor(418, 255, nAlertType, szAlertMsg, "Fault Logbook");
        }

	if (m_bStartup[1])
		RequestDeviceInfo(nAddr + 1);
	return true;
}


bool CEvohomeRadio::DecodeBatteryInfo(CEvohomeMsg& msg)
{
	char tag[] = "BATTERY_INFO";

	if ((msg.GetID(2) != GetControllerID()) && (msg.id[0].GetIDType() != CEvohomeID::devSensor)) // Filter out messages from other controllers
		return true;

	if (msg.payloadsize != 3) {
		Log(LOG_ERROR, "%s: Error decoding command, unknown packet size: %d", tag, msg.payloadsize);
		return false;
	}
	std::string szType("Unknown");
	uint8_t nDevNo, nBattery, nLowBat;
	msg.Get(nDevNo).Get(nBattery).Get(nLowBat);
	_tEVOHOME2 tsen;
	memset(&tsen, 0, sizeof(_tEVOHOME2));
	tsen.len = sizeof(_tEVOHOME2) - 1;
	RFX_SETID3(msg.GetID(0), tsen.id1, tsen.id2, tsen.id3)
		tsen.updatetype = updBattery;

	if (nBattery == 0xFF)
		nBattery = 100; // recode full battery (0xFF) to 100 for consistency across device types
	else
		nBattery = nBattery / 2;  // recode battery level values to 0-100 from original 0-200 values

	if (nLowBat == 0)
		nBattery = 0;
	tsen.battery_level = nBattery;
	if (msg.id[0].GetIDType() == CEvohomeID::devZone)
	{
		if (msg.id[2].GetIDType() == CEvohomeID::devController)
		{
			szType = "Zone";
			nDevNo++;
			tsen.type = pTypeEvohomeZone;
			tsen.subtype = sTypeEvohomeZone;
			tsen.zone = nDevNo;
			sDecodeRXMessage(this, (const unsigned char *)&tsen, nullptr, nBattery, nullptr);

			if (AllSensors)
			{
				tsen.type = pTypeEvohomeZone;
				tsen.subtype = sTypeEvohomeZone;
				tsen.zone += 12;
				sDecodeRXMessage(this, (const unsigned char *)&tsen, nullptr, nBattery, nullptr); // Update Zone device battery level
			}

			_tEVOHOME3 tsen2;
			memset(&tsen2, 0, sizeof(_tEVOHOME3));
			tsen2.len = sizeof(tsen) - 1;
			tsen2.type = pTypeEvohomeRelay;
			tsen2.subtype = sTypeEvohomeRelay;
			RFX_SETID3(msg.GetID(0), tsen2.id1, tsen2.id2, tsen2.id3);
			tsen2.devno = nDevNo;
			tsen2.demand = 0;
			tsen2.updatetype = CEvohomeRadio::updBattery;
			tsen2.battery_level = nBattery;
			sDecodeRXMessage(this, (const unsigned char *)&tsen2, nullptr, nBattery, nullptr);
		}
		else
		{
			szType = "Dev";
			tsen.type = pTypeEvohomeZone;
			tsen.subtype = sTypeEvohomeZone;
			tsen.zone = nDevNo;
			sDecodeRXMessage(this, (const unsigned char *)&tsen, nullptr, nBattery, nullptr); // Update Relay device battery level
		}
	}
	else if (msg.id[0].GetIDType() == CEvohomeID::devSensor)
	{
		szType = "DHW";
		nDevNo++;
		tsen.type = pTypeEvohomeWater;
		tsen.subtype = sTypeEvohomeWater;
		tsen.zone = nDevNo;
		RFX_SETID3(GetControllerID(), tsen.id1, tsen.id2, tsen.id3);
		sDecodeRXMessage(this, (const unsigned char *)&tsen, "DHW Temp", nBattery, nullptr); // Update DHW Zone sensor
	}
	Debug(DEBUG_HARDWARE, "%s: %s=%d charge=%d(%%) level=%d (%s)", tag, szType.c_str(), nDevNo, nBattery, nLowBat, (nLowBat == 0) ? "Low" : "OK");

	return true;
}

bool CEvohomeRadio::DecodeSync(CEvohomeMsg& msg) //0x1F09
{
	char tag[] = "SYNC"; //these messages communicate the time until the next scheduled controller message sequence which allows devices to sleep

	if (msg.payloadsize != 1 && msg.payloadsize != 3)
	{
		Log(LOG_ERROR, "%s: unexpected payload size: %d", tag, msg.payloadsize);
		return false;
	}

	if (msg.payloadsize == 1)
	{
		Debug(DEBUG_HARDWARE, "%s: Type 0x%02x", tag, msg.payload[0]);
	}
	else
	{
		Debug(DEBUG_HARDWARE, "%s: Type 0x%02x (%d)", tag, msg.payload[0], msg.payload[1] << 8 | msg.payload[2]);
	}

	return true;
}

namespace
{
	// RAMSES-II HVAC sentinels. A field reading its sentinel means "no sensor fitted", which is
	// not an error, so the corresponding Domoticz device is simply not created/updated.
	constexpr uint8_t hvacNoSensor8 = 0xEF;
	constexpr uint8_t hvacNoFanSpeed = 0xFF;   // fan speeds signal absence with FF, not EF
	constexpr uint16_t hvacNoSensor16 = 0x7FFF;
	constexpr uint16_t hvacNoTemp16 = 0x31FF;  // seen in the wild alongside 7FFF
	constexpr uint16_t hvacNoRemainingMins = 0x3FFF;

	// A high nibble of 0xF marks a faulty sensor (as opposed to an absent one)
	bool IsHvacFault8(uint8_t nVal)
	{
		return (nVal & 0xF0) == 0xF0;
	}

	// Child unit numbers, kept stable so scripts can rely on them
	enum hvacChild
	{
		hvcAirQuality = 1,
		hvcCo2 = 2,
		hvcIndoorHumidity = 3,
		hvcOutdoorHumidity = 4,
		hvcExhaustTemp = 5,
		hvcSupplyTemp = 6,
		hvcIndoorTemp = 7,
		hvcOutdoorTemp = 8,
		hvcBypassPosition = 9,
		hvcFanInfo = 10,
		hvcExhaustFanSpeed = 11,
		hvcSupplyFanSpeed = 12,
		hvcRemainingTime = 13,
		hvcPostHeater = 14,
		hvcPreHeater = 15,
		hvcSupplyFlow = 16,
		hvcExhaustFlow = 17,
		hvcFilterAlert = 18,
		hvcFaultAlert = 19,
	};

	// Several of the generic sensor helpers take a single 16 bit node id with no child argument, so
	// the unit address and the child are packed into one value. That leaves 11 bits of address:
	// two units whose ids differ only above bit 10 would share a device.
	uint16_t GetHvacNodeID(unsigned int nDevID, uint8_t nChild)
	{
		return static_cast<uint16_t>(((nDevID & 0x07FF) << 5) | (nChild & 0x1F));
	}

	// Vendors number their fan modes differently in 22F1. The scheme is inferred from the mode_max
	// byte a bound remote sends, defaulting to Orcon when the remote omits it.
	enum hvacScheme
	{
		hvsOrcon = 0,
		hvsItho,
		hvsNuaire,
		hvsVasco,
	};

	// Translation between the 31DA fan_info code shown in the selector switch and the 22F1 mode
	// byte each vendor expects. -1 means the vendor has no equivalent for that mode.
	struct _tFanModeMap
	{
		uint8_t m_nFanInfo;
		int8_t m_nMode[4]; // indexed by hvacScheme
	};

	// fan_info          orcon itho nuaire vasco
	const _tFanModeMap FanModeMap[] = {
		{ 0x00, { 0x07, 0x00, -1, 0x00 } },   // off
		{ 0x01, { 0x01, 0x02, -1, 0x02 } },   // speed 1, low
		{ 0x02, { 0x02, 0x03, 0x02, 0x03 } }, // speed 2, medium
		{ 0x03, { 0x03, 0x04, -1, 0x04 } },   // speed 3, high
		{ 0x15, { 0x00, -1, -1, 0x01 } },     // away
		{ 0x16, { -1, 0x01, -1, -1 } },	      // absolute minimum (Itho trickle)
		{ 0x17, { 0x06, -1, 0x03, -1 } },     // boost
		{ 0x18, { 0x04, -1, -1, 0x05 } },     // auto
	};

	// Level names for the fan_info selector switch. The selector level is the raw fan_info code
	// multiplied by 10, so the mapping stays stable regardless of which subset a unit reports.
	const char *szFanInfoLevels =
		"Off|Speed 1 (low)|Speed 2 (medium)|Speed 3 (high)|Speed 4|Speed 5|Speed 6|Speed 7|Speed 8|Speed 9|Speed 10|"
		"Speed 1 timer|Speed 2 timer|Speed 3 timer|Speed 4 timer|Speed 5 timer|Speed 6 timer|Speed 7 timer|"
		"Speed 8 timer|Speed 9 timer|Speed 10 timer|Away|Absolute minimum|Boost|Auto|Auto night";

	constexpr uint8_t nFanInfoLevelCount = 26;

	// Returns the 22F1 mode byte for a fan_info code, or -1 if the vendor has no equivalent
	int GetFanModeForScheme(uint8_t nFanInfo, uint8_t nScheme)
	{
		if (nScheme > hvsVasco)
			return -1;
		for (const auto &m : FanModeMap)
			if (m.m_nFanInfo == nFanInfo)
				return m.m_nMode[nScheme];
		return -1;
	}

	// Reverse of GetFanModeForScheme, so a mode set from a physical remote updates the switch
	int GetFanInfoForScheme(uint8_t nMode, uint8_t nScheme)
	{
		if (nScheme > hvsVasco)
			return -1;
		for (const auto &m : FanModeMap)
			if (m.m_nMode[nScheme] == static_cast<int8_t>(nMode))
				return m.m_nFanInfo;
		return -1;
	}

	uint8_t GetSchemeFromModeMax(uint8_t nModeMax)
	{
		switch (nModeMax)
		{
		case 0x04:
			return hvsItho;
		case 0x06:
			return hvsVasco;
		case 0x0A:
			return hvsNuaire;
		default: // 07, 0B and an absent byte all indicate Orcon
			return hvsOrcon;
		}
	}
} // namespace


std::string CEvohomeRadio::GetHvacName(unsigned int nDevID, const char *szLabel)
{
	return std_format("Fan %s %s", CEvohomeID(nDevID).GetStrID().c_str(), szLabel);
}


void CEvohomeRadio::UpdateHvacTemp(unsigned int nDevID, uint8_t nChild, uint16_t nRaw, const char *szLabel)
{
	if (nRaw == hvacNoSensor16 || nRaw == hvacNoTemp16)
		return;
	if ((nRaw & 0xF000) == 0x8000) // faulty sensor
		return;

	float fTemp = static_cast<float>(static_cast<int16_t>(nRaw)) / 100.0F;
	if (fTemp <= -273.0F)
		return;

	SendTempSensor(GetHvacNodeID(nDevID, nChild), 255, fTemp, GetHvacName(nDevID, szLabel));
}


void CEvohomeRadio::UpdateHvacFanSpeed(unsigned int nDevID, uint8_t nChild, uint8_t nRaw, const char *szLabel)
{
	if (nRaw == hvacNoFanSpeed)
		return;
	if (nRaw > 200) // out of range, treat as a faulty reading
		return;

	SendPercentageSensor(nDevID, nChild, 255, nRaw / 2.0F, GetHvacName(nDevID, szLabel));
}


void CEvohomeRadio::UpdateHvacFlow(unsigned int nDevID, uint8_t nChild, uint16_t nRaw, const char *szLabel)
{
	if (nRaw == hvacNoSensor16)
		return;
	if (nRaw & 0x8000) // faulty sensor
		return;

	SendCustomSensor(nDevID, nChild, 255, nRaw / 100.0F, GetHvacName(nDevID, szLabel), "m3/h");
}


void CEvohomeRadio::UpdateFanModeSwitch(unsigned int nDevID, uint8_t nFanInfo)
{
	if (nFanInfo >= nFanInfoLevelCount)
		return;

	SendSelectorSwitch(nDevID, hvcFanInfo, std::to_string(nFanInfo * 10), GetHvacName(nDevID, "Fan mode"), 0, true, szFanInfoLevels, "", false, m_Name);
}


bool CEvohomeRadio::DecodeFanMode(CEvohomeMsg& msg) //0x22F1
{
	char tag[] = "FAN_MODE";

	if (msg.payloadsize < 2)
	{
		Log(LOG_ERROR, "%s: Error decoding command, packet size too small: %d", tag, msg.payloadsize);
		return false;
	}

	unsigned int nRemoteID = msg.GetID(0);
	uint8_t nMode = msg.payload[1];
	uint8_t nModeMax = (msg.payloadsize >= 3) ? msg.payload[2] : 0;
	uint8_t nScheme = GetSchemeFromModeMax(nModeMax);

	// A remote either addresses its unit directly or broadcasts with itself in the third slot
	unsigned int nDevID = 0;
	if (msg.GetID(1) != 0 && msg.GetID(1) != nRemoteID)
		nDevID = msg.GetID(1);
	else if (msg.GetID(2) != 0 && msg.GetID(2) != nRemoteID)
		nDevID = msg.GetID(2);

	Debug(DEBUG_HARDWARE, "%s: remote 0x%x: mode=0x%02x mode_max=0x%02x scheme=%d fan=0x%x", tag, nRemoteID, nMode, nModeMax, nScheme, nDevID);

	if (nDevID == 0) // broadcast, we cannot tell which unit it belongs to
		return true;

	{
		std::lock_guard<std::mutex> l(m_mtxHvacRemote);
		_tHvacRemote &remote = m_HvacRemote[nDevID];
		if (remote.m_nRemoteID != nRemoteID || remote.m_nScheme != nScheme)
			Log(LOG_STATUS, "%s: Bound remote %s controls fan %s (%s)", tag, CEvohomeID(nRemoteID).GetStrID().c_str(),
			    CEvohomeID(nDevID).GetStrID().c_str(), (nScheme == hvsItho) ? "Itho" : (nScheme == hvsNuaire) ? "Nuaire" : (nScheme == hvsVasco) ? "Vasco" : "Orcon");
		remote.m_nRemoteID = nRemoteID;
		remote.m_nScheme = nScheme;
		remote.m_nModeMax = nModeMax;
	}

	// Reflect a change made on the physical remote straight away rather than waiting for the next 31DA
	int nFanInfo = GetFanInfoForScheme(nMode, nScheme);
	if (nFanInfo >= 0)
		UpdateFanModeSwitch(nDevID, static_cast<uint8_t>(nFanInfo));

	return true;
}


bool CEvohomeRadio::SetFanMode(unsigned int nDevID, uint8_t nChild, uint8_t nLevel)
{
	char tag[] = "FAN_MODE";

	if (nChild != hvcFanInfo)
	{
		Log(LOG_ERROR, "%s: Device %s unit %d is read only", tag, CEvohomeID(nDevID).GetStrID().c_str(), nChild);
		return false;
	}

	uint8_t nFanInfo = nLevel / 10;
	if (nFanInfo >= nFanInfoLevelCount)
	{
		Log(LOG_ERROR, "%s: Selector level out of range: %d", tag, nLevel);
		return false;
	}

	_tHvacRemote remote;
	{
		std::lock_guard<std::mutex> l(m_mtxHvacRemote);
		auto it = m_HvacRemote.find(nDevID);
		if (it == m_HvacRemote.end())
		{
			Log(LOG_ERROR, "%s: No bound remote seen yet for fan %s, cannot set the mode. Operate the physical remote once so the binding can be learned.",
			    tag, CEvohomeID(nDevID).GetStrID().c_str());
			return false;
		}
		remote = it->second;
	}

	int nMode = GetFanModeForScheme(nFanInfo, remote.m_nScheme);
	if (nMode < 0)
	{
		Log(LOG_ERROR, "%s: Mode %d is not supported by fan %s", tag, nFanInfo, CEvohomeID(nDevID).GetStrID().c_str());
		return false;
	}

	// Transmit as the bound remote, otherwise the unit ignores us
	CEvohomeMsg msg(CEvohomeMsg::pktinf, nDevID, cmdFanMode);
	msg.SetID(0, remote.m_nRemoteID);
	msg.Add((uint8_t)0x00).Add((uint8_t)nMode).Add_if(remote.m_nModeMax, remote.m_nModeMax != 0);
	AddSendQueue(msg);

	Debug(DEBUG_HARDWARE, "%s: Setting fan %s to mode 0x%02x as remote %s", tag, CEvohomeID(nDevID).GetStrID().c_str(), nMode,
	      CEvohomeID(remote.m_nRemoteID).GetStrID().c_str());

	return true;
}


bool CEvohomeRadio::DecodeFanState(CEvohomeMsg& msg) //0x31D9
{
	char tag[] = "FAN_STATE";

	if (msg.payloadsize == 1)
	{
		Debug(DEBUG_HARDWARE, "%s: Request for fan state %d", tag, msg.payload[0]);
		return true;
	}
	if (msg.payloadsize < 3)
	{
		Log(LOG_ERROR, "%s: Error decoding command, packet size too small: %d", tag, msg.payloadsize);
		return false;
	}

	unsigned int nDevID = msg.GetID(0);
	uint8_t nFlags = msg.payload[1];
	uint8_t nMode = msg.payload[2];

	Debug(DEBUG_HARDWARE, "%s: 0x%x: flags=0x%02x mode/speed=0x%02x len=%d", tag, nDevID, nFlags, nMode, msg.payloadsize);

	// SendAlertSensor truncates the node id to 8 bits, so use switches which keep the full address
	SendSwitch(nDevID, hvcFilterAlert, 255, (nFlags & 0x20) != 0, 0, GetHvacName(nDevID, "Filter dirty"), m_Name);
	SendSwitch(nDevID, hvcFaultAlert, 255, (nFlags & 0x80) != 0, 0, GetHvacName(nDevID, "Fault"), m_Name);

	// Byte 2 only carries a real fan speed for Itho/Nuaire style payloads. Orcon and Brofer send a
	// mode enum instead, identified by a long payload of 0x20 filler ending in 0x04 or 0x08. Those
	// units report their actual speed in 31DA, so leave it to DecodeVentState.
	bool bHasFanSpeed = true;
	if (msg.payloadsize >= 17 && msg.payload[16] != 0x00)
	{
		bHasFanSpeed = false;
		for (int i = 4; i < 16; i++)
		{
			if (msg.payload[i] != 0x20)
			{
				bHasFanSpeed = true;
				break;
			}
		}
	}

	if (bHasFanSpeed)
		UpdateHvacFanSpeed(nDevID, hvcExhaustFanSpeed, nMode, "Exhaust fan speed");

	return true;
}


bool CEvohomeRadio::DecodeVentState(CEvohomeMsg& msg) //0x31DA
{
	char tag[] = "VENT_STATE";

	if (msg.payloadsize == 1)
	{
		Debug(DEBUG_HARDWARE, "%s: Request for ventilation state %d", tag, msg.payload[0]);
		return true;
	}
	if (msg.payloadsize < 29)
	{
		Log(LOG_ERROR, "%s: Error decoding command, packet size too small: %d", tag, msg.payloadsize);
		return false;
	}

	unsigned int nDevID = msg.GetID(0);

	uint8_t nAirQuality = msg.payload[1];
	uint8_t nAirQualityBasis = msg.payload[2];
	uint16_t nCo2 = msg.payload[3] << 8 | msg.payload[4];
	uint8_t nIndoorHum = msg.payload[5];
	uint8_t nOutdoorHum = msg.payload[6];
	uint16_t nExhaustTemp = msg.payload[7] << 8 | msg.payload[8];
	uint16_t nSupplyTemp = msg.payload[9] << 8 | msg.payload[10];
	uint16_t nIndoorTemp = msg.payload[11] << 8 | msg.payload[12];
	uint16_t nOutdoorTemp = msg.payload[13] << 8 | msg.payload[14];
	uint8_t nBypassPos = msg.payload[17];
	uint8_t nFanInfo = msg.payload[18];
	uint8_t nExhaustFanSpeed = msg.payload[19];
	uint8_t nSupplyFanSpeed = msg.payload[20];
	uint16_t nRemainingMins = msg.payload[21] << 8 | msg.payload[22];
	uint8_t nPostHeat = msg.payload[23];
	uint8_t nPreHeat = msg.payload[24];
	uint16_t nSupplyFlow = msg.payload[25] << 8 | msg.payload[26];
	uint16_t nExhaustFlow = msg.payload[27] << 8 | msg.payload[28];

	Debug(DEBUG_HARDWARE, "%s: 0x%x: fan_info=0x%02x co2=%d exhaust=%d%% supply=%d%%", tag, nDevID, nFanInfo, nCo2, nExhaustFanSpeed / 2,
	      nSupplyFanSpeed / 2);

	// Air quality is a 0-200 percentage, its basis says which sensor drives it
	if (!(nAirQuality == hvacNoSensor8 && nAirQualityBasis == 0x00) && !IsHvacFault8(nAirQuality) && nAirQuality <= 200)
		SendPercentageSensor(nDevID, hvcAirQuality, 255, nAirQuality / 2.0F, GetHvacName(nDevID, "Air quality"));

	if (nCo2 != hvacNoSensor16 && !(nCo2 & 0x8000))
	{
		// This helper splits its two arguments into the device id, so feed it the same packed
		// value the other sensors use rather than truncating the unit address to 8 bits
		uint16_t nCo2ID = GetHvacNodeID(nDevID, hvcCo2);
		SendAirQualitySensor(static_cast<uint8_t>(nCo2ID >> 8), static_cast<uint8_t>(nCo2ID & 0xFF), 255, nCo2, GetHvacName(nDevID, "CO2"));
	}

	if (nIndoorHum != hvacNoSensor8 && !IsHvacFault8(nIndoorHum) && nIndoorHum <= 100)
		SendHumiditySensor(GetHvacNodeID(nDevID, hvcIndoorHumidity), 255, nIndoorHum, GetHvacName(nDevID, "Indoor humidity"));

	if (nOutdoorHum != hvacNoSensor8 && !IsHvacFault8(nOutdoorHum) && nOutdoorHum <= 100)
		SendHumiditySensor(GetHvacNodeID(nDevID, hvcOutdoorHumidity), 255, nOutdoorHum, GetHvacName(nDevID, "Outdoor humidity"));

	UpdateHvacTemp(nDevID, hvcExhaustTemp, nExhaustTemp, "Exhaust temperature");
	UpdateHvacTemp(nDevID, hvcSupplyTemp, nSupplyTemp, "Supply temperature");
	UpdateHvacTemp(nDevID, hvcIndoorTemp, nIndoorTemp, "Indoor temperature");
	UpdateHvacTemp(nDevID, hvcOutdoorTemp, nOutdoorTemp, "Outdoor temperature");

	if (nBypassPos != hvacNoSensor8 && !IsHvacFault8(nBypassPos) && nBypassPos <= 200)
		SendPercentageSensor(nDevID, hvcBypassPosition, 255, nBypassPos / 2.0F, GetHvacName(nDevID, "Bypass position"));

	// fan_info holds the current mode in the low 5 bits, the top 3 bits are still unidentified
	if (nFanInfo != hvacNoSensor8 && nFanInfo != 0xFF)
		UpdateFanModeSwitch(nDevID, nFanInfo & 0x1F);

	UpdateHvacFanSpeed(nDevID, hvcExhaustFanSpeed, nExhaustFanSpeed, "Exhaust fan speed");
	UpdateHvacFanSpeed(nDevID, hvcSupplyFanSpeed, nSupplyFanSpeed, "Supply fan speed");

	if (nRemainingMins != hvacNoRemainingMins)
		SendCustomSensor(nDevID, hvcRemainingTime, 255, static_cast<float>(nRemainingMins), GetHvacName(nDevID, "Remaining time"), "min");

	if (nPostHeat != hvacNoSensor8 && !IsHvacFault8(nPostHeat) && nPostHeat <= 200)
		SendPercentageSensor(nDevID, hvcPostHeater, 255, nPostHeat / 2.0F, GetHvacName(nDevID, "Post heater"));

	if (nPreHeat != hvacNoSensor8 && !IsHvacFault8(nPreHeat) && nPreHeat <= 200)
		SendPercentageSensor(nDevID, hvcPreHeater, 255, nPreHeat / 2.0F, GetHvacName(nDevID, "Pre heater"));

	UpdateHvacFlow(nDevID, hvcSupplyFlow, nSupplyFlow, "Supply flow");
	UpdateHvacFlow(nDevID, hvcExhaustFlow, nExhaustFlow, "Exhaust flow");

	return true;
}


void CEvohomeRadio::AddSendQueue(const CEvohomeMsg& msg)
{
	std::lock_guard<std::mutex> l(m_mtxSend);
	m_SendQueue.push_back(msg);//may throw bad_alloc
}


void CEvohomeRadio::PopSendQueue(const CEvohomeMsg& msg)
{
	std::lock_guard<std::mutex> l(m_mtxSend);
	if (!m_SendQueue.empty())
	{
		if (m_SendQueue.front() == msg || m_nSendFail >= 10)
		{
			m_SendQueue.pop_front();
			m_nSendFail = 0;
		}
		else
			m_nSendFail++;
	}
}


void CEvohomeRadio::Send()
{
	//ideally we need some way to send only if we're not in the middle of receiving a packet but as everything is buffered i'm not sure if this will be effective
	if (m_nBufPtr > 0)
		return;
	std::lock_guard<std::mutex> sl(m_mtxSend);
	if (!m_SendQueue.empty())
	{
		if (m_SendQueue.front().BadMsg())//message rejected by HGI80 which will not be picked up as a failed send
			m_SendQueue.pop_front();
		else
		{
			std::string out(m_SendQueue.front().Encode() + "\r\n");
			Do_Send(out);
			m_SendQueue.pop_front();
		}
	}
}

void CEvohomeRadio::OnConnect()
{
	if (GetControllerID() != 0)//can't proceed without it
		RequestCurrentState();
}

void CEvohomeRadio::Idle_Work()
{
	Send();//FIXME afaik if there is a collision then we should increase the back off period exponentially if it happens again
	if (nStartup < 300)//if we haven't got zone names in 300s we auto init them (zone creation blocked until we have something)...
	{
		nStartup++;
		if (nStartup == 300)
		{
			if (startup)
			{
				InitControllerName();
				InitZoneNames();
				RequestZoneNames();

				if (GetControllerID() == 0xFFFFFF)  //Check whether multiple controllers have been detected
				{
					const auto MultiControllerCount = std::count_if(std::begin(MultiControllerID), std::end(MultiControllerID), [](const unsigned int id) { return id != 0; });
					if (MultiControllerCount > 1) // If multiple controllers detected the user has to set the controller ID on the hardware settings page
					{
						// Do not call StopHardware() here: this runs on the worker thread, which would then try to join itself.
						// The check repeats every 300s, so the error stays visible until the ID is set.
						Log(LOG_ERROR, "multiple controllers detected! Please set controller ID in hardware settings.");
					}
					else if (MultiControllerCount == 1) // If only 1 controller detected then proceed, otherwise continue searching for controller
					{
						Log(LOG_STATUS, "Multi-controller check passed. Controller ID: 0x%x", MultiControllerID[0]);
						SetControllerID(MultiControllerID[0]);
						startup = false;
					}
					RequestCurrentState(); //and also get startup info as this should only happen during initial setup
				}
				else
					startup = false;
			}
			else//Request each individual zone temperature every 300s as the controller omits multi-room zones
			{
				uint8_t nZoneCount = GetZoneCount();
				for (uint8_t i = 0; i < nZoneCount; i++)
					RequestZoneTemp(i);
				RequestDHWTemp();  // Request DHW temp from controller as workaround for being unable to identify DeviceID
 			        RequestDHWSettings();
				RequestOpenThermBridge();  //Request OpenTherm information as the controller no longer requests it
 			}
			if (AllSensors == false) // Check whether individual zone sensors has been activated
			{
				std::vector<std::vector<std::string> > result;

				result = m_sql.safe_query("SELECT HardwareID, DeviceID FROM DeviceStatus WHERE (HardwareID==%d) AND (Type==%d) AND (Unit >= 13) AND (Unit <= 24)", m_HwdID, (int)pTypeEvohomeZone);
				if (!result.empty())
					AllSensors = true;
				// Check if the dummy sensor exists and delete
				result = m_sql.safe_query("SELECT HardwareID, DeviceID FROM DeviceStatus WHERE (HardwareID==%d) AND (DeviceID == 'FFFFFF') AND (Type==%d) AND (Unit == 13)", m_HwdID, (int)pTypeEvohomeZone);
				if (!result.empty())
					m_sql.safe_query("DELETE FROM DeviceStatus WHERE (HardwareID==%d) AND (DeviceID=='FFFFFF' AND (Type==%d) AND (Unit == 13))", m_HwdID, (int)pTypeEvohomeZone);
			}
			if (nStarts < 20)
				nStarts++;
			else if (nStarts == 20) // After 1h all devices should have been detected so re-request zone names and trigger device naming
			{
				RequestZoneNames();
				nStarts++;
			}
			nStartup = 0;
		}
	}
	std::lock_guard<std::mutex> l(m_mtxRelayCheck);
	if (!m_RelayCheck.empty() && GetGatewayID() != 0)
	{
		CheckRelayHeatDemand();
		if ((boost::get_system_time() - stLastRelayCheck) > boost::posix_time::seconds(604)) //not sure if it makes a difference but avg time is about 604-605 seconds but not clear how reference point derived - seems steady once started
		{
			SendRelayKeepAlive();
			stLastRelayCheck = boost::get_system_time();
		}
	}
}

//Webserver helpers
namespace http {
	namespace server {
		void CWebServer::Cmd_BindEvohome(WebEmSession& /*session*/, const request& req, Json::Value& root)
		{
			std::string idx = request::findValue(&req, "idx");
			std::string type = request::findValue(&req, "devtype");
			int HwdID = atoi(idx.c_str());
			CDomoticzHardwareBase* pHardware = m_mainworker.GetHardware(HwdID);
			if (pHardware == nullptr)
				return;
			if (pHardware->HwdType != HTYPE_EVOHOME_SERIAL && pHardware->HwdType != HTYPE_EVOHOME_TCP)
				return;
			CEvohomeRadio* pEvoHW = dynamic_cast<CEvohomeRadio*>(pHardware);

			int nDevNo = 0;
			int nID = 0;
			if (type == "Relay")
			{
				//get dev count
				std::vector<std::vector<std::string> > result;
				result = m_sql.safe_query("SELECT COUNT(*) FROM DeviceStatus WHERE (HardwareID==%d) AND (Type==%d) AND (Unit>=64) AND (Unit<96)", HwdID, (int)pTypeEvohomeRelay);
				int nDevCount = 0;
				if (!result.empty())
				{
					nDevCount = atol(result[0][0].c_str());
				}

				if (nDevCount >= 32)//arbitrary maximum
				{
					root["status"] = "ERR";
					root["message"] = "Maximum number of relays reached";
					return;
				}

				nDevNo = nDevCount + 64;
				nID = pEvoHW->Bind((uint8_t)nDevNo, CEvohomeID::devRelay);
			}
			else if (type == "OutdoorSensor")
				nID = pEvoHW->Bind(0, CEvohomeID::devSensor);
			else if (type == "AllSensors")
			{
				// Check if All Sensors has already been activated, if not create a temporary dummy sensor
				std::vector<std::vector<std::string> > result;
				result = m_sql.safe_query("SELECT HardwareID, DeviceID FROM DeviceStatus WHERE (HardwareID==%d) AND (Type==%d) AND (Unit > 12) AND (Unit <= 24)", HwdID, (int)pTypeEvohomeZone);
				if (result.empty())
				{
					std::string devname = "Zone Temp";
					m_sql.UpdateValue(HwdID, 0, "FFFFFF", 13, pTypeEvohomeZone, sTypeEvohomeZone, 10, 255, 0, "0.0;0.0;Auto", devname, true, "");
				}
				root["status"] = "OK";
				root["title"] = "CreateEvohomeSensor";
				root["Used"] = false;
				return;
			}
			else if (type == "ZoneSensor")
			{
				//Check whether any devices already exist
				std::vector<std::vector<std::string> > result;
				result = m_sql.safe_query("SELECT MAX(Unit) FROM DeviceStatus WHERE (HardwareID==%d) AND (Type==%d) AND (Unit>=40) AND (Unit<52)", HwdID, (int)pTypeEvohomeZone);
				int nDevCount = 0;
				if (!result.empty())
				{
					nDevCount = atoi(result[0][0].c_str());
				}
				else nDevCount = 39;// If first device, assign Unit=40 (+1 below)

				if (nDevCount == 51)// Allow a maximum of 12 sensors
				{
					root["status"] = "ERR";
					root["message"] = "Maximum number of Zone sensors reached";
					return;
				}

				nDevNo = nDevCount + 1;
				nID = pEvoHW->Bind((uint8_t)nDevNo, CEvohomeID::devZone);
			}
			if (nID == 0)
			{
				root["status"] = "ERR";
				root["message"] = "Timeout when binding device";
				return;
			}

			if (type == "Relay")
			{
				std::string devid(CEvohomeID::GetHexID(nID));

				std::vector<std::vector<std::string> > result;
				result = m_sql.safe_query("SELECT ID,DeviceID,Name FROM DeviceStatus WHERE (HardwareID==%d) AND (DeviceID=='%q')", HwdID, devid.c_str());
				if (!result.empty())
				{
					root["status"] = "ERR";
					root["message"] = "Device already exists";
					root["Used"] = true;
					root["Name"] = result[0][2];
					return;
				}

				std::string devname;
				m_sql.UpdateValue(HwdID, 0, devid.c_str(), (uint8_t)nDevNo, pTypeEvohomeRelay, sTypeEvohomeRelay, 10, 255, 0, "Off", devname, true, "");
				pEvoHW->SetRelayHeatDemand((uint8_t)nDevNo, 0);//initialize heat demand
			}
			else if (type == "ZoneSensor")
			{
				char ID[40];
				sprintf(ID, "%x", nID);

				std::vector<std::vector<std::string> > result;
				result = m_sql.safe_query("SELECT ID,DeviceID,Name FROM DeviceStatus WHERE (HardwareID==%d) AND (DeviceID=='%q')", HwdID, ID);
				if (!result.empty())
				{
					root["status"] = "ERR";
					root["message"] = "Device already exists";
					root["Used"] = true;
					root["Name"] = result[0][2];
					return;
				}

				std::string devname; // = "Zone Temp";
				m_sql.UpdateValue(HwdID, 0, ID, (const unsigned char)nDevNo, pTypeEvohomeZone, sTypeEvohomeZone, 10, 255, 0, "0.0;0.0;Auto", devname, true, "");
			}
			root["status"] = "OK";
			root["title"] = "BindEvohome";
			root["Used"] = false;
		}
	} // namespace server
} // namespace http
