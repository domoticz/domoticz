#include "stdafx.h"
#include "P1MeterBase.h"
#include "hardwaretypes.h"
#include "../main/SQLHelper.h"
#include "../main/Logger.h"
#include "../main/mainworker.h"

#include <openssl/bio.h>
#include <openssl/evp.h>

#define DEFAULT_RATE_LIMIT_P1 5

#define CRC16_ARC	0x8005
#define CRC16_ARC_REFL	0xA001

#define GCMTagLength 12
const std::string _szDecodeAdd = "3000112233445566778899AABBCCDDEEFF";

enum class _eP1MatchType {
	ID = 0,
	EXCLMARK,
	STD,
	DEVTYPE,
	MBUS,
	LINE17,
	LINE18
};

#define P1MAXTOTALPOWER 55200		// Define Max total Power possible (80A * 3fase * 230V)
#define P1MAXPHASEPOWER 18400		// Define Max phase Power possible (80A * 3fase * 230V)
#define P1MAXTELEGRAMSIZE 4096		// Discard longer telegrams (Hungarian meters send over 2200 characters, 1024 of them are the text message)

#define P1SMID		"/"				// Smart Meter ID. Used to detect start of telegram.
#define P1VER		"1-3:0.2.8"		// P1 version
#define P1VERBE		"0-0:96.1.4"	// P1 version + e-MUCS version (Belgium)
#define P1TS		"0-0:1.0.0"		// Timestamp
#define P1PUSG		"1-0:1.8."		// total power usage (excluding tariff indicator)
#define P1PDLV		"1-0:2.8."		// total delivered power (excluding tariff indicator)
#define P1TIP		"0-0:96.14.0"	// tariff indicator power
#define P1PUC		"1-0:1.7.0"		// current power usage
#define P1PDC		"1-0:2.7.0"		// current power delivery
#define P1NOPF		"0-0:96.7.21"	// Number of power failures in any phases
#define P1NOLPF		"0-0:96.7.9"	// Number of power failures in any phases
#define P1NOVSGL1	"1-0:32.32.0"	// Number of voltage sags in phase L1
#define P1NOVSGL2	"1-0:52.32.0"	// Number of voltage sags in phase L2
#define P1NOVSGL3	"1-0:72.32.0"	// Number of voltage sags in phase L3
#define P1NOVSWL1	"1-0:32.36.0"	// Number of voltage swells in phase L1
#define P1NOVSWL2	"1-0:52.36.0"	// Number of voltage swells in phase L2
#define P1NOVSWL3	"1-0:72.36.0"	// Number of voltage swells in phase L3
#define P1VOLTL1	"1-0:32.7.0"	// voltage L1 (DSMRv5)
#define P1VOLTL2	"1-0:52.7.0"	// voltage L2 (DSMRv5)
#define P1VOLTL3	"1-0:72.7.0"	// voltage L3 (DSMRv5)
#define P1AMPEREL1	"1-0:31.7.0"	// amperage L1 (DSMRv5)
#define P1AMPEREL2	"1-0:51.7.0"	// amperage L2 (DSMRv5)
#define P1AMPEREL3	"1-0:71.7.0"	// amperage L3 (DSMRv5)
#define P1POWUSL1	"1-0:21.7.0"	// Power used L1 (DSMRv5)
#define P1POWUSL2	"1-0:41.7.0"	// Power used L2 (DSMRv5)
#define P1POWUSL3	"1-0:61.7.0"	// Power used L3 (DSMRv5)
#define P1POWDLL1	"1-0:22.7.0"	// Power delivered L1 (DSMRv5)
#define P1POWDLL2	"1-0:42.7.0"	// Power delivered L2 (DSMRv5)
#define P1POWDLL3	"1-0:62.7.0"	// Power delivered L3 (DSMRv5)
#define P1GTS		"0-n:24.3.0"	// DSMR2 timestamp gas usage sample
#define P1GUDSMR2	"("				// DSMR2 gas usage sample
#define P1MUDSMR4	"0-n:24.2."		// DSMR4 mbus value (excluding 'tariff' indicator)
#define P1MBTYPE	"0-n:24.1.0"	// M-Bus device type
#define P1DEMAND	"1-0:1.4.0"		// average demand of the running quarter hour (Belgian capacity tariff)
#define P1DEMANDMAX	"1-0:1.6.0"		// highest quarter hour of the running month, after its timestamp
#define P1PUSGCH	"1-1:1.8."		// total power usage (Swiss meters use channel 1)
#define P1PDLVCH	"1-1:2.8."		// total delivered power (Swiss meters)
#define P1PUCCH		"1-1:1.7.0"		// current power usage (Swiss meters)
#define P1PDCCH		"1-1:2.7.0"		// current power delivery (Swiss meters)
#define P1EOT		"!"				// End of telegram.

enum _eP1Type {
	P1TYPE_SMID = 0,
	P1TYPE_END,
	P1TYPE_VERSION,
	P1TYPE_POWERUSAGE,
	P1TYPE_POWERDELIV,
	P1TYPE_TARIFF_INDICATOR,
	P1TYPE_USAGECURRENT,
	P1TYPE_DELIVCURRENT,
	P1TYPE_NUMPWRFAIL,
	P1TYPE_NUMLONGPWRFAIL,
	P1TYPE_NUMVOLTSAGSL1,
	P1TYPE_NUMVOLTSAGSL2,
	P1TYPE_NUMVOLTSAGSL3,
	P1TYPE_NUMVOLTSWELLSL1,
	P1TYPE_NUMVOLTSWELLSL2,
	P1TYPE_NUMVOLTSWELLSL3,
	P1TYPE_VOLTAGEL1,
	P1TYPE_VOLTAGEL2,
	P1TYPE_VOLTAGEL3,
	P1TYPE_AMPERAGEL1,
	P1TYPE_AMPERAGEL2,
	P1TYPE_AMPERAGEL3,
	P1TYPE_POWERUSEL1,
	P1TYPE_POWERUSEL2,
	P1TYPE_POWERUSEL3,
	P1TYPE_POWERDELL1,
	P1TYPE_POWERDELL2,
	P1TYPE_POWERDELL3,
	P1TYPE_MBUSDEVICETYPE,
	P1TYPE_MBUSUSAGEDSMR4,
	P1TYPE_GASTIMESTAMP,
	P1TYPE_GASUSAGE,
	P1TYPE_DEMAND,
	P1TYPE_DEMANDMAX
};

using P1Match = struct
{
	_eP1MatchType matchtype;
	_eP1Type type;
	const char* key;
	const char* topic;
	uint8_t start;
	uint8_t width;
};

constexpr std::array<P1Match, 39> p1_matchlist{
	{
		{ _eP1MatchType::ID, P1TYPE_SMID, P1SMID, "", 0, 0 },
		{ _eP1MatchType::EXCLMARK, P1TYPE_END, P1EOT, "", 0, 0 },
		{ _eP1MatchType::STD, P1TYPE_VERSION, P1VER, "version", 10, 2 },
		{ _eP1MatchType::STD, P1TYPE_VERSION, P1VERBE, "versionBE", 11, 5 },
		{ _eP1MatchType::STD, P1TYPE_POWERUSAGE, P1PUSG, "powerusage", 10, 9 },
		{ _eP1MatchType::STD, P1TYPE_POWERDELIV, P1PDLV, "powerdeliv", 10, 9 },
		{ _eP1MatchType::STD, P1TYPE_TARIFF_INDICATOR, P1TIP, "tariffind", 12, 4 },
		{ _eP1MatchType::STD, P1TYPE_USAGECURRENT, P1PUC, "powerusagec", 10, 7 },
		{ _eP1MatchType::STD, P1TYPE_DELIVCURRENT, P1PDC, "powerdelivc", 10, 7 },
		{ _eP1MatchType::STD, P1TYPE_POWERUSAGE, P1PUSGCH, "powerusage", 10, 9 },
		{ _eP1MatchType::STD, P1TYPE_POWERDELIV, P1PDLVCH, "powerdeliv", 10, 9 },
		{ _eP1MatchType::STD, P1TYPE_USAGECURRENT, P1PUCCH, "powerusagec", 10, 7 },
		{ _eP1MatchType::STD, P1TYPE_DELIVCURRENT, P1PDCCH, "powerdelivc", 10, 7 },
		{ _eP1MatchType::STD, P1TYPE_NUMPWRFAIL, P1NOPF, "numpwrfail", 12, 5 },
		{ _eP1MatchType::STD, P1TYPE_NUMLONGPWRFAIL, P1NOLPF, "numlongpwrfail", 11, 5 },
		{ _eP1MatchType::STD, P1TYPE_NUMVOLTSAGSL1, P1NOVSGL1, "numvoltsagsl1", 12, 5 },
		{ _eP1MatchType::STD, P1TYPE_NUMVOLTSAGSL2, P1NOVSGL2, "numvoltsagsl1", 12, 5 },
		{ _eP1MatchType::STD, P1TYPE_NUMVOLTSAGSL3, P1NOVSGL3, "numvoltsagsl1", 12, 5 },
		{ _eP1MatchType::STD, P1TYPE_NUMVOLTSWELLSL1, P1NOVSWL1, "numvoltswellsl1", 12, 5 },
		{ _eP1MatchType::STD, P1TYPE_NUMVOLTSWELLSL2, P1NOVSWL2, "numvoltswellsl2", 12, 5 },
		{ _eP1MatchType::STD, P1TYPE_NUMVOLTSWELLSL3, P1NOVSWL3, "numvoltswellsl3", 12, 5 },
		{ _eP1MatchType::STD, P1TYPE_VOLTAGEL1, P1VOLTL1, "voltagel1", 11, 5 },
		{ _eP1MatchType::STD, P1TYPE_VOLTAGEL2, P1VOLTL2, "voltagel2", 11, 5 },
		{ _eP1MatchType::STD, P1TYPE_VOLTAGEL3, P1VOLTL3, "voltagel3", 11, 5 },
		{ _eP1MatchType::STD, P1TYPE_AMPERAGEL1, P1AMPEREL1, "amperagel1", 11, 3 },
		{ _eP1MatchType::STD, P1TYPE_AMPERAGEL2, P1AMPEREL2, "amperagel2", 11, 3 },
		{ _eP1MatchType::STD, P1TYPE_AMPERAGEL3, P1AMPEREL3, "amperagel3", 11, 3 },
		{ _eP1MatchType::STD, P1TYPE_POWERUSEL1, P1POWUSL1, "powerusel1", 11, 6 },
		{ _eP1MatchType::STD, P1TYPE_POWERUSEL2, P1POWUSL2, "powerusel2", 11, 6 },
		{ _eP1MatchType::STD, P1TYPE_POWERUSEL3, P1POWUSL3, "powerusel3", 11, 6 },
		{ _eP1MatchType::STD, P1TYPE_POWERDELL1, P1POWDLL1, "powerdell1", 11, 6 },
		{ _eP1MatchType::STD, P1TYPE_POWERDELL2, P1POWDLL2, "powerdell2", 11, 6 },
		{ _eP1MatchType::STD, P1TYPE_POWERDELL3, P1POWDLL3, "powerdell3", 11, 6 },
		{ _eP1MatchType::STD, P1TYPE_DEMAND, P1DEMAND, "demand", 10, 7 },
		{ _eP1MatchType::STD, P1TYPE_DEMANDMAX, P1DEMANDMAX, "demandmax", 10, 13 },
		{ _eP1MatchType::DEVTYPE, P1TYPE_MBUSDEVICETYPE, P1MBTYPE, "mbusdevicetype", 11, 3 },
		{ _eP1MatchType::MBUS, P1TYPE_MBUSUSAGEDSMR4, P1MUDSMR4, "mbus_meter", 26, 8 },
		// must keep DEVTYPE, GAS, LINE17 and LINE18 in this order at end of p1_matchlist
		{ _eP1MatchType::LINE17, P1TYPE_GASTIMESTAMP, P1GTS, "gastimestamp", 11, 12 },
		{ _eP1MatchType::LINE18, P1TYPE_GASUSAGE, P1GUDSMR2, "gasusage", 1, 9 },
	}
};

struct P1MBusType
{
	P1MeterBase::P1MBusType type = P1MeterBase::P1MBusType::deviceType_Unknown;
	const char* name;
};

constexpr std::array<P1MBusType, 10> p1_supported_mbus_list{
	{
		{ P1MeterBase::P1MBusType::deviceType_Electricity , "Electricity" },
		{ P1MeterBase::P1MBusType::deviceType_Gas , "Gas" },
		{ P1MeterBase::P1MBusType::deviceType_Heat, "Heat" },
		{ P1MeterBase::P1MBusType::deviceType_WarmWater, "Warm Water" },
		{ P1MeterBase::P1MBusType::deviceType_Water, "Water" },
		//{ P1MeterBase::P1MBusType::deviceType_Heat_Cost_Allocator, "Heat Cost Allocator" },
		//{ P1MeterBase::P1MBusType::deviceType_Cooling_RT, "Cooling_RT" },
		//{ P1MeterBase::P1MBusType::deviceType_Cooling_FT, "Cooling_FT" },
		{ P1MeterBase::P1MBusType::deviceType_Heat_FT, "Heat" },
		//{ P1MeterBase::P1MBusType::deviceType_CombinedHeat_Cooling, "CombinedHeat_Cooling" },
		{ P1MeterBase::P1MBusType::deviceType_HotWater, "Hot Water" },
		{ P1MeterBase::P1MBusType::deviceType_ColdWater, "Cold Water" },
		//{ P1MeterBase::P1MBusType::deviceType_Breaker_electricity, "Breaker_electricity" },
		{ P1MeterBase::P1MBusType::deviceType_Valve_Gas_or_water, "Valve_Gas_or_water" },
		{ P1MeterBase::P1MBusType::deviceType_WasteWater, "Waste Water" },
	}
};

constexpr std::array<uint16_t, 256> p1_crc_16{
	0x0000, 0xC0C1, 0xC181, 0x0140, 0xC301, 0x03C0, 0x0280, 0xC241,
	0xC601, 0x06C0, 0x0780, 0xC741, 0x0500, 0xC5C1, 0xC481, 0x0440,
	0xCC01, 0x0CC0, 0x0D80, 0xCD41, 0x0F00, 0xCFC1, 0xCE81, 0x0E40,
	0x0A00, 0xCAC1, 0xCB81, 0x0B40, 0xC901, 0x09C0, 0x0880, 0xC841,
	0xD801, 0x18C0, 0x1980, 0xD941, 0x1B00, 0xDBC1, 0xDA81, 0x1A40,
	0x1E00, 0xDEC1, 0xDF81, 0x1F40, 0xDD01, 0x1DC0, 0x1C80, 0xDC41,
	0x1400, 0xD4C1, 0xD581, 0x1540, 0xD701, 0x17C0, 0x1680, 0xD641,
	0xD201, 0x12C0, 0x1380, 0xD341, 0x1100, 0xD1C1, 0xD081, 0x1040,
	0xF001, 0x30C0, 0x3180, 0xF141, 0x3300, 0xF3C1, 0xF281, 0x3240,
	0x3600, 0xF6C1, 0xF781, 0x3740, 0xF501, 0x35C0, 0x3480, 0xF441,
	0x3C00, 0xFCC1, 0xFD81, 0x3D40, 0xFF01, 0x3FC0, 0x3E80, 0xFE41,
	0xFA01, 0x3AC0, 0x3B80, 0xFB41, 0x3900, 0xF9C1, 0xF881, 0x3840,
	0x2800, 0xE8C1, 0xE981, 0x2940, 0xEB01, 0x2BC0, 0x2A80, 0xEA41,
	0xEE01, 0x2EC0, 0x2F80, 0xEF41, 0x2D00, 0xEDC1, 0xEC81, 0x2C40,
	0xE401, 0x24C0, 0x2580, 0xE541, 0x2700, 0xE7C1, 0xE681, 0x2640,
	0x2200, 0xE2C1, 0xE381, 0x2340, 0xE101, 0x21C0, 0x2080, 0xE041,
	0xA001, 0x60C0, 0x6180, 0xA141, 0x6300, 0xA3C1, 0xA281, 0x6240,
	0x6600, 0xA6C1, 0xA781, 0x6740, 0xA501, 0x65C0, 0x6480, 0xA441,
	0x6C00, 0xACC1, 0xAD81, 0x6D40, 0xAF01, 0x6FC0, 0x6E80, 0xAE41,
	0xAA01, 0x6AC0, 0x6B80, 0xAB41, 0x6900, 0xA9C1, 0xA881, 0x6840,
	0x7800, 0xB8C1, 0xB981, 0x7940, 0xBB01, 0x7BC0, 0x7A80, 0xBA41,
	0xBE01, 0x7EC0, 0x7F80, 0xBF41, 0x7D00, 0xBDC1, 0xBC81, 0x7C40,
	0xB401, 0x74C0, 0x7580, 0xB541, 0x7700, 0xB7C1, 0xB681, 0x7640,
	0x7200, 0xB2C1, 0xB381, 0x7340, 0xB101, 0x71C0, 0x7080, 0xB041,
	0x5000, 0x90C1, 0x9181, 0x5140, 0x9301, 0x53C0, 0x5280, 0x9241,
	0x9601, 0x56C0, 0x5780, 0x9741, 0x5500, 0x95C1, 0x9481, 0x5440,
	0x9C01, 0x5CC0, 0x5D80, 0x9D41, 0x5F00, 0x9FC1, 0x9E81, 0x5E40,
	0x5A00, 0x9AC1, 0x9B81, 0x5B40, 0x9901, 0x59C0, 0x5880, 0x9841,
	0x8801, 0x48C0, 0x4980, 0x8941, 0x4B00, 0x8BC1, 0x8A81, 0x4A40,
	0x4E00, 0x8EC1, 0x8F81, 0x4F40, 0x8D01, 0x4DC0, 0x4C80, 0x8C41,
	0x4400, 0x84C1, 0x8581, 0x4540, 0x8701, 0x47C0, 0x4680, 0x8641,
	0x8201, 0x42C0, 0x4380, 0x8341, 0x4100, 0x81C1, 0x8081, 0x4040
};

P1MeterBase::P1MeterBase()
{
	m_bDisableCRC = true;
	m_ratelimit = DEFAULT_RATE_LIMIT_P1;
	Init();
}

P1MeterBase::~P1MeterBase() = default;

void P1MeterBase::Init()
{
	if (m_ratelimit == 0)
		m_ratelimit = DEFAULT_RATE_LIMIT_P1;
	m_p1version = 0;
	m_linecount = 0;
	m_exclmarkfound = 0;
	m_CRfound = 0;
	m_bEmucsVersion = false;
	m_bChannel1 = false;
	m_demand_quarter = -1;
	m_demand_peak = -1;
	for (auto& jump : m_jumps)
		jump = _tCounterJump();
	m_lastgasusage = 0;
	m_lastSharedSendGas = 0;
	m_lastSendMBusDevice = 0;
	m_lastUpdateTime = mytime(nullptr);
	m_lastSendCalculated = mytime(nullptr);

	l_exclmarkfound = 0;
	l_bufferpos = 0;

	m_nbr_pwr_failures = -1;
	m_nbr_long_pwr_failures = -1;
	m_nbr_volt_sags_l1 = -1;
	m_nbr_volt_sags_l2 = -1;
	m_nbr_volt_sags_l3 = -1;
	m_nbr_volt_swells_l1 = -1;
	m_nbr_volt_swells_l2 = -1;
	m_nbr_volt_swells_l3 = -1;

	bool bExists = false;
	std::string tmpval;
	tmpval = GetTextSensorText(0, 7, bExists);
	if (bExists)
		m_last_nbr_pwr_failures = std::stoi(tmpval);

	tmpval = GetTextSensorText(0, 8, bExists);
	if (bExists)
		m_last_nbr_long_pwr_failures = std::stoi(tmpval);

	tmpval = GetTextSensorText(0, 9, bExists);
	if (bExists)
		m_last_nbr_volt_sags_l1 = std::stoi(tmpval);
	tmpval = GetTextSensorText(0, 10, bExists);
	if (bExists)
		m_last_nbr_volt_sags_l2 = std::stoi(tmpval);
	tmpval = GetTextSensorText(0, 11, bExists);
	if (bExists)
		m_last_nbr_volt_sags_l3 = std::stoi(tmpval);

	tmpval = GetTextSensorText(0, 12, bExists);
	if (bExists)
		m_last_nbr_volt_swells_l1 = std::stoi(tmpval);
	tmpval = GetTextSensorText(0, 13, bExists);
	if (bExists)
		m_last_nbr_volt_swells_l2 = std::stoi(tmpval);
	tmpval = GetTextSensorText(0, 14, bExists);
	if (bExists)
		m_last_nbr_volt_swells_l3 = std::stoi(tmpval);

	m_voltagel1 = -1;
	m_voltagel2 = -1;
	m_voltagel3 = -1;

	m_bReceivedAmperage = false;
	m_amperagel1 = 0;
	m_amperagel2 = 0;
	m_amperagel3 = 0;

	m_powerusel1 = -1;
	m_powerusel2 = -1;
	m_powerusel3 = -1;

	m_powerdell1 = -1;
	m_powerdell2 = -1;
	m_powerdell3 = -1;

	for (int ii = 0; ii < 3; ii++)
	{
		m_avr_rate_limit[ii].Init();
		m_avr_calculated[ii].Init();

		m_avr_calculated[ii].usage_cntr = GetKwhMeter(0, 1 + ii, bExists);
		m_avr_calculated[ii].delivery_cntr = GetKwhMeter(0, 4 + ii, bExists);
	}

	m_runningCRC = 0;
	m_crcDone = false;
	m_msgLen = 0;
	memset(&l_buffer, 0, sizeof(l_buffer));

	memset(&m_power, 0, sizeof(m_power));
	memset(&m_gas, 0, sizeof(m_gas));
	ResetTelegramCounters();

	m_power.len = sizeof(P1Power) - 1;
	m_power.type = pTypeP1Power;
	m_power.subtype = sTypeP1Power;
	m_power.ID = 1;

	m_gas.len = sizeof(P1Gas) - 1;
	m_gas.type = pTypeP1Gas;
	m_gas.subtype = sTypeP1Gas;
	m_gas.ID = 1;
	m_gas.gasusage = 0;

	m_gasmbuschannel = 0;
	m_gasprefix = "0-n";
	m_gastimestamp = "";
	m_gasclockskew = 0;
	m_gasoktime = 0;

	std::vector<std::vector<std::string> > result;
	result = m_sql.safe_query("SELECT Value FROM UserVariables WHERE (Name='P1GasMeterChannel')");
	if (!result.empty())
	{
		/*
		Gas meter not reporting any data
		When a gas meter is paired with the Smart Meter it gets assigned one of the four available channels.
		Sometimes technicians leave the old gas meter registered in the Smart Meter and Domoticz ends up with multiple gas meters
		and the wrong one is used
		To fix this you can specify a fixed channel
		Go to the Domoticz 'Set-up'->'More Options'->'User Variables' menu and create a new 'integer' value named 'P1GasMeterChannel'.
		Allowed values are 0 which is the default and enables auto select, or 1 to 4 for either of the four possible channels.
		*/
		std::string s_gasmbuschannel = result[0][0];
		if ((s_gasmbuschannel.length() == 1) && (s_gasmbuschannel[0] > 0x30) && (s_gasmbuschannel[0] < 0x35)) // value must be a single digit number between 1 and 4
		{
			m_gasmbuschannel = (char)s_gasmbuschannel[0];
			m_gasprefix[2] = m_gasmbuschannel;
			Log(LOG_STATUS, "Gas meter M-Bus channel %c enforced by 'P1GasMeterChannel' user variable", m_gasmbuschannel);

			_tMBusDevice mdevice;
			mdevice.channel = m_gasmbuschannel - 0x30;
			mdevice.name = "Gas";
			mdevice.prefix[2] = m_gasmbuschannel;
			m_mbus_devices[P1MBusType::deviceType_Gas] = mdevice;
		}
	}
	InitP1EncryptionState();
}

void P1MeterBase::InitP1EncryptionState()
{
	m_p1_encryption_state = P1EcryptionState::waitingForStartByte;
	m_currentBytePosition = 0;
	m_changeToNextStateAt = 0;
	m_dataLength = 0;
	m_systemTitle.clear();
	m_frameCounter = 0;
	m_dataPayload.clear();
	m_gcmTag.clear();
	m_gcmTag.reserve(GCMTagLength);
}


void P1MeterBase::ResetTelegramCounters()
{
	m_total_usage = 0;
	m_total_deliv = 0;
	m_tariff1_usage = 0;
	m_tariff1_deliv = 0;
	m_tariff2_usage = 0;
	m_tariff2_deliv = 0;
	m_telegram_tariff = 0;
	m_bCrcVerified = false;
}

// For Dutch meters tariff 1 is the low tariff, the Belgian e-MUCS specification has it the other way around.
// Swiss meters send the Belgian version line as well.
const char* P1MeterBase::GetTariffName() const
{
	const bool bOneIsHigh = m_bEmucsVersion && !m_bChannel1;
	return ((m_current_tariff == 1) != bOneIsHigh) ? "Low" : "High";
}

// A jump this often in a row is no damaged reading but energy used while there was no data
constexpr int P1_JUMP_CONFIRMATIONS = 10;

// Counters are cumulative Wh values (meter totals, not instantaneous Watts).
// ESMR 4/5: allow up to 200 kWh jump to survive ~24 h reconnection gaps; rejects corrupt zero-readings.
// Unsigned underflow when value < counter → result wraps to huge value → correctly rejected.
void P1MeterBase::UpdateEnergyCounter(uint32_t& counter, const unsigned long value, _tCounterJump& jump)
{
	const unsigned long maxStep = (m_p1version >= 4) ? 200000UL : P1MAXPHASEPOWER;
	if (!counter || (value - counter < maxStep))
	{
		counter = value;
		jump.count = 0;
		return;
	}
	// only a telegram with a checked CRC can confirm a jump, and a counter never goes back
	if (!m_bCrcVerified || (value < counter))
	{
		jump.count = 0;
		return;
	}
	jump.count = (jump.count && (value - jump.value < maxStep)) ? jump.count + 1 : 1;
	jump.value = value;
	if (jump.count >= P1_JUMP_CONFIRMATIONS)
	{
		Log(LOG_STATUS, "Energy counter jumped from %u to %lu Wh, accepted after %d telegrams", counter, value, jump.count);
		counter = value;
		jump.count = 0;
	}
}

void P1MeterBase::SendMBusMeter(const P1MBusType type, const std::string& name, const float value)
{
	const int NodeID = static_cast<int>(type);
	constexpr int ChildID = 1;

	// A meter sensor counts energy unless told otherwise, so water and heat get their type when created
	const bool bHeat = (type == P1MBusType::deviceType_Heat) || (type == P1MBusType::deviceType_Heat_FT);
	const std::string ID = std::to_string((NodeID * 256) + ChildID);
	auto result = m_sql.safe_query("SELECT ID FROM DeviceStatus WHERE (HardwareID=%d AND DeviceID='%q' AND Unit=0 AND Type=%d AND SubType=%d)",
		m_HwdID, ID.c_str(), pTypeRFXMeter, sTypeRFXMeterCount);
	if (result.empty())
	{
		std::string devname = name;
		const std::string sValue = std::to_string(std::llround(value * 1000.0));
		const uint64_t idx = m_sql.UpdateValue(m_HwdID, 0, ID.c_str(), 0, pTypeRFXMeter, sTypeRFXMeterCount, 12, 255, 0, sValue.c_str(), devname, true, m_Name.c_str());
		if (idx == (uint64_t)-1)
			return;
		// the counter is in liters or MJ, so the divider is 1000 whatever the global setting is
		m_sql.safe_query("UPDATE DeviceStatus SET SwitchType=%d, AddjValue2=1000 WHERE (ID='%s')", bHeat ? MTYPE_COUNTER : MTYPE_WATER, std::to_string(idx).c_str());
		if (bHeat)
			m_sql.SetDeviceOptions(idx, m_sql.BuildDeviceOptions("ValueQuantity:Heat;ValueUnits:GJ", false));
	}
	SendMeterSensor(NodeID, ChildID, 255, value, name);
}

// Older versions stored the total of the meter as tariff 1 and added tariff 2 to it. The history they
// left behind would make the first correct reading look like a huge usage, so it is corrected once:
// in every such row tariff 1 is the stored total minus the tariff 2 of that same row. Only the short
// log is changed, the days already in the calendar keep their values.
void P1MeterBase::RepairDoubleCountedTariff2()
{
	const bool bHasUsage = (m_total_usage != 0) && (m_power.powerusage2 != 0);
	const bool bHasDeliv = (m_total_deliv != 0) && (m_power.powerdeliv2 != 0);
	if (!bHasUsage && !bHasDeliv)
		return;

	auto result = m_sql.safe_query("SELECT ID, sValue FROM DeviceStatus WHERE (HardwareID=%d AND DeviceID='%d' AND Unit=%d AND Type=%d AND SubType=%d)",
		m_HwdID, m_power.ID, m_power.subtype, pTypeP1Power, m_power.subtype);
	if (result.empty())
		return;
	const std::string idx = result[0][0];
	const std::string szMarker = "P1Tariff2Checked_" + idx;
	int nChecked = 0;
	if (m_sql.GetPreferencesVar(szMarker, nChecked))
	{
		m_bTariffHistoryChecked = true;
		return;
	}

	std::vector<std::string> values;
	StringSplit(result[0][1], ";", values);
	if (values.size() < 6)
		return;

	// the stored counters add up to more than the meter has ever counted: the total is in counter 1
	auto isDoubleCounted = [](const std::string& counter1, const std::string& counter2, const unsigned long total) {
		const unsigned long long c1 = std::strtoull(counter1.c_str(), nullptr, 10);
		const unsigned long long c2 = std::strtoull(counter2.c_str(), nullptr, 10);
		return (c1 >= c2) && (c1 <= total) && (c1 + c2 > total + 10ULL);
	};
	const bool bUsage = bHasUsage && isDoubleCounted(values[0], values[1], m_total_usage);
	const bool bDeliv = bHasDeliv && isDoubleCounted(values[2], values[3], m_total_deliv);
	// Marked before anything is changed: an interrupted correction must never be applied twice, and a
	// later meter replacement must not be mistaken for a double counted history.
	m_sql.UpdatePreferencesVar(szMarker, 1);
	m_bTariffHistoryChecked = true;
	if (!bUsage && !bDeliv)
		return;

	const auto rows = m_sql.safe_query("SELECT COUNT(*) FROM MultiMeter WHERE (DeviceRowID='%q')", idx.c_str());
	if (bUsage)
	{
		m_sql.safe_query("UPDATE MultiMeter SET Value1=Value1-Value5 WHERE (DeviceRowID='%q' AND Value1>=Value5)", idx.c_str());
		values[0] = std::to_string(std::strtoull(values[0].c_str(), nullptr, 10) - std::strtoull(values[1].c_str(), nullptr, 10));
	}
	if (bDeliv)
	{
		m_sql.safe_query("UPDATE MultiMeter SET Value2=Value2-Value6 WHERE (DeviceRowID='%q' AND Value2>=Value6)", idx.c_str());
		values[2] = std::to_string(std::strtoull(values[2].c_str(), nullptr, 10) - std::strtoull(values[3].c_str(), nullptr, 10));
	}
	// also the last value, so this is not done a second time
	const std::string sValue = values[0] + ";" + values[1] + ";" + values[2] + ";" + values[3] + ";" + values[4] + ";" + values[5];
	m_sql.safe_query("UPDATE DeviceStatus SET sValue='%q' WHERE (ID='%q')", sValue.c_str(), idx.c_str());
	Log(LOG_STATUS, "Tariff 2 was counted twice by an earlier version, corrected %s short log entries of device %s", rows.empty() ? "0" : rows[0][0].c_str(), idx.c_str());
}

bool P1MeterBase::MatchLine()
{
	try {
		if ((strlen(l_buffer) < 1) || (l_buffer[0] == 0x0a))
			return true; //null value (startup)

		bool bFound = false;

		for (size_t i = 0; i < p1_matchlist.size(); ++i)
		{
			if (bFound)
				break;

			std::string sValue;

			const P1Match* t = &p1_matchlist[i];
			switch (t->matchtype)
			{
			case _eP1MatchType::ID:
				// start of data
				if (strncmp(t->key, l_buffer, strlen(t->key)) == 0)
				{
					m_linecount = 1;
					bFound = true;
				}
				continue; // we do not process anything else on this line
				break;
			case _eP1MatchType::EXCLMARK:
				// end of data
				if (strncmp(t->key, l_buffer, strlen(t->key)) == 0)
				{
					l_exclmarkfound = 1;
					bFound = true;
				}
				break;
			case _eP1MatchType::STD:
				if (strncmp(t->key, l_buffer, strlen(t->key)) == 0)
					bFound = true;
				break;
			case _eP1MatchType::DEVTYPE:
				// every device type line counts, also after a device of which we do not read the value
				if (strncmp(t->key + 3, l_buffer + 3, strlen(t->key) - 3) == 0)
					bFound = true;
				else if (m_p1_mbus_type == P1MBusType::deviceType_Unknown)
					i += 100; // skip matches with any other m-bus lines - we need to find the M0-Bus channel first
				break;
			case _eP1MatchType::MBUS:
				if (strncmp((m_gasprefix + (t->key + 3)).c_str(), l_buffer, strlen(t->key)) == 0)
				{
					// verify that 'tariff' indicator is either 1 (Nld) or 3 (Bel)
					if ((l_buffer[9] & 0xFD) == 0x31)
						bFound = true;
				}
				else
				{
					for (const auto& itt : m_mbus_devices)
					{
						if (strncmp((itt.second.prefix + (t->key + 3)).c_str(), l_buffer, strlen(t->key)) == 0)
						{
							// verify that 'tariff' indicator is either 1 (Nld) or 3 (Bel)
							if ((l_buffer[9] & 0xFD) == 0x31)
								bFound = true;
						}
					}
				}
				if (m_p1version >= 4)
					i += 100; // skip matches with any DSMR v2 gas lines
				break;
			case _eP1MatchType::LINE17:
				if (strncmp((m_gasprefix + (t->key + 3)).c_str(), l_buffer, strlen(t->key)) == 0)
				{
					m_linecount = 17;
					bFound = true;
				}
				break;
			case _eP1MatchType::LINE18:
				if ((m_linecount == 18) && (strncmp(t->key, l_buffer, strlen(t->key)) == 0))
					bFound = true;
				break;
			} //switch

			if (!bFound)
				continue;

			if (l_exclmarkfound)
			{
				// Only now the CRC of the telegram has been checked. A counter never goes back, so a damaged
				// value that got through here would be kept.
				if (m_tariff2_usage)
					UpdateEnergyCounter(m_power.powerusage2, m_tariff2_usage, m_jumps[1]);
				if (m_tariff2_deliv)
					UpdateEnergyCounter(m_power.powerdeliv2, m_tariff2_deliv, m_jumps[3]);
				if (m_telegram_tariff && (m_telegram_tariff != m_current_tariff))
				{
					m_current_tariff = m_telegram_tariff;
					Log(LOG_STATUS, "Current electricity tariff: %s", GetTariffName());
					m_mainworker.HandleHourPrice();
				}

				// x.8.0 is the total of all tariffs. A Luxembourg meter sends only this total, but Hungarian and
				// Lithuanian meters send it together with the tariff counters. Domoticz adds up counter 1 and 2,
				// so counter 1 gets the part of the total that is not in counter 2.
				if (!m_bTariffHistoryChecked && (m_total_usage || m_total_deliv))
				{
					RepairDoubleCountedTariff2();
				}
				if (!m_total_usage)
					UpdateEnergyCounter(m_power.powerusage1, m_tariff1_usage, m_jumps[0]);
				else if (m_total_usage > m_power.powerusage2)
					UpdateEnergyCounter(m_power.powerusage1, m_total_usage - m_power.powerusage2, m_jumps[0]);
				if (!m_total_deliv)
					UpdateEnergyCounter(m_power.powerdeliv1, m_tariff1_deliv, m_jumps[2]);
				else if (m_total_deliv > m_power.powerdeliv2)
					UpdateEnergyCounter(m_power.powerdeliv1, m_total_deliv - m_power.powerdeliv2, m_jumps[2]);

				m_avr_rate_limit[0].Add_Usage(m_powerusel1);
				m_avr_rate_limit[1].Add_Usage(m_powerusel2);
				m_avr_rate_limit[2].Add_Usage(m_powerusel3);
				m_avr_rate_limit[0].Add_Delivery(m_powerdell1);
				m_avr_rate_limit[1].Add_Delivery(m_powerdell2);
				m_avr_rate_limit[2].Add_Delivery(m_powerdell3);

				m_avr_calculated[0].Add_Usage(m_powerusel1);
				m_avr_calculated[1].Add_Usage(m_powerusel2);
				m_avr_calculated[2].Add_Usage(m_powerusel3);
				m_avr_calculated[0].Add_Delivery(m_powerdell1);
				m_avr_calculated[1].Add_Delivery(m_powerdell2);
				m_avr_calculated[2].Add_Delivery(m_powerdell3);

				if (m_p1version == 0)
				{
					Log(LOG_STATUS, "Meter is pre DSMR 4.0 - using DSMR 2.2 compatibility");
					m_p1version = 2;
				}
				time_t atime = mytime(nullptr);
				if (difftime(atime, m_lastUpdateTime) >= m_ratelimit)
				{
					m_lastUpdateTime = atime;
					sDecodeRXMessage(this, (const unsigned char*)&m_power, "Power", 255, nullptr);
					if (m_voltagel1 != -1) {
						SendVoltageSensor(0, 1, 255, m_voltagel1, "Voltage L1");
					}
					if (m_voltagel2 != -1) {
						SendVoltageSensor(0, 2, 255, m_voltagel2, "Voltage L2");
					}
					if (m_voltagel3 != -1) {
						SendVoltageSensor(0, 3, 255, m_voltagel3, "Voltage L3");
					}

					float avr_usage[3];
					float avr_deliv[3];
					float calculated_usage = 0;
					float calculated_deliv = 0;
					bool bHaveDelivery = false;

					for (int iif = 0; iif < 3; iif++)
					{
						avr_usage[iif] = m_avr_rate_limit[iif].Get_Usage_Avr();
						avr_deliv[iif] = m_avr_rate_limit[iif].Get_Delivery_Avr();

						m_avr_rate_limit[iif].ResetTotals();

						if (avr_usage[iif] != -1) {
							calculated_usage += avr_usage[iif];
							SendWattMeter(0, 1 + iif, 255, round(avr_usage[iif]), std_format("Usage L%d", 1 + iif));
						}
						if (avr_deliv[iif] != -1) {
							bHaveDelivery = true;
							calculated_deliv += avr_deliv[iif];
							SendWattMeter(0, 4 + iif, 255, round(avr_deliv[iif]), std_format("Delivery L%d", 1 + iif));
						}
					}

					// create calculated usage/delivery Watt sensors
					SendWattMeter(0, 7, 255, round(calculated_usage), "Actual Usage (L1 + L2 + L3)");
					if (bHaveDelivery)
						SendWattMeter(0, 8, 255, round(calculated_deliv), "Actual Delivery (L1 + L2 + L3)");

					if (m_demand_quarter != -1)
						SendWattMeter(0, 9, 255, m_demand_quarter, "Quarter hour demand");
					if (m_demand_peak != -1)
						SendWattMeter(0, 10, 255, m_demand_peak, "Peak demand this month");

					if (m_nbr_pwr_failures != -1) {
						SendTextSensorWhenDifferent(7, m_nbr_pwr_failures, m_last_nbr_pwr_failures, "# Power failures");
					}
					if (m_nbr_long_pwr_failures != -1) {
						SendTextSensorWhenDifferent(8, m_nbr_long_pwr_failures, m_last_nbr_long_pwr_failures, "# Long power failures");
					}
					if (m_nbr_volt_sags_l1 != -1) {
						SendTextSensorWhenDifferent(9, m_nbr_volt_sags_l1, m_last_nbr_volt_sags_l1, "# Voltage sags L1");
					}
					if (m_nbr_volt_sags_l2 != -1) {
						SendTextSensorWhenDifferent(10, m_nbr_volt_sags_l2, m_last_nbr_volt_sags_l2, "# Voltage sags L2");
					}
					if (m_nbr_volt_sags_l3 != -1) {
						SendTextSensorWhenDifferent(11, m_nbr_volt_sags_l3, m_last_nbr_volt_sags_l3, "# Voltage sags L3");
					}
					if (m_nbr_volt_swells_l1 != -1) {
						SendTextSensorWhenDifferent(12, m_nbr_volt_swells_l1, m_last_nbr_volt_swells_l1, "# Voltage swells L1");
					}
					if (m_nbr_volt_swells_l2 != -1) {
						SendTextSensorWhenDifferent(13, m_nbr_volt_swells_l2, m_last_nbr_volt_swells_l2, "# Voltage swells L2");
					}
					if (m_nbr_volt_swells_l3 != -1) {
						SendTextSensorWhenDifferent(14, m_nbr_volt_swells_l3, m_last_nbr_volt_swells_l3, "# Voltage swells L3");
					}

					if (
						(m_voltagel1 != -1)
						&& (m_voltagel2 != -1)
						&& (m_voltagel3 != -1)
						)
					{
						// The ampere is rounded to whole numbers and therefor not accurate enough
						// Therefor we calculate this ourselfs I=P/U, I1=(m_power.m_powerusel1/m_voltagel1)
						// On a 3x230V grid L2 is the reference and its voltage is 0
						auto current = [](const float power, const float voltage) { return (voltage > 0) ? power / voltage : 0.F; };
						float I1 = current(avr_usage[0], m_voltagel1);
						float I2 = current(avr_usage[1], m_voltagel2);
						float I3 = current(avr_usage[2], m_voltagel3);
						SendCurrentSensor(0, 255, I1, I2, I3, "Current L1/L2/L3");

						//Do the same for delivered
						if (
							(m_powerdell1 != -1)
							|| (m_powerdell2 != -1)
							|| (m_powerdell3 != -1)
							)
						{
							I1 = current(avr_deliv[0], m_voltagel1);
							I2 = current(avr_deliv[1], m_voltagel2);
							I3 = current(avr_deliv[2], m_voltagel3);
							SendCurrentSensor(1, 255, I1, I2, I3, "Delivery Current L1/L2/L3");
						}
					}

					if ((m_gas.gasusage > 0) && ((m_gas.gasusage != m_lastgasusage) || (difftime(atime, m_lastSharedSendGas) >= 300)))
					{
						//only update gas when there is a new value, or 5 minutes are passed
						if (m_gasclockskew >= 300)
						{
							// just accept it - we cannot sync to our clock
							m_lastSharedSendGas = atime;
							m_lastgasusage = m_gas.gasusage;
							sDecodeRXMessage(this, (const unsigned char*)&m_gas, "Gas", 255, nullptr);
						}
						else if (atime >= m_gasoktime)
						{
							struct tm ltime;
							localtime_r(&atime, &ltime);
							char myts[80];
							sprintf(myts, "%02d%02d%02d%02d%02d%02dW", ltime.tm_year % 100, ltime.tm_mon + 1, ltime.tm_mday, ltime.tm_hour, ltime.tm_min, ltime.tm_sec);
							if (ltime.tm_isdst)
								myts[12] = 'S';
							if ((m_gastimestamp.length() > 13) || (strncmp(myts, m_gastimestamp.c_str(), m_gastimestamp.length()) >= 0))
							{
								m_lastSharedSendGas = atime;
								m_lastgasusage = m_gas.gasusage;
								m_gasoktime += 300;
								sDecodeRXMessage(this, (const unsigned char*)&m_gas, "Gas", 255, nullptr);
							}
							else // gas clock is ahead
							{
								struct tm gastm;
								gastm.tm_year = atoi(m_gastimestamp.substr(0, 2).c_str()) + 100;
								gastm.tm_mon = atoi(m_gastimestamp.substr(2, 2).c_str()) - 1;
								gastm.tm_mday = atoi(m_gastimestamp.substr(4, 2).c_str());
								gastm.tm_hour = atoi(m_gastimestamp.substr(6, 2).c_str());
								gastm.tm_min = atoi(m_gastimestamp.substr(8, 2).c_str());
								gastm.tm_sec = atoi(m_gastimestamp.substr(10, 2).c_str());
								if (m_gastimestamp.length() == 12)
									gastm.tm_isdst = -1;
								else if (m_gastimestamp[12] == 'W')
									gastm.tm_isdst = 0;
								else
									gastm.tm_isdst = 1;

								time_t gtime = mktime(&gastm);
								m_gasclockskew = difftime(gtime, atime);
								if (m_gasclockskew >= 300)
								{
									Log(LOG_ERROR, "Unable to synchronize to the gas meter clock because it is more than 5 minutes ahead of my time");
								}
								else {
									m_gasoktime = gtime;
									Log(LOG_STATUS, "Gas meter clock is %i seconds ahead - wait for my clock to catch up", (int)m_gasclockskew);
								}
							}
						}
					} //gas
					for (auto& itt : m_mbus_devices)
					{
						if ((itt.second.usage > 0) && ((itt.second.usage != itt.second.last_usage) || (difftime(atime, m_lastSendMBusDevice) >= 300)))
						{
							SendMBusMeter(itt.first, itt.second.name, itt.second.usage);
							itt.second.last_usage = itt.second.usage;
							m_lastSendMBusDevice = atime;
						} //water
					}
				} //if (difftime(atime, m_lastUpdateTime) >= m_ratelimit)

#define kWh_Update_Interval 10
				// Integrate per-phase energy using the ACTUAL elapsed time since the previous
				// accumulation instead of assuming exactly kWh_Update_Interval seconds passed.
				// With an irregular telegram cadence (gateway hiccups, high ratelimit) the fixed
				// crediting systematically under-counts. A long data gap is capped so a stale
				// average is not extrapolated across it.
				// Note: these counters integrate per-phase GROSS power (OBIS 21/41/61.7.0 and
				// 22/42/62.7.0). Meters net simultaneous cross-phase import/export in their
				// 1.8.x/2.8.x registers (e.g. solar/battery exporting on one phase while another
				// phase imports), so these calculated totals legitimately read higher than the
				// meter registers on installations with per-phase generation.
				if (difftime(atime, m_lastSendCalculated) >= kWh_Update_Interval)
				{
					double elapsed = difftime(atime, m_lastSendCalculated);
					if (elapsed > 4 * kWh_Update_Interval)
						elapsed = 4 * kWh_Update_Interval; // data gap: credit at most 40 seconds
					m_lastSendCalculated = atime;

					for (int iif = 0; iif < 3; iif++)
					{
						float avr_usage = m_avr_calculated[iif].Get_Usage_Avr();
						float avr_deliv = m_avr_calculated[iif].Get_Delivery_Avr();
						m_avr_calculated[iif].ResetTotals();

						// An average of exactly -1 means the phase never reported (the -1 init
						// value was accumulated every telegram, e.g. a single phase meter):
						// skip it, or the counter would slowly decay by -1 W worth of energy.
						if (avr_usage != -1)
						{
							m_avr_calculated[iif].usage_cntr += (avr_usage * elapsed / 3600.0);
							if (m_avr_calculated[iif].usage_cntr > 0)
								SendKwhMeter(0, 1 + iif, 255, round(avr_usage), m_avr_calculated[iif].usage_cntr * 0.001, std_format("kWh Usage L%d (Calculated)", 1 + iif));
						}
						if (avr_deliv != -1)
						{
							m_avr_calculated[iif].delivery_cntr += (avr_deliv * elapsed / 3600.0);
							if (m_avr_calculated[iif].delivery_cntr > 0)
								SendKwhMeter(0, 4 + iif, 255, round(avr_deliv), m_avr_calculated[iif].delivery_cntr * 0.001, std_format("kWh Delivery L%d (Calculated)", 1 + iif));
						}
					}
				} //if (difftime(atime, m_lastSendCalculated) >= kWh_Update_Interval)

				m_linecount = 0;
				l_exclmarkfound = 0;
			}
			else
			{
				// a shorter line would leave the bytes of an earlier one after the start position
				std::string vString = (strlen(l_buffer) > t->start) ? l_buffer + t->start : "";

				size_t ePos = vString.find_first_of("*)");
				if (ePos == std::string::npos)
				{
					// invalid message: value not delimited
					Log(LOG_NORM, "Dismiss incoming - value is not delimited in line \"%s\"", l_buffer);
					return false;
				}

				if (ePos > 0)
				{
					sValue = vString.substr(0, ePos);
#ifdef _DEBUG
					Log(LOG_NORM, "Key: %s, Value: %s", t->topic, sValue.c_str());
#endif
				}

				// Most meters send kWh and kW, but for example the Sagemcom T210-D-r (Austria) sends Wh and W
				const size_t uPos = vString.find_first_not_of("0123456789.");
				const float unitFactor = ((uPos != std::string::npos) && (vString.compare(uPos, 2, "*W") == 0)) ? 1.0F : 1000.0F;

				unsigned long temp_usage = 0;
				float temp_volt = 0;
				float temp_ampere = 0;
				float temp_power = 0;
				float temp_float = 0;
				P1MBusType mbus_type = P1MBusType::deviceType_Unknown;
				uint8_t mbus_channel = 0;

				switch (t->type)
				{
				case P1TYPE_VERSION:
					if (t->width == 5)
						m_bEmucsVersion = true;
					if (m_p1version == 0)
					{
						char szVersion[12];
						if (t->width == 5)
						{
							// Belgian meters are based on DSMR 5, some of them send this version hex encoded
							m_p1version = 5;
							std::string version = sValue;
							if (version.size() > 5)
							{
								version.clear();
								for (size_t pos = 0; pos + 1 < sValue.size(); pos += 2)
									version += static_cast<char>(std::stoi(sValue.substr(pos, 2), nullptr, 16));
							}
							Log(LOG_STATUS, "Meter reports e-MUCS version %s", version.c_str());
						}
						else // if (t->width == 2)
						{
							// Dutch meter
							m_p1version = sValue.at(0) - 0x30;
							sprintf(szVersion, "ESMR %c.%c", sValue.at(0), sValue.at(1));
							if (m_p1version < 5)
								szVersion[0] = 'D';
							Log(LOG_STATUS, "Meter reports as %s", szVersion);
						}
					}
					break;
				case P1TYPE_MBUSDEVICETYPE:
					mbus_type = (P1MBusType)std::stoul(sValue);
					mbus_channel = l_buffer[2];
					//Open Metering System Specification 4.3.3 table 2 (Device Types of OMS-Meter)
					/*
					* Electricity meter 02h
					* Gas meter 03h
					* Heat meter 04h
					* Warm water meter (30�C ... 90�C) 06h
					* Water meter 07h
					* Heat Cost Allocator 08h
					* Cooling meter (Volume measured at return temperature: outlet) 0Ah
					* Cooling meter (Volume measured at flow temperature: inlet) 0Bh
					* Heat meter (Volume measured at flow temperature: inlet) 0Ch
					* Combined Heat / Cooling meter 0Dh
					* Hot water meter (= 90�C) 15h
					* Cold water meter a 16h
					* Breaker (electricity) 20h
					* Valve (gas or water) 21h
					* Waste water meter 28h
					*/
					if (mbus_type == P1MBusType::deviceType_Gas)
					{
						if (m_gasmbuschannel == 0)
						{
							m_gasmbuschannel = (char)l_buffer[2];
							if (m_gasprefix[2] == 'n')
								Log(LOG_STATUS, "Found gas meter on M-Bus channel %c", m_gasmbuschannel);
							m_gasprefix[2] = m_gasmbuschannel;
						}
					}
					else
					{
						for (const auto& itt : p1_supported_mbus_list)
						{
							if (mbus_type == itt.type)
							{
								if (m_mbus_devices.find(mbus_type) == m_mbus_devices.end())
								{
									//new
									_tMBusDevice mdevice;
									mdevice.channel = l_buffer[2] - 0x30;
									mdevice.name = itt.name;
									mdevice.prefix[2] = (char)l_buffer[2];
									m_mbus_devices[mbus_type] = mdevice;
									Log(LOG_STATUS, "Found '%s' meter on M-Bus channel %c", itt.name, mdevice.channel);
								}
							}
						}
					}
					m_p1_mbus_type = mbus_type;
					m_p1_mbus_channel = l_buffer[2];
					break;
				case P1TYPE_POWERUSAGE:
					if (l_buffer[2] == '1')
						m_bChannel1 = true;
					temp_usage = (unsigned long)std::llround(std::stod(sValue) * unitFactor);
					if (l_buffer[8] == 0x30)
						m_total_usage = temp_usage; // total of all tariffs
					else if (l_buffer[8] == 0x31)
						m_tariff1_usage = temp_usage; // the counters are updated at the end of the telegram
					else if (l_buffer[8] == 0x32)
						m_tariff2_usage = temp_usage;
					break;
				case P1TYPE_POWERDELIV:
					temp_usage = (unsigned long)std::llround(std::stod(sValue) * unitFactor);
					if (l_buffer[8] == 0x30)
						m_total_deliv = temp_usage;
					else if (l_buffer[8] == 0x31)
						m_tariff1_deliv = temp_usage;
					else if (l_buffer[8] == 0x32)
						m_tariff2_deliv = temp_usage;
					break;
				case P1TYPE_TARIFF_INDICATOR:
					m_telegram_tariff = std::stoi(sValue);
					break;
				case P1TYPE_USAGECURRENT:
					temp_usage = (unsigned long)(std::stof(sValue) * unitFactor); // Watt
					if (temp_usage < P1MAXTOTALPOWER)
						m_power.usagecurrent = temp_usage;
					break;
				case P1TYPE_DELIVCURRENT:
					temp_usage = (unsigned long)(std::stof(sValue) * unitFactor); // Watt;
					if (temp_usage < P1MAXTOTALPOWER)
						m_power.delivcurrent = temp_usage;
					break;
				case P1TYPE_NUMPWRFAIL:
					m_nbr_pwr_failures = std::stoi(sValue);
					break;
				case P1TYPE_NUMLONGPWRFAIL:
					m_nbr_long_pwr_failures = std::stoi(sValue);
					break;
				case P1TYPE_NUMVOLTSAGSL1:
					m_nbr_volt_sags_l1 = std::stoi(sValue);
					break;
				case P1TYPE_NUMVOLTSAGSL2:
					m_nbr_volt_sags_l2 = std::stoi(sValue);
					break;
				case P1TYPE_NUMVOLTSAGSL3:
					m_nbr_volt_sags_l3 = std::stoi(sValue);
					break;
				case P1TYPE_NUMVOLTSWELLSL1:
					m_nbr_volt_swells_l1 = std::stoi(sValue);
					break;
				case P1TYPE_NUMVOLTSWELLSL2:
					m_nbr_volt_swells_l2 = std::stoi(sValue);
					break;
				case P1TYPE_NUMVOLTSWELLSL3:
					m_nbr_volt_swells_l3 = std::stoi(sValue);
					break;
				case P1TYPE_VOLTAGEL1:
					temp_volt = std::stof(sValue);
					if (temp_volt < 300)
						m_voltagel1 = temp_volt; //Voltage L1;
					break;
				case P1TYPE_VOLTAGEL2:
					temp_volt = std::stof(sValue);
					if (temp_volt < 300)
						m_voltagel2 = temp_volt; //Voltage L2;
					break;
				case P1TYPE_VOLTAGEL3:
					temp_volt = std::stof(sValue);
					if (temp_volt < 300)
						m_voltagel3 = temp_volt; //Voltage L3;
					break;
				case P1TYPE_AMPERAGEL1:
					temp_ampere = std::stof(sValue);
					if (temp_ampere < 100)
					{
						m_amperagel1 = temp_ampere; //Amperage L1;
						m_bReceivedAmperage = true;
					}
					break;
				case P1TYPE_AMPERAGEL2:
					temp_ampere = std::stof(sValue);
					if (temp_ampere < 100)
					{
						m_amperagel2 = temp_ampere; //Amperage L2;
						m_bReceivedAmperage = true;
					}
					break;
				case P1TYPE_AMPERAGEL3:
					temp_ampere = std::stof(sValue);
					if (temp_ampere < 100)
					{
						m_amperagel3 = temp_ampere; //Amperage L3;
						m_bReceivedAmperage = true;
					}
					break;
				case P1TYPE_POWERUSEL1:
					temp_power = std::stof(sValue) * unitFactor;
					if (temp_power < P1MAXPHASEPOWER)
						m_powerusel1 = temp_power; //Power Used L1;
					break;
				case P1TYPE_POWERUSEL2:
					temp_power = std::stof(sValue) * unitFactor;
					if (temp_power < P1MAXPHASEPOWER)
						m_powerusel2 = temp_power; //Power Used L2;
					break;
				case P1TYPE_POWERUSEL3:
					temp_power = std::stof(sValue) * unitFactor;
					if (temp_power < P1MAXPHASEPOWER)
						m_powerusel3 = temp_power; //Power Used L3;
					break;
				case P1TYPE_POWERDELL1:
					temp_power = std::stof(sValue) * unitFactor;
					if (temp_power < P1MAXPHASEPOWER)
						m_powerdell1 = temp_power; //Power Used L1;
					break;
				case P1TYPE_POWERDELL2:
					temp_power = std::stof(sValue) * unitFactor;
					if (temp_power < P1MAXPHASEPOWER)
						m_powerdell2 = temp_power; //Power Used L2;
					break;
				case P1TYPE_POWERDELL3:
					temp_power = std::stof(sValue) * unitFactor;
					if (temp_power < P1MAXPHASEPOWER)
						m_powerdell3 = temp_power; //Power Used L3;
					break;
				case P1TYPE_DEMAND:
					temp_power = std::stof(sValue) * unitFactor;
					if ((temp_power >= 0) && (temp_power < P1MAXTOTALPOWER))
						m_demand_quarter = std::round(temp_power);
					break;
				case P1TYPE_DEMANDMAX:
				{
					// the value comes after the time of the peak, which has no fixed length
					const char* pValue = strrchr(l_buffer, '(');
					const char* pUnit = (pValue != nullptr) ? strchr(pValue, '*') : nullptr;
					if (pUnit == nullptr)
						break;
					temp_power = std::stof(pValue + 1) * ((strncmp(pUnit, "*W", 2) == 0) ? 1.0F : 1000.0F);
					if ((temp_power >= 0) && (temp_power < P1MAXTOTALPOWER))
						m_demand_peak = std::round(temp_power);
					break;
				}
				case P1TYPE_GASTIMESTAMP:
					m_gastimestamp = sValue;
					break;
				case P1TYPE_GASUSAGE:
				case P1TYPE_MBUSUSAGEDSMR4:
					temp_float = std::stof(sValue);
					// a float cannot hold every liter of a meter above 16777 m3
					{
						const double dUsage = std::stod(sValue) * 1000.0;
						if (!((dUsage >= 0) && (dUsage <= UINT32_MAX)))
							break; // not a possible counter value
						temp_usage = (unsigned long)std::llround(dUsage);
					}

					if (
						(t->type == P1TYPE_GASUSAGE)
						|| (m_p1_mbus_type == P1MBusType::deviceType_Gas)
						)
					{
						if (!m_gas.gasusage || m_p1version >= 4)
							m_gas.gasusage = temp_usage;
						else if (temp_usage - m_gas.gasusage < 20000)
							m_gas.gasusage = temp_usage;
					}
					else
					{
						for (auto& itt : m_mbus_devices)
						{
							if (itt.first == m_p1_mbus_type)
							{
								itt.second.usage = temp_float;
							}
						}
					}
					break;
				}
				if (ePos > 0 && (sValue.size() != ePos))
				{
					// invalid message: value is not a number
					Log(LOG_NORM, "Dismiss incoming - value in line \"%s\" is not a number", l_buffer);
					return false;
				}

				if (t->type == P1TYPE_MBUSUSAGEDSMR4)
				{
					// need to get timestamp from this line as well
					vString = l_buffer + 11;
					if (m_p1_mbus_type == P1MBusType::deviceType_Gas)
					{
						m_gastimestamp = vString.substr(0, 13);
#ifdef _DEBUG
						Log(LOG_NORM, "Key: gastimestamp, Value: %s", m_gastimestamp.c_str());
#endif
					}
					else
					{
						for (auto& itt : m_mbus_devices)
						{
							if (itt.first == m_p1_mbus_type)
							{
								itt.second.timestamp = vString.substr(0, 13);
#ifdef _DEBUG
								Log(LOG_NORM, "Key: %s timestamp value: %s", itt.second.name.c_str(), itt.second.timestamp.c_str());
#endif
							}
						}
					}
					m_p1_mbus_type = P1MBusType::deviceType_Unknown;
				}
			}
		}
		return true;
	}
	catch (const std::exception& e)
	{
		Log(LOG_NORM, "P1Meter: Line parsing error (%s)", e.what());
	}
	return false;
}


/*
/ 	DSMR 4.0 defines a CRC checksum at the end of the message, calculated from
/	and including the message starting character '/' upto and including the message
/	end character '!'. According to the specs the CRC is a 16bit checksum using the
/	polynomial x^16 + x^15 + x^2 + 1, however input/output are reflected.
*/

bool P1MeterBase::CheckCRC()
{
	// sanity checks
	if (l_buffer[1] == 0)
	{
		if (m_p1version == 0)
		{
			Log(LOG_STATUS, "Meter is pre DSMR 4.0 and does not send a CRC checksum - using DSMR 2.2 compatibility");
			m_p1version = 2;
		}
		// always return true with pre DSMRv4 format message
		return true;
	}

	// some meters send the CRC without a leading zero, so fewer than 4 characters are fine
	if (strlen(l_buffer) > 5)
	{
		// trailing characters after CRC
		Log(LOG_NORM, "Dismiss incoming - CRC value in message has trailing characters");
		return false;
	}

	if (!m_CRfound)
	{
		Log(LOG_NORM, "You appear to have middleware that changes the message content - skipping CRC validation");
		return true;
	}

	// retrieve CRC from the current line
	char crc_str[5];
	strncpy(crc_str, l_buffer + 1, 4);
	crc_str[4] = 0;
	uint16_t m_crc16 = (uint16_t)strtoul(crc_str, nullptr, 16);

	// CRC was computed incrementally during parsing — no need to loop again
	if (m_runningCRC != m_crc16)
	{
		Log(LOG_NORM, "Dismiss incoming - CRC failed");
	}
	m_bCrcVerified = (m_runningCRC == m_crc16);
	return m_bCrcVerified;
}

void P1MeterBase::SendTextSensorWhenDifferent(const int ID, const int value, int& cmp_value, const std::string& Name)
{
	if (value == cmp_value)
		return; //no difference
	cmp_value = value;
	SendTextSensor(0, ID, 255, std::to_string(value), Name);
}


bool P1MeterBase::ParseP1EncryptedData(const uint8_t p1_byte)
{
	switch (m_p1_encryption_state)
	{
	case P1EcryptionState::waitingForStartByte:
		if (p1_byte == 0xDB)
		{
			InitP1EncryptionState();
			m_p1_encryption_state = P1EcryptionState::readSystemTitleLength;
		}
		break;
	case P1EcryptionState::readSystemTitleLength:
		m_p1_encryption_state = P1EcryptionState::readSystemTitle;
		// 2 start bytes (position 0 and 1) + system title length
		m_changeToNextStateAt = 1 + int(p1_byte);
		m_systemTitle.clear();
		break;
	case P1EcryptionState::readSystemTitle:
		m_systemTitle.insert(m_systemTitle.end(), 1, p1_byte);
		if (m_currentBytePosition >= m_changeToNextStateAt)
		{
			m_p1_encryption_state = P1EcryptionState::readSeparator82;
			m_changeToNextStateAt++;
		}
		break;
	case P1EcryptionState::readSeparator82:
		if (p1_byte == 0x82)
		{
			m_p1_encryption_state = P1EcryptionState::readPayloadLength; // Ignore separator byte
			m_changeToNextStateAt += 2;
		}
		else {
			//Missing separator (0x82). Dropping telegram
			m_p1_encryption_state = P1EcryptionState::waitingForStartByte;
		}
		break;
	case P1EcryptionState::readPayloadLength:
		m_dataLength <<= 8;
		m_dataLength |= int(p1_byte);
		if (m_currentBytePosition >= m_changeToNextStateAt)
		{
			// security byte, frame counter, payload and authentication tag
			if ((m_dataLength <= 1 + 4 + GCMTagLength) || (m_dataLength > P1MAXTELEGRAMSIZE + 1 + 4 + GCMTagLength))
			{
				//something is not right here
				m_p1_encryption_state = P1EcryptionState::waitingForStartByte;
				break;
			}
			m_p1_encryption_state = P1EcryptionState::readSeparator30;
			m_changeToNextStateAt++;
		}
		break;
	case P1EcryptionState::readSeparator30:
		if (p1_byte == 0x30)
		{
			m_p1_encryption_state = P1EcryptionState::readFrameCounter;
			// 4 bytes for frame counter
			m_changeToNextStateAt += 4;
		}
		else {
			//Missing separator (0x30). Dropping telegram
			m_p1_encryption_state = P1EcryptionState::waitingForStartByte;
		}
		break;
	case P1EcryptionState::readFrameCounter:
		m_frameCounter <<= 8;
		m_frameCounter |= p1_byte;
		if (m_currentBytePosition >= m_changeToNextStateAt)
		{
			m_p1_encryption_state = P1EcryptionState::readPayload;
			m_changeToNextStateAt += m_dataLength - 17;
			m_dataPayload.reserve(m_dataLength - 17);
		}
		break;
	case P1EcryptionState::readPayload:
		m_dataPayload.insert(m_dataPayload.end(), 1, p1_byte);
		if (m_currentBytePosition >= m_changeToNextStateAt)
		{
			m_p1_encryption_state = P1EcryptionState::readGcmTag;
			m_changeToNextStateAt += GCMTagLength;
		}
		break;
	case P1EcryptionState::readGcmTag:
		// All input has been read.
		m_gcmTag.insert(m_gcmTag.end(), 1, p1_byte);
		if (m_currentBytePosition >= m_changeToNextStateAt)
		{
			m_p1_encryption_state = P1EcryptionState::doneReadingTelegram;
		}
		break;
	}
	m_currentBytePosition++;
	if (m_p1_encryption_state == P1EcryptionState::doneReadingTelegram)
	{
		m_p1_encryption_state = P1EcryptionState::waitingForStartByte;
		return true;
	}
	return false;
}


/*
/ 	ParseP1Data() can be called with either a complete message (P1MeterTCP) or individual
/	lines (P1MeterSerial).
/
/	While it is technically possible to do a CRC check line by line, we like to keep
/	things organized and assemble the complete message before running that check. If the
/	message is DSMR 4.0+ of course.
/
/	Because older DSMR standard does not contain a CRC we still need the validation rules
/	in Matchline(). In fact, one of them is essential for keeping Domoticz from crashing
/	in specific cases of bad data. In essence this means that a CRC check will only be
/	done if the message passes all other validation rules
*/

void P1MeterBase::ParseP1Data(const uint8_t* pDataIn, const int LenIn, const bool disable_crc, int ratelimit)
{
	m_ratelimit = ratelimit;

	if (!m_bIsEncrypted)
	{
		ParsePlainP1Data(pDataIn, LenIn, disable_crc);
		return;
	}

	// one block can hold the end of a frame and the start of the next one
	for (int ii = 0; ii < LenIn; ii++)
	{
		if (ParseP1EncryptedData(pDataIn[ii]))
			DecryptP1Telegram(disable_crc);
	}
}

void P1MeterBase::DecryptP1Telegram(const bool disable_crc)
{
	std::string iv = m_systemTitle;
	iv.append(1, (m_frameCounter & 0xFF000000) >> 24);
	iv.append(1, (m_frameCounter & 0x00FF0000) >> 16);
	iv.append(1, (m_frameCounter & 0x0000FF00) >> 8);
	iv.append(1, m_frameCounter & 0x000000FF);

	// The authentication tag (m_gcmTag) is not verified, that would need the authentication key as well.
	// The telegram is protected by its own CRC.
	std::vector<uint8_t> plain(m_dataPayload.size() + 16);

	EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
	if (ctx == nullptr)
		return;
	int outlen = 0;
	const bool bOk = (m_szHexKey.size() == 16)
		&& (EVP_DecryptInit_ex(ctx, EVP_aes_128_gcm(), nullptr, nullptr, nullptr) == 1)
		&& (EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_AEAD_SET_IVLEN, static_cast<int>(iv.size()), nullptr) == 1)
		&& (EVP_DecryptInit_ex(ctx, nullptr, nullptr, (const unsigned char*)m_szHexKey.data(), (const unsigned char*)iv.c_str()) == 1)
		&& (EVP_DecryptUpdate(ctx, plain.data(), &outlen, (const unsigned char*)m_dataPayload.data(), static_cast<int>(m_dataPayload.size())) == 1);
	EVP_CIPHER_CTX_free(ctx);

	if (!bOk || (outlen <= 0) || (plain[0] != '/'))
	{
		Log(LOG_NORM, "Dismiss incoming - telegram could not be decrypted, check the decryption key");
		return;
	}
	ParsePlainP1Data(plain.data(), outlen, disable_crc);
}

void P1MeterBase::StartTelegram(const bool disable_crc)
{
	// New telegram detected ('/'). If the previous telegram's '!' line is still pending in l_buffer
	// (e.g. data arrived split across two calls), validate it against m_runningCRC before resetting
	// state, m_runningCRC still holds the previous message's accumulated value at this point.
	// An oversized line fills l_buffer completely and leaves no room for the terminator.
	if ((l_buffer[0] == 0x21) && !l_exclmarkfound && (m_linecount > 0) && (l_bufferpos > 0) && (l_bufferpos < sizeof(l_buffer)))
	{
		Log(LOG_STATUS, "WARNING: got new message but buffer still contains unprocessed data from previous message.");
		l_buffer[l_bufferpos] = 0;
		if (disable_crc || CheckCRC())
		{
			MatchLine();
		}
	}
	m_linecount = 1;
	l_bufferpos = 0;
	m_runningCRC = 0;
	m_crcDone = false;
	m_msgLen = 0;
	m_exclmarkfound = 0;
	m_p1_mbus_type = P1MBusType::deviceType_Unknown;
	ResetTelegramCounters();
}

void P1MeterBase::ParsePlainP1Data(const uint8_t* pData, const int Len, const bool disable_crc)
{
	int ii = 0;
	// a new message should not start with an empty line, but just in case it does (crude check is sufficient here)
	while ((ii < Len) && (m_linecount == 0) && (pData[ii] < 0x10))
	{
		ii++;
	}

	const int first = ii;

	// a '/' between the parentheses of a value, for example in a text message, is not the start of a telegram
	auto insideValue = [this]() {
		const char* end = l_buffer + l_bufferpos;
		return std::count(static_cast<const char*>(l_buffer), end, '(') > std::count(static_cast<const char*>(l_buffer), end, ')');
	};

	// single pass: parse lines and accumulate CRC simultaneously
	while (ii < Len)
	{
		// A telegram starts with a '/' at the start of a line, and no other line does. The serial port can
		// deliver single bytes, so the start of a block says nothing about the start of a line. A '/' there is
		// still accepted when the previous telegram is not ended by a newline.
		if (pData[ii] == 0x2f)
		{
			const bool bStart = (m_linecount == 0)
				? ((ii == first) || (pData[ii - 1] == 0x0a))
				: ((l_bufferpos == 0) || ((ii == first) && !insideValue()));
			if (bStart)
				StartTelegram(disable_crc);
		}
		if (m_linecount == 0)
		{
			ii++; // not in a telegram
			continue;
		}

		const unsigned char c = pData[ii];
		ii++;

		// Accumulate CRC over every byte from '/' up to and including '!'
		if (!disable_crc && !m_crcDone)
		{
			m_runningCRC = (m_runningCRC >> 8) ^ p1_crc_16[(m_runningCRC ^ c) & 0xFF];
			if (c == 0x21)
				m_crcDone = true;
		}

		if (c == 0x0d)
		{
			m_CRfound = 1;
			continue;
		}

		if (c == 0x0a)
		{
			// close string, parse line and clear it.
			m_linecount++;
			if ((l_bufferpos > 0) && (l_bufferpos < sizeof(l_buffer)))
			{
				// don't try to match empty or oversized lines
				l_buffer[l_bufferpos] = 0;
				if (l_buffer[0] == 0x21 && !disable_crc && !CheckCRC())
				{
					m_linecount = 0;
				}
				else if (!MatchLine())
				{
					// discard message
					m_linecount = 0;
				}
			}
			l_bufferpos = 0;
		}
		else
		{
			m_msgLen++;
			if (m_msgLen > P1MAXTELEGRAMSIZE)
			{
				// discard oversized message
				if ((Len > 600) || (pData[0] == 0x21))
					Log(LOG_NORM, "Dismiss incoming - message oversized");
				m_linecount = 0;
				continue;
			}
			if (l_bufferpos < sizeof(l_buffer))
			{
				l_buffer[l_bufferpos] = c;
				l_bufferpos++;
			}
		}
	}
}
