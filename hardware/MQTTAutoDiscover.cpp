#include "stdafx.h"
#include "MQTT.h"
#include "MQTTAutoDiscover.h"
#include "../main/json_helper.h"
#include "../main/JinjaLite.h"
#include "../main/Helper.h"
#include "../main/HTMLSanitizer.h"
#include "../main/Logger.h"
#include "../main/mainworker.h"
#include "../main/SQLHelper.h"
#include "../main/WebServer.h"
#include "../notifications/NotificationHelper.h"
#include <cctype>
#include <iostream>
#include <mutex>
#include <set>
#include <regex>
#include <boost/algorithm/string/predicate.hpp>

#define PENDING_USER_TIMEOUT_SECONDS 120

std::set<std::string> allowed_components = {
		"binary_sensor",
		"button",
		"climate",
		"cover",
		"device_automation",
		"light",
		"lock",
		"number",
		"select",
		"sensor",
		"switch",
		"fan",
		"text"
};

enum SwitchCommands {
	COMMAND_UNKNOWN = -1,
	COMMAND_ON,
	COMMAND_OFF,
	COMMAND_OPEN,
	COMMAND_STOP,
	COMMAND_SET_LEVEL,
	COMMAND_SET_COLOR,
	COMMAND_SET_LEVEL_AND_COLOR
};

#define CLIMATE_MODE_UNIT 1
#define CLIMATE_PRESET_UNIT 2
#define FAN_PRESET_UNIT 3
#define CLIMATE_FAN_MODE_UNIT 4
#define CLIMATE_SWING_MODE_UNIT 5
#define CLIMATE_ACTION_UNIT 6

#define CLIMATE_TEMP_SETPOINT_UNIT 1
#define CLIMATE_HIGH_TEMP_SETPOINT_UNIT 2
#define CLIMATE_LOW_TEMP_SETPOINT_UNIT 3

// Some devices send booleans as quoted strings ("true"/"false"/"1"/"0").
// jsoncpp's asBool() throws on those, so handle both forms here.
static bool JSonGetBool(const Json::Value& value, const bool bDefaultValue)
{
	if (value.isBool())
		return value.asBool();
	if (value.isNumeric())
		return (value.asDouble() != 0);
	if (value.isString())
	{
		std::string szValue = value.asString();
		stdlower(szValue);
		if ((szValue == "true") || (szValue == "1") || (szValue == "on") || (szValue == "yes"))
			return true;
		if ((szValue == "false") || (szValue == "0") || (szValue == "off") || (szValue == "no"))
			return false;
	}
	return bDefaultValue;
}


MQTTAutoDiscover::MQTTAutoDiscover(const int ID, const std::string& Name, const std::string& IPAddress, const unsigned short usIPPort, const std::string& Username, const std::string& Password,
	const std::string& CAfilenameExtra, const int TLS_Version)
	: MQTT(ID, IPAddress, usIPPort, Username, Password, CAfilenameExtra, TLS_Version, (int)MQTTAutoDiscover::PT_none, std::string("Domoticz-MQTT-AutoDiscover") + GenerateUUID() + std::to_string(ID), true)
{
	std::vector<std::string> strarray;
	StringSplit(CAfilenameExtra, ";", strarray);
	if (!strarray.empty())
	{
		m_CAFilename = strarray[0];

		if (strarray.size() > 3)
		{
			m_TopicDiscoveryPrefix = strarray[3];
		}
		if (strarray.size() > 4)
		{
			m_bEnableNewDevicesByDefault = (strarray[4] != "0");
		}
	}
	if (m_TopicDiscoveryPrefix.empty())
	{
		Log(LOG_ERROR, "Auto Discovery Topic empty!");
	}
}

void MQTTAutoDiscover::on_message(const struct mosquitto_message* message)
{
	std::string topic = message->topic;
	std::lock_guard<std::mutex> lock(m_inc_msg_mutex);
	if (m_incoming_messages.size() > 10000)
	{
		//Prevent flooding
		Log(LOG_ERROR, "MQTT Auto Discover: Incoming message queue full! Dropping message on topic: %s", topic.c_str());
		return;
	}

	std::string qMessage;
	if (message->payload != nullptr && message->payloadlen > 0)
		qMessage = std::string((char*)message->payload, (char*)message->payload + message->payloadlen);

	_tIncommingMsg incmsg;
	incmsg.mid = message->mid;
	incmsg.topic = topic;
	incmsg.payload = qMessage;
	incmsg.qos = message->qos;
	incmsg.retain = message->retain;

	m_incoming_messages.push_back(incmsg);
	m_inc_msg_cv.notify_one();
}

void MQTTAutoDiscover::on_connect(int rc)
{
	/* rc=
	** 0 - success
	** 1 - connection refused(unacceptable protocol version)
	** 2 - connection refused(identifier rejected)
	** 3 - connection refused(broker unavailable)
	*/

	if (rc == 0)
	{
		if (m_IsConnected)
		{
			Log(LOG_STATUS, "Re-connected to: %s:%d", m_szIPAddress.c_str(), m_usIPPort);
		}
		else
		{
			Log(LOG_STATUS, "Connected to: %s:%d", m_szIPAddress.c_str(), m_usIPPort);
			m_IsConnected = true;
			sOnConnected(this);
		}

		if (!m_TopicDiscoveryPrefix.empty())
		{
			SubscribeTopic((m_TopicDiscoveryPrefix + std::string("/#")).c_str());
			//Send online status
			SendMessage(m_TopicDiscoveryPrefix + std::string("/status"), "online");
		}
	}
	else
	{
		Log(LOG_ERROR, "Connection failed!, restarting (rc=%d)", rc);
		m_bDoReconnect = true;
	}
}

void MQTTAutoDiscover::on_going_down()
{
	if (isConnected())
	{
		SendMessageEx(m_TopicDiscoveryPrefix + std::string("/status"), "offline", 0, m_bRetain);
	}
	MQTT::on_going_down();
}

void MQTTAutoDiscover::on_disconnect(int rc)
{
	// Signal the worker thread to clear discovered data safely
	// (clearing here directly would race with Do_Work processing)
	m_bDisconnected = true;
	MQTT::on_disconnect(rc);
}

//Templates that are more than a plain key lookup (filters, expressions, {% ... %} statements) are rendered by JinjaLite.
//CleanValueTemplate keeps the original template behind this prefix.
//If rendering an expression fails, the legacy interpretation of the template is used instead.
static const std::string JINJA_TEMPLATE_PREFIX = std::string("\x01") + "JINJA" + "\x01";

static bool IsJinjaTemplate(const std::string& szTemplate)
{
	return szTemplate.compare(0, JINJA_TEMPLATE_PREFIX.size(), JINJA_TEMPLATE_PREFIX) == 0;
}

static std::string GetJinjaSource(const std::string& szTemplate)
{
	return szTemplate.substr(JINJA_TEMPLATE_PREFIX.size());
}

//A received value equals a configured payload, the words true and false in any case (True from a template, true from JSON)
static bool PayloadMatches(const std::string& szValue, const std::string& szPayload)
{
	if (szValue == szPayload)
		return true;
	return (boost::iequals(szValue, "true") || boost::iequals(szValue, "false")) && boost::iequals(szValue, szPayload);
}

//A template that only looks up a key, like: {{ value_json.a.b }}, {{ value_json['a'][0] }} or {{ value }}
static bool IsPlainKeyTemplate(const std::string& szTemplate)
{
	static const std::regex plainRe(R"(^\s*\{\{\s*(value_json(\s*\.\s*\w+|\s*\[\s*(\d+|'[^'\[\]]*'|"[^"\[\]]*")\s*\])+|value)\s*\}\}\s*$)");
	return std::regex_match(szTemplate, plainRe);
}

void MQTTAutoDiscover::CleanValueTemplate(std::string& szValueTemplate)
{
	if (szValueTemplate.empty() || IsJinjaTemplate(szValueTemplate))
		return;
	if (
		JinjaLite::HasStatements(szValueTemplate)
		|| ((szValueTemplate.find("{{") != std::string::npos) && !IsPlainKeyTemplate(szValueTemplate))
		)
	{
		szValueTemplate = JINJA_TEMPLATE_PREFIX + szValueTemplate;
		return;
	}
	CleanValueTemplateLegacy(szValueTemplate);
}

//The legacy (key lookup) form of a template, also for one that is rendered by JinjaLite
std::string MQTTAutoDiscover::GetLegacyTemplate(const std::string& szTemplate)
{
	if (!IsJinjaTemplate(szTemplate))
		return szTemplate;
	std::string szLegacy = GetJinjaSource(szTemplate);
	CleanValueTemplateLegacy(szLegacy);
	return szLegacy;
}

//A template that can not be rendered stays broken, report it once instead of on every message
static std::mutex g_jinjaFailedMutex;
static std::set<std::string> g_jinjaFailedTemplates;

void MQTTAutoDiscover::LogJinjaFailureOnce(const std::string& szJinjaSource, const std::string& szError)
{
	{
		std::lock_guard<std::mutex> lock(g_jinjaFailedMutex);
		if (g_jinjaFailedTemplates.size() >= 64)
			g_jinjaFailedTemplates.clear();
		if (!g_jinjaFailedTemplates.insert(szJinjaSource).second)
			return;
	}
	Log(LOG_ERROR, "Unable to render template (%s): %.200s", szError.c_str(), szJinjaSource.c_str());
}

//True if the template uses the variable 'value' (and not just 'value_json')
static bool JinjaUsesValueVariable(const std::string& szSource)
{
	size_t pos = 0;
	while ((pos = szSource.find("value", pos)) != std::string::npos)
	{
		pos += 5;
		if (szSource.compare(pos, 5, "_json") != 0)
			return true;
	}
	return false;
}

//Renders a state template (see CleanValueTemplate) with value_json set to the received payload
bool MQTTAutoDiscover::RenderStateTemplate(const std::string& szJinjaTemplate, const Json::Value& root, std::string& szResult)
{
	if (!IsJinjaTemplate(szJinjaTemplate))
		return false;
	const std::string szSource = GetJinjaSource(szJinjaTemplate);
	JinjaLite::VariableRefs vars;
	vars["value_json"] = &root;
	Json::Value value;
	if (JinjaUsesValueVariable(szSource))
	{
		value = root.isString() ? root : Json::Value(JSonToRawString(root));
		vars["value"] = &value;
	}
	std::string szError;
	if (!JinjaLite::Render(szSource, vars, szResult, &szError))
	{
		//an expression falls back to its key lookup (see GetValueFromTemplate), only report templates with statements
		if (JinjaLite::HasStatements(szSource))
			LogJinjaFailureOnce(szSource, szError);
		szResult.clear();
		return false;
	}
	stdstring_trim(szResult);
	//A boolean renders as True/False (as in Home Assistant), the key lookup and the payload_on/payload_off
	//of a JSON discovery config give true/false, like: {% if "occupancy" in value_json %}{{ value_json["occupancy"] }}{% endif %}
	if (szResult == "True")
		szResult = "true";
	else if (szResult == "False")
		szResult = "false";
	return true;
}

//Renders a command template (see CleanValueTemplate) with value set to the value to send
//(and optionally the same value under a second name, like 'position')
bool MQTTAutoDiscover::RenderCommandTemplate(const std::string& szJinjaTemplate, const std::string& szValue, std::string& szPayload, const char* szAltName, const bool bNumericValue)
{
	if (!IsJinjaTemplate(szJinjaTemplate))
		return false;
	const std::string szSource = GetJinjaSource(szJinjaTemplate);
	if (szSource.find("value_json") != std::string::npos)
		return false; //a state template, it has no meaning as a command
	//a named value (like 'position') and a setpoint are numbers, as in Home Assistant
	Json::Value value(szValue);
	if (bNumericValue && is_number(szValue))
		value = Json::Value(atof(szValue.c_str()));
	else if ((szAltName != nullptr) && is_number(szValue))
		value = Json::Value(atoi(szValue.c_str()));
	JinjaLite::VariableRefs vars;
	vars["value"] = &value;
	if (szAltName != nullptr)
		vars[szAltName] = &value;
	std::string szError;
	if (!JinjaLite::Render(szSource, vars, szPayload, &szError))
	{
		LogJinjaFailureOnce(szSource, szError);
		szPayload.clear();
		return false;
	}
	stdstring_trim(szPayload);
	return !szPayload.empty();
}

void MQTTAutoDiscover::CleanValueTemplateLegacy(std::string& szValueTemplate)
{
	if (szValueTemplate.empty())
		return;
	stdreplace(szValueTemplate, "{", "");
	stdreplace(szValueTemplate, "}", "");
	stdreplace(szValueTemplate, "'", "");
	stdreplace(szValueTemplate, "\"", "");

	//Keep a trailing scale, like: value_json.humidity / 100, value_json.x | float * 1000
	//Canonical result: "value_json.x / 100", evaluated by GetValueFromTemplate
	{
		static const std::regex scaleRe(R"(^\s*(value_json[^\s|*/+]*)\s*(?:\|\s*(?:float|int)(?:\([^)]*\))?\s*)?([*/+-])\s*(-?\d+(?:\.\d+)?)\s*$)");
		std::smatch m;
		if (std::regex_match(szValueTemplate, m, scaleRe))
		{
			szValueTemplate = m[1].str() + " " + m[2].str() + " " + m[3].str();
			return;
		}
	}

	szValueTemplate = szValueTemplate.substr(0, szValueTemplate.find("|"));
	szValueTemplate = szValueTemplate.substr(0, szValueTemplate.find(".split("));

	if (
		(szValueTemplate.find("% if value_json.") == 0)
		|| (szValueTemplate.find("%if value_json.") == 0)
		|| (szValueTemplate.find("% if value_json[") == 0)
		|| (szValueTemplate.find("%if value_json[") == 0)
		)
	{
		szValueTemplate = szValueTemplate.substr(szValueTemplate.find("value_json"));
		szValueTemplate = szValueTemplate.substr(0, szValueTemplate.find(" "));
	}
	else if (
		(szValueTemplate.find(" in [") != std::string::npos)
		&& (szValueTemplate.find(" else ") != std::string::npos)
		)
	{
		//Inline membership conditional, like: value_json[fan_mode] if value_json[fan_mode] in [auto] else None
		//Keep it intact, GetValueFromTemplate knows how to evaluate this
	}
	else
	{
		//still needed?
		szValueTemplate = szValueTemplate.substr(0, szValueTemplate.find("if value_json."));
		szValueTemplate = szValueTemplate.substr(0, szValueTemplate.find("if value_json["));
	}

	stdstring_trim(szValueTemplate);

	//Strip if/endif mombojumbo (until we are going to support it)
	if (szValueTemplate.find("endif") != std::string::npos)
	{
		size_t pos = szValueTemplate.find("value_json.");
		if (pos == std::string::npos)
		{
			pos = szValueTemplate.find("value_json[");
		}
		if (pos != std::string::npos)
		{
			szValueTemplate = szValueTemplate.substr(pos);
			pos = szValueTemplate.find(' ');
			if (pos == std::string::npos)
				pos = szValueTemplate.find("==");
			if (pos != std::string::npos)
			{
				szValueTemplate = szValueTemplate.substr(0, pos);
				stdstring_trim(szValueTemplate);
			}
		}
	}
	else if (szValueTemplate.find("(") == 0)
	{
		//strip calculations (until we are going to support it)
		szValueTemplate = szValueTemplate.substr(1);
		szValueTemplate = szValueTemplate.substr(0, szValueTemplate.find("/"));
		szValueTemplate = szValueTemplate.substr(0, szValueTemplate.find("+"));
		szValueTemplate = szValueTemplate.substr(0, szValueTemplate.find("-"));
		stdstring_trim(szValueTemplate);
	}
}

std::string MQTTAutoDiscover::GetValueTemplateKey(const std::string& szTemplate)
{
	std::string szValueTemplate = GetLegacyTemplate(szTemplate);
	std::string szKey = szValueTemplate;
	std::vector<std::string> strarray;

	if (szValueTemplate.find("value_json.") != std::string::npos)
	{
		StringSplit(szValueTemplate, ".", strarray);
		if (strarray.size() == 2)
		{
			szKey = strarray[1];
		}
	}
	else
	{
		StringSplit(szValueTemplate, ":", strarray);
		if (strarray.size() == 2)
		{
			szKey = strarray[0];
			stdreplace(szKey, "\"", "");
		}
	}
	stdstring_trim(szKey);
	return szKey;
}

//returns empty if value is not found
std::string MQTTAutoDiscover::GetValueFromTemplate(const Json::Value& rootIn, const std::string& szTemplateIn, bool& isNull)
{
	std::string szKey;
	std::vector<std::string> strarray;

	isNull = false;

	if (IsJinjaTemplate(szTemplateIn))
	{
		std::string szResult;
		if (!RenderStateTemplate(szTemplateIn, rootIn, szResult))
		{
			//An expression that can not be rendered falls back to the key lookup it contains,
			//a template with statements has no meaningful legacy interpretation and means no value
			if (!JinjaLite::HasStatements(GetJinjaSource(szTemplateIn)))
				return GetValueFromTemplate(rootIn, GetLegacyTemplate(szTemplateIn), isNull);
			isNull = true;
			return "";
		}
		if (szResult == "None")
			szResult.clear();
		isNull = szResult.empty();
		return szResult;
	}

	//The legacy interpretation walks into a copy of the payload
	Json::Value root(rootIn);
	std::string szValueTemplate(szTemplateIn);

	try
	{
		size_t pos;

		//Trailing scale, like: value_json.humidity / 100 (see CleanValueTemplate)
		{
			static const std::regex scaleRe(R"(^(value_json\S*) ([*/+-]) (-?\d+(?:\.\d+)?)$)");
			std::smatch m;
			if (std::regex_match(szValueTemplate, m, scaleRe))
			{
				std::string szBase = GetValueFromTemplate(root, m[1].str(), isNull);
				if (szBase.empty() || !is_number(szBase))
					return szBase;
				double val = atof(szBase.c_str());
				double operand = atof(m[3].str().c_str());
				switch (m[2].str()[0])
				{
				case '*': val *= operand; break;
				case '/': if (operand == 0) return ""; val /= operand; break;
				case '+': val += operand; break;
				case '-': val -= operand; break;
				}
				return std_format("%.12g", val);
			}
		}

		//Inline membership conditional, like: value_json[fan_mode] if value_json[fan_mode] in [auto] else None
		pos = szValueTemplate.find(" if ");
		if (pos != std::string::npos)
		{
			std::string szCondition = szValueTemplate.substr(pos + 4);
			std::string szElse;

			size_t elsePos = szCondition.find(" else ");
			if (elsePos != std::string::npos)
			{
				szElse = szCondition.substr(elsePos + 6);
				szCondition = szCondition.substr(0, elsePos);
				stdstring_trim(szElse);
			}
			size_t inPos = szCondition.find(" in [");
			if (inPos != std::string::npos)
			{
				std::string szAllowed = szCondition.substr(inPos + 5);
				szAllowed = szAllowed.substr(0, szAllowed.find(']'));
				szCondition = szCondition.substr(0, inPos);
				stdstring_trim(szCondition);

				std::string szActual = GetValueFromTemplate(root, szCondition, isNull);

				bool bIsAllowed = false;
				std::vector<std::string> allowed;
				StringSplit(szAllowed, ",", allowed);
				for (auto itt : allowed)
				{
					stdstring_trim(itt);
					if (itt == szActual)
					{
						bIsAllowed = true;
						break;
					}
				}
				if (!bIsAllowed)
				{
					if (szElse.empty() || szElse == "None")
					{
						isNull = true; //there is no value, this is not an error
						return "";
					}
					return szElse;
				}
				szValueTemplate = szValueTemplate.substr(0, pos);
				stdstring_trim(szValueTemplate);
			}
		}

		std::map<std::string, std::string> value_options_;
		pos = szValueTemplate.find("[value_json");
		if (pos != std::string::npos)
		{
			std::string szOptions = szValueTemplate.substr(0, pos);
			szValueTemplate = szValueTemplate.substr(pos + 1);
			stdreplace(szValueTemplate, "]", "");
			StringSplit(szOptions, ",", strarray);
			for (const auto itt : strarray)
			{
				std::vector<std::string> strarray2;
				StringSplit(itt, ":", strarray2);
				if (strarray2.size() == 2)
				{
					stdstring_trim(strarray2[0]);
					stdstring_trim(strarray2[1]);
					value_options_[strarray2[0]] = strarray2[1];
				}
			}
		}
		pos = szValueTemplate.find("value_json.");
		if (pos != std::string::npos)
		{
			std::string tstring = szValueTemplate.substr(pos + std::string("value_json.").size());
			StringSplit(tstring, ".", strarray);
			for (const auto itt : strarray)
			{
				szKey = itt;

				if (szKey.find('[') == std::string::npos)
				{
					if (!root.isObject())
						return ""; //we can only look up keys in an object
					if (!root.isMember(szKey))
					{
						return ""; //key not found!
					}
					if (root[szKey].isNull())
					{
						isNull = true;
						return ""; //key not found!
					}
					root = root[szKey];
				}
				else
				{
					//we have an array, so we need to get the index
					if (szKey.find(']') == std::string::npos)
						return ""; //no index?

					std::string szIndex = szKey.substr(szKey.find('[') + 1);
					szIndex = szIndex.substr(0, szIndex.find(']'));
					if (szIndex.size() == 0)
						return ""; //no index?

					szKey = szKey.substr(0, szKey.find('['));
					int iIndex = std::stoi(szIndex);
					if (!(root.isObject() || root.isArray()))
						return ""; //we can only look up keys in an object/array
					if (root[szKey].empty())
						return ""; //key not found!

					bool bIsNumber = is_number(szIndex);

					if (
						(root[szKey].isArray())
						&& (bIsNumber)
						)
					{
						if (static_cast<int>(root[szKey].size()) <= iIndex)
							return ""; //index out of range!
						root = root[szKey][iIndex];
					}
					else
					{
						//Not an array, we need a field value
						root = root[szKey];
						if (!root.isObject())
							return ""; //we can only look up keys in an object
						if (!root.isMember(szIndex))
						{
							return ""; //key not found!
						}
						if (root[szIndex].isNull())
						{
							isNull = true;
							return ""; //key not found!
						}
						root = root[szIndex];
					}
				}
			}
			if (root.isObject() || root.isArray())
				return "";
			std::string retVal;
			if (root.isDouble())
			{
				//until we have c++20 where we can use std::format
#ifndef FLT_DECIMAL_DIG
#define FLT_DECIMAL_DIG 9
#endif
				retVal = std_format("%.*g", FLT_DECIMAL_DIG, root.asDouble());
			}
			else
				retVal = root.asString();
			if (value_options_.find(retVal) != value_options_.end())
			{
				retVal = value_options_[retVal];
			}
			return retVal;
		}
		else if (szValueTemplate.find("value_json[") != std::string::npos)
		{
			//could be one or multiple object and have a possible key at the end
			//value_json["key1"]["key2"]{.value}
			std::string tstring = szValueTemplate.substr(std::string("value_json").size());
			std::string suffix;
			StringSplit(tstring, ".", strarray);
			if (strarray.size() == 2)
			{
				tstring = strarray[0];
				suffix = strarray[1];
			}
			StringSplit(tstring, "]", strarray);
			for (const auto itt : strarray)
			{
				szKey = itt;
				stdreplace(szKey, "[", "");
				stdreplace(szKey, "]", "");
				if (
					(is_number(szKey)
						&& (root.isArray()))
					)
				{
					int iNumber = std::stoi(szKey);
					size_t object_size = root.size();
					if (iNumber < (int)object_size)
					{
						root = root[iNumber];
					}
					else
					{
						Log(LOG_ERROR, "Exception (GetValueFromTemplate): Array out of bound! (Template: %s)", szValueTemplate.c_str());
					}
				}
				else
				{
					if (!root.isObject())
						return ""; //we can only look up keys in an object
					if (!root.isMember(szKey))
					{
						return ""; //key not found!
					}
					if (root[szKey].isNull())
					{
						isNull = true;
						return ""; //key not found!
					}
					root = root[szKey];
				}
			}
			if (suffix.empty())
			{
				if (root.isObject() || root.isArray())
					return ""; //we don't support arrays as return value, probably a configuration issue
				std::string retVal = root.asString();
				//a lookup table in front, like: {'off':0, 'low':1}[value_json["fan_mode"]]
				if (value_options_.find(retVal) != value_options_.end())
					retVal = value_options_[retVal];
				return retVal;
			}
			else
			{
				if (!root.isObject())
					return ""; //we can only look up keys in an object
				if (root[suffix].empty())
					return ""; //not found
				if (root[suffix].isObject() || root[suffix].isArray())
					return ""; //we don't support arrays as return value, probably a configuration issue
				return root[suffix].asString();
			}
			return "";
		}
		else
		{
			StringSplit(szValueTemplate, ":", strarray);
			if (strarray.size() == 2)
			{
				szKey = strarray[0];
				stdreplace(szKey, "\"", "");
			}
			else
				szKey = szValueTemplate;
		}
		stdstring_trim(szKey);
		if (!root.isObject())
			return ""; //we can only look up keys in an object
		if (!root[szKey].empty())
		{
			if (root[szKey].isObject() || root[szKey].isArray())
				return ""; //we don't support arrays as return value, probably a configuration issue
			return root[szKey].asString();
		}
	}
	catch (const std::exception& e)
	{
		Log(LOG_ERROR, "Exception (GetValueFromTemplate): %s! (Template: %s)", e.what(), szValueTemplate.c_str());
	}
	return "";
}

//Returns true if value is set in JSon object
bool MQTTAutoDiscover::SetValueWithTemplate(Json::Value& root, std::string szValueTemplate, std::string szValue)
{
	if (IsJinjaTemplate(szValueTemplate))
	{
		if (JinjaLite::HasStatements(GetJinjaSource(szValueTemplate)))
			return false; //a template with statements is rendered with RenderCommandTemplate, a guess would send a wrong payload
		szValueTemplate = GetLegacyTemplate(szValueTemplate);
	}
	try
	{
		size_t pos;
		std::vector<std::string> strarray;

		std::map<std::string, std::string> value_options_;
		pos = szValueTemplate.find("[value_json");
		if (pos != std::string::npos)
		{
			std::string szOptions = szValueTemplate.substr(0, pos);
			szValueTemplate = szValueTemplate.substr(pos + 1);
			stdreplace(szValueTemplate, "]", "");
			StringSplit(szOptions, ",", strarray);
			for (const auto itt : strarray)
			{
				std::vector<std::string> strarray2;
				StringSplit(itt, ":", strarray2);
				if (strarray2.size() == 2)
				{
					stdstring_trim(strarray2[0]);
					stdstring_trim(strarray2[1]);
					value_options_[strarray2[1]] = strarray2[0];
				}
			}
		}

		pos = szValueTemplate.find("value_json.");
		if (pos != std::string::npos)
		{
			std::string tstring = szValueTemplate.substr(pos + std::string("value_json.").size());
			StringSplit(tstring, ".", strarray);
			if (strarray.size() != 1)
				return false; //only support 1 depth for now
			std::string szKey = strarray[0];
			if (value_options_.find(szValue) != value_options_.end())
			{
				szValue = value_options_[szValue];
			}
			if (is_number(szValue))
				root[szKey] = atoi(szValue.c_str());
			else
				root[szKey] = szValue;
			return true;
		}

		//Bracket notation, like: value_json["key"] (cleaned: value_json[key]), used by Zigbee2MQTT 2.x
		pos = szValueTemplate.find("value_json[");
		if (pos != std::string::npos)
		{
			std::string szKey = szValueTemplate.substr(pos + std::string("value_json[").size());
			szKey = szKey.substr(0, szKey.find(']'));
			stdstring_trim(szKey);
			if (szKey.empty())
				return false;
			if (value_options_.find(szValue) != value_options_.end())
				szValue = value_options_[szValue];
			if (is_number(szValue))
				root[szKey] = atoi(szValue.c_str());
			else
				root[szKey] = szValue;
			return true;
		}
	}
	catch (const std::exception& e)
	{
		Log(LOG_ERROR, "Exception (SetValueWithTemplate): %s! (Template: %s)", e.what(), szValueTemplate.c_str());
	}
	return false;
}

/*
Some nodes seem to announce the mode/temperature command topics wrong
They include the value template name field

For example:

  "mode_command_topic": "zigbee2mqtt/My-ThermControl1/set/system_mode",
  "mode_state_template": "{{ value_json.system_mode }}",

or:

  "temperature_command_topic": "zigbee2mqtt/My-ThermControl1/set/current_heating_setpoint",
  "temperature_command_template": "{{ value_json.current_heating_setpoint }}",

This function checks this the command_topic ends with /{template name field}
and if found removes this from the command topic

The result will be:
  "mode_command_topic": "zigbee2mqtt/My-ThermControl1/set",
  "temperature_command_topic": "zigbee2mqtt/My-ThermControl1/set",
*/
void MQTTAutoDiscover::FixCommandTopic(std::string& command_topic, std::string& command_template)
{
	//Rendered templates are reduced to the field they use
	std::string szTemplate = GetLegacyTemplate(command_template);
	size_t pos = szTemplate.find("value_json.");
	std::string value_json;
	if (pos != std::string::npos)
	{
		value_json = szTemplate.substr(pos + std::string("value_json.").size());
		stdreplace(value_json, "]", "");
	}
	else
	{
		//Bracket notation, like: value_json[key]
		pos = szTemplate.find("value_json[");
		if (pos == std::string::npos)
			return; //no fixing needed
		value_json = szTemplate.substr(pos + std::string("value_json[").size());
		value_json = value_json.substr(0, value_json.find(']'));
	}
	if (value_json.empty())
		return;

	std::string svalue = "/" + value_json;

	pos = command_topic.rfind(svalue);
	if (pos != (command_topic.size() - svalue.size()))
		return; //no fixing needed

	command_topic = command_topic.substr(0, pos);
}

// Function to parse and process the template string
bool MQTTAutoDiscover::parseMapTemplate(const std::string& templateStr, std::vector<std::tuple<std::string, std::string>>& valuesMap, std::string& szKey)
{
	// Define a regex pattern to match a "{% set <name> = {...} %}" dictionary assignment, name is not fixed
	std::regex dictPattern(R"(\{\%\s*set\s+([A-Za-z_]\w*)\s*=\s*\{(.*?)\}\s*%\})");
	std::smatch matches;

	valuesMap.clear();

	std::string dictString;
	std::string dictName;
	bool bHaveNamedDict = std::regex_search(templateStr, matches, dictPattern);
	if (bHaveNamedDict) {
		dictName = matches[1].str();
		dictString = matches[2].str();
	}
	else {
		std::vector<std::string> strarray;
		StringSplit(templateStr, "[value_json.", strarray);
		if (strarray.size() != 2)
		{
			szKey.clear();
			return false;
		}

		std::string tstring = strarray[0];
		tstring.erase(0, tstring.find_first_not_of(" {}"));
		tstring.erase(tstring.find_last_not_of(" {}") + 1);
		if (tstring.empty())
		{
			szKey.clear();
			return false;
		}
		dictString = tstring;
		tstring = strarray[1];
		if (tstring.find(']') == std::string::npos)
		{
			szKey.clear();
			return false;
		}
		tstring = tstring.substr(0, tstring.find(']'));
		if (tstring.empty())
		{
			szKey.clear();
			return false;
		}
		szKey = "value_json." + tstring;
	}


	// Define a regex pattern to match key-value pairs in the dictionary string
	std::regex kvPattern(R"(('[^']*'|\"[^\"]*\"|[^,:]+):('[^']*'|\"[^\"]*\"|[^,]*))");

	auto dictBegin = dictString.cbegin(); // Use cbegin() for const_iterator
	auto dictEnd = dictString.cend();    // Use cend() for const_iterator

	while (std::regex_search(dictBegin, dictEnd, matches, kvPattern)) {
		std::string key = matches[1].str();
		std::string value = matches[2].str();

		// Remove surrounding spaces/quotes if present
		key.erase(0, key.find_first_not_of(" \t\r\n'\""));
		key.erase(key.find_last_not_of(" \t\r\n'\"") + 1);
		value.erase(0, value.find_first_not_of(" \t\r\n'\""));
		value.erase(value.find_last_not_of(" \t\r\n'\"") + 1);

		valuesMap.push_back(std::make_tuple(key, value));
		dictBegin = matches.suffix().first;
	}

	if (!szKey.empty())
		return true;

	// Extract the placeholder in the template string, using the captured dictionary name (default to "values" for backward compatibility)
	std::string szDictName = bHaveNamedDict ? dictName : "values";
	std::regex placeholderPattern("\\{\\{.*?" + szDictName + "\\[(.*?)\\].*?\\}\\}");
	if (!std::regex_search(templateStr, matches, placeholderPattern)) {
		szKey.clear();
		return false;
	}

	std::string szIndex = matches[1].str();
	szIndex.erase(0, szIndex.find_first_not_of(" \t\r\n'\""));
	szIndex.erase(szIndex.find_last_not_of(" \t\r\n'\"") + 1);

	if (szIndex.find("value_json.") != std::string::npos)
	{
		szKey = szIndex;
		return true;
	}

	// The placeholder index is not a direct value_json reference, it could be an alias
	// defined earlier in the template, for example: {% set stringifiedValue = value_json.mode | string %}
	std::regex identifierPattern(R"(^[A-Za-z_]\w*$)");
	if (std::regex_match(szIndex, identifierPattern))
	{
		std::regex aliasPattern("\\{\\%\\s*set\\s+" + szIndex + "\\s*=\\s*(.*?)\\s*%\\}");
		std::smatch aliasMatches;
		if (std::regex_search(templateStr, aliasMatches, aliasPattern))
		{
			std::string szExpr = aliasMatches[1].str();
			szExpr = szExpr.substr(0, szExpr.find('|'));
			stdstring_trim(szExpr);
			if (szExpr.find("value_json.") != std::string::npos)
			{
				szKey = szExpr;
				return true;
			}
		}
	}

	szKey.clear();
	return false;
}

void MQTTAutoDiscover::on_auto_discovery_message(const struct mosquitto_message* message)
{
	std::string topic = message->topic;

	std::string org_topic(topic);
	std::string qMessage = std::string((char*)message->payload, (char*)message->payload + message->payloadlen);

	Json::Value root;
	std::string node_id;
	std::string object_id;
	std::string action;
	std::string component;
	bool ret;

	if (qMessage.empty())
		return;

	if (topic == m_TopicDiscoveryPrefix)
		return; //direct payload in discovery topic not allowed

	topic = topic.substr(m_TopicDiscoveryPrefix.size() + 1);

	//<discovery_prefix>/<component>/[<node_id>/]<object_id>/config

	std::vector<std::string> strarray;
	StringSplit(topic, "/", strarray);
	if (strarray.size() < 3)
	{
		if (topic == "status")
			return;
		//not for us
		goto disovery_invaliddata;
	}

	component = strarray[0];

	if (allowed_components.find(component) == allowed_components.end())
	{
		//not for us
		return;
	}

	//topic format: <discovery_prefix>/<component>/[<node_id>/]<object_id>/<action>
	if (!((strarray.size() == 3) || (strarray.size() == 4) || (strarray.size() == 5) || (strarray.size() == 6)))
		goto disovery_invaliddata;

	ret = ParseJSon(qMessage, root);
	if ((!ret) || (!root.isObject()))
	{
		if (topic == "status")
			return;
		goto disovery_invaliddata;
	}

	if (strarray.size() == 3)
	{
		object_id = strarray[1];
		action = strarray[2];
	}
	else if (strarray.size() == 4)
	{
		node_id = strarray[1];
		object_id = strarray[2];
		action = strarray[3];
	}
	else if (strarray.size() == 5)
	{
		node_id = strarray[1] + "_" + strarray[2];
		object_id = strarray[3];
		action = strarray[4];
	}
	else if (strarray.size() == 6)
	{
		node_id = strarray[1] + "_" + strarray[2];
		object_id = strarray[3];
		action = strarray[5];
	}

	//skip some non-needed types, they will be transmitted in the state topic anyways (for 90%) or not necessary
	if (
		(object_id == "update_available")
		|| (object_id == "power_on_behavior")
		|| (object_id == "power_outage_memory")
		|| (object_id == "update_state")
		|| (object_id == "over-load_status")
		|| (object_id == "linkquality")
		|| (object_id == "last_seen")
		|| (object_id == "sensitivity")
		|| (object_id == "color_temp_startup")
		|| (object_id == "requested_brightness_level")
		|| (object_id == "requested_brightness_percent")
		|| (object_id == "over-load_status")
		|| (object_id == "hardware_status")
		|| (object_id.find("_address") != std::string::npos)
		|| (object_id.find("_ssid") != std::string::npos)
		|| (object_id.find("_signal_sensor") != std::string::npos)
		|| (object_id == "connection_state")
		|| (object_id == "log_level")
		|| (object_id == "restart")
		)
	{
		return;
	}

	if (component == "sensor")
	{
		if (
			(std_ends_with(object_id, "_min"))
			|| (std_ends_with(object_id, "_max"))
			|| (object_id.find("min_") == 0)
			|| (object_id.find("max_") == 0)
			|| (object_id.find("_sensitivity") != std::string::npos)
			|| (object_id.find("_alarm") != std::string::npos)
			|| (object_id.find("_calibration") != std::string::npos)
			)
		{
			return;
		}
	}

	if (action != "config")
	{
		if (action == "state")
		{
			//0/1 (or online/offline)
			return;
		}
		Log(LOG_ERROR, "MQTT_Discovery: Something other then 'config' received on discovery topic! (%s/%s)!", topic.c_str(), qMessage.c_str());

		if (action == "switch")
		{
			// seen with ESP-EASY
			// ON/OFF
			return;
		}

		goto disovery_invaliddata; // could be 'state' with a value 0/1 or switch, but it's not following protocol!
	}

	try
	{
		std::string sensor_unique_id;

		if (!root["unique_id"].empty())
			sensor_unique_id = root["unique_id"].asString();
		else if (!root["uniq_id"].empty())
			sensor_unique_id = root["uniq_id"].asString();

		std::string device_identifiers;

		if (!root["device"].empty())
		{
			if (!root["device"]["identifiers"].empty())
			{
				if (root["device"]["identifiers"].isArray())
					device_identifiers = root["device"]["identifiers"][0].asString();
				else
					device_identifiers = root["device"]["identifiers"].asString();
			}
		}
		else if (!root["dev"].empty())
		{
			if (!root["dev"]["ids"].empty())
			{
				if (root["dev"]["ids"].isArray())
					device_identifiers = root["dev"]["ids"][0].asString();
				else
					device_identifiers = root["dev"]["ids"].asString();
			}
		}
		else
		{
			//It's optional, but good to supply one
		}

		if (sensor_unique_id.empty())
		{
			if (!device_identifiers.empty())
			{
				sensor_unique_id = device_identifiers + "_" + object_id;
			}
			else
			{
				//It's optional, but good to have one
				sensor_unique_id = GenerateUUID();
			}
		}

		if (device_identifiers.empty())
		{
			// we need a deviceID, let's use the sensors unique id
			device_identifiers = sensor_unique_id;
		}

		//device
		if (m_discovered_devices.find(device_identifiers) == m_discovered_devices.end())
		{
			//new device
			_tMQTTADevice tmpDevice;
			tmpDevice.identifiers = device_identifiers;
			m_discovered_devices[device_identifiers] = tmpDevice;
		}
		_tMQTTADevice* pDevice = &m_discovered_devices[device_identifiers];

		pDevice->identifiers = device_identifiers;

		// This is the name of the *device* to which this sensor happens to be attached
		std::string dev_name("");
		if (!root["device"]["name"].empty())
		{
			dev_name = root["device"]["name"].asString();
		}
		else if (!root["dev"]["name"].empty())
		{
			dev_name = root["dev"]["name"].asString();
		}

		// Construct the Domoticz sensor name from the JSON device and entity names.
		std::string sensor_name = root["name"].asString();
		if (!dev_name.empty())
		{
			// We have a device name. If the sensor's own name is empty, looks like
			// a hex string, or matches the device name, then just use the device name.
			if (sensor_name.empty() || sensor_name.find("0x") != std::string::npos || sensor_name == dev_name) {
				sensor_name = dev_name;
			} else {
				// The sensor name looks good, so use "device (sensor name)".
				sensor_name = dev_name + " (" + sensor_name + ")";
			}
                }
		else
		{
			// We didn't have a device name. Try the sensor name. And if even *that*
			// doesn't exist, fall back to the unique_id as the last resort.
			if (sensor_name.empty()) {
				sensor_name = sensor_unique_id;
			}
		}


		// This is the name we store in the pDevice structure for the *device*, not
		// just this sensor. The same device information can be sent in the JSON of
		// multiple sensors, and the pDevice we store should only contain information
		// about the device itself, nothing from any of the sensors that reference it.
		if (pDevice->name.empty())
		{
			if (dev_name.empty())
				pDevice->name = pDevice->identifiers;
			else
				pDevice->name = dev_name;
		}

		if (!root["device"]["sw_version"].empty())
			pDevice->sw_version = root["device"]["sw_version"].asString();
		else if (!root["dev"]["sw"].empty())
			pDevice->sw_version = root["dev"]["sw"].asString();
		if (!root["device"]["model"].empty())
			pDevice->model = root["device"]["model"].asString();
		else if (!root["dev"]["mdl"].empty())
			pDevice->model = root["dev"]["mdl"].asString();
		if (!root["device"]["manufacturer"].empty())
			pDevice->manufacturer = root["device"]["manufacturer"].asString();
		else if (!root["dev"]["mf"].empty())
			pDevice->manufacturer = root["dev"]["mf"].asString();

		for (const auto ittMember : root["device"].getMemberNames())
		{
			if (!root["device"][ittMember].empty())
			{
				if (root["device"][ittMember].isString())
					pDevice->keys[ittMember] = root["device"][ittMember].asString();
			}
		}
		for (const auto ittMember : root["dev"].getMemberNames())
		{
			if (!root["dev"][ittMember].empty())
			{
				if (root["dev"][ittMember].isString())
					pDevice->keys[ittMember] = root["dev"][ittMember].asString();
			}
		}


		//sensor
		/* skip this test to allow for device updates while running
		if (m_discovered_sensors.find(sensor_unique_id) != m_discovered_sensors.end())
		{
			//Already received
			return;
		}
		*/

		//Check if we have a base_topic and if so, adjust all payloads
		if (!root["~"].empty())
		{
			std::string base_topic = root["~"].asString();

			for (auto ittPayload : root)
			{
				for (const auto ittMember : root.getMemberNames())
				{
					std::string szKey = ittMember;
					if (szKey == "~")
						continue;
					if (!root[ittMember].empty())
					{
						if (root[ittMember].isString())
						{
							std::string szValue = root[ittMember].asString();
							if (szValue.empty())
								continue;
							if (
								(szValue.find('~') == 0)
								|| (szValue.find('~') == szValue.size() - 1)
								)
							{
								stdreplace(szValue, "~", base_topic);
								root[ittMember] = szValue;
							}
						}
					}
				}
			}
		}

		_tMQTTASensor tmpSensor;
		m_discovered_sensors[sensor_unique_id] = tmpSensor;
		_tMQTTASensor* pSensor = &m_discovered_sensors[sensor_unique_id];
		pSensor->unique_id = sensor_unique_id;
		pSensor->object_id = object_id;
		pSensor->config = qMessage;
		pSensor->component_type = component;
		pSensor->device_identifiers = device_identifiers;
		pSensor->name = sensor_name;

		if (!root["enabled_by_default"].empty())
			pSensor->bEnabled_by_default = JSonGetBool(root["enabled_by_default"], true);

		if (!root["force_update"].empty())
			pSensor->bForce_update = JSonGetBool(root["force_update"], false);
		else if (!root["frc_upd"].empty())
			pSensor->bForce_update = JSonGetBool(root["frc_upd"], false);

		if (!root["availability_topic"].empty())
			pSensor->availability_topic = root["availability_topic"].asString();
		else if (!root["avty_t"].empty())
			pSensor->availability_topic = root["avty_t"].asString();
		else
		{
			Json::Value rootAvailability;
			if (!root["availability"].empty())
				rootAvailability = root["availability"];
			else if (!root["avty"].empty())
				rootAvailability = root["avty"];

			if (rootAvailability.isArray())
			{
				for (auto& ittAvail : rootAvailability)
				{
					if (!ittAvail["topic"].empty())
						pSensor->availability_topic = ittAvail["topic"].asString();
					if (!ittAvail["payload_available"].empty())
						pSensor->payload_available = ittAvail["payload_available"].asString();
					if (!ittAvail["payload_not_available"].empty())
						pSensor->payload_not_available = ittAvail["payload_not_available"].asString();
				}
			}
			else
			{
				if (!rootAvailability["topic"].empty())
					pSensor->availability_topic = rootAvailability["topic"].asString();
				if (!rootAvailability["payload_available"].empty())
					pSensor->payload_available = rootAvailability["payload_available"].asString();
				if (!rootAvailability["payload_not_available"].empty())
					pSensor->payload_not_available = rootAvailability["payload_not_available"].asString();
			}
		}

		if (!root["schema"].empty())
			pSensor->schema = root["schema"].asString();

		if (!root["state_topic"].empty())
			pSensor->state_topic = root["state_topic"].asString();
		else if (!root["stat_t"].empty())
			pSensor->state_topic = root["stat_t"].asString();
		else if (!root["json_attributes_topic"].empty())
			pSensor->state_topic = root["json_attributes_topic"].asString();
		else if (!root["topic"].empty())
			pSensor->state_topic = root["topic"].asString();
		if (!root["state_on"].empty())
			pSensor->state_on = root["state_on"].asString();
		else if (!root["stat_on"].empty())
			pSensor->state_on = root["stat_on"].asString();
		if (!root["state_off"].empty())
			pSensor->state_off = root["state_off"].asString();
		else if (!root["stat_off"].empty())
			pSensor->state_off = root["stat_off"].asString();

		if (!root["command_topic"].empty())
			pSensor->command_topic = root["command_topic"].asString();
		else if (!root["cmd_t"].empty())
			pSensor->command_topic = root["cmd_t"].asString();

		if (!root["command_template"].empty())
			pSensor->command_template = root["command_template"].asString();


		if (!root["position_topic"].empty())
			pSensor->position_topic = root["position_topic"].asString();
		if (!root["pos_t"].empty())
			pSensor->position_topic = root["pos_t"].asString();
		if (!root["position_template"].empty())
			pSensor->position_template = root["position_template"].asString();
		if (!root["pos_tpl"].empty())
			pSensor->position_template = root["pos_tpl"].asString();
		CleanValueTemplate(pSensor->position_template);

		if (!root["set_position_topic"].empty())
			pSensor->set_position_topic = root["set_position_topic"].asString();
		else if (!root["set_pos_t"].empty())
			pSensor->set_position_topic = root["set_pos_t"].asString();
		if (!root["set_position_template"].empty())
			pSensor->set_position_template = root["set_position_template"].asString();
		if (!root["set_pos_tpl"].empty())
			pSensor->set_position_template = root["set_pos_tpl"].asString();
		CleanValueTemplate(pSensor->set_position_template);

		if (!root["brightness_command_topic"].empty())
			pSensor->brightness_command_topic = root["brightness_command_topic"].asString();
		else if (!root["bri_cmd_t"].empty())
			pSensor->brightness_command_topic = root["bri_cmd_t"].asString();
		if (!root["brightness_state_topic"].empty())
			pSensor->brightness_state_topic = root["brightness_state_topic"].asString();
		else if (!root["bri_stat_t"].empty())
			pSensor->brightness_state_topic = root["bri_stat_t"].asString();
		if (!root["brightness_scale"].empty())
		{
			pSensor->brightness_scale = static_cast<float>(atof(root["brightness_scale"].asString().c_str()));
			pSensor->bHave_brightness_scale = true;
		}
		else if (!root["bri_scl"].empty())
		{
			pSensor->brightness_scale = static_cast<float>(atof(root["bri_scl"].asString().c_str()));
			pSensor->bHave_brightness_scale = true;
		}
		if (!root["brightness_value_template"].empty())
			pSensor->brightness_value_template = root["brightness_value_template"].asString();
		else if (!root["bri_val_tpl"].empty())
			pSensor->brightness_value_template = root["bri_val_tpl"].asString();
		CleanValueTemplate(pSensor->brightness_value_template);

		if (!root["unit_of_measurement"].empty())
			pSensor->unit_of_measurement = root["unit_of_measurement"].asString();
		else if (!root["unit_of_meas"].empty())
			pSensor->unit_of_measurement = root["unit_of_meas"].asString();
		stdstring_trim(pSensor->unit_of_measurement);

		if (!root["value_template"].empty())
			pSensor->value_template = root["value_template"].asString();
		else if (!root["val_tpl"].empty())
			pSensor->value_template = root["val_tpl"].asString();
		//Special case for Select value_template that maps a raw wire value to a human readable option
		if ((pSensor->component_type == "select") && (!pSensor->value_template.empty()))
		{
			std::string szMappedKey;
			if (parseMapTemplate(pSensor->value_template, pSensor->select_value_map, szMappedKey))
				pSensor->value_template = szMappedKey;
			else
				pSensor->select_value_map.clear();
		}
		CleanValueTemplate(pSensor->value_template);

		if (!root["state_value_template"].empty())
			pSensor->state_value_template = root["state_value_template"].asString();
		else if (!root["stat_val_tpl"].empty())
			pSensor->state_value_template = root["stat_val_tpl"].asString();
		CleanValueTemplate(pSensor->state_value_template);

		if (!root["icon"].empty())
			pSensor->icon = root["icon"].asString();
		else if (!root["ic"].empty())
			pSensor->icon = root["ic"].asString();

		if (!root["state_class"].empty())
			pSensor->state_class = root["state_class"].asString();
		else if (!root["stat_cla"].empty())
			pSensor->state_class = root["stat_cla"].asString();

		if (!root["device_class"].empty())
			pSensor->device_class = root["device_class"].asString();
		else if (!root["dev_cla"].empty())
			pSensor->device_class = root["dev_cla"].asString();

		if (!root["entity_category"].empty())
			pSensor->entity_category = root["entity_category"].asString();
		else if (!root["ent_cat"].empty())
			pSensor->entity_category = root["ent_cat"].asString();

		if (!root["payload_on"].empty())
			pSensor->payload_on = root["payload_on"].asString();
		else if (!root["pl_on"].empty())
			pSensor->payload_on = root["pl_on"].asString();
		if (!root["payload"].empty())
			pSensor->payload_on = root["payload"].asString();
		if (!root["pl"].empty())
			pSensor->payload_on = root["pl"].asString();
		if (!root["payload_off"].empty())
			pSensor->payload_off = root["payload_off"].asString();
		else if (!root["pl_off"].empty())
			pSensor->payload_off = root["pl_off"].asString();

		if (root.isMember("payload_open"))
		{
			if (root["payload_open"].isNull())
				pSensor->payload_open = "";
			else
				pSensor->payload_open = root["payload_open"].asString();
		}
		else if (root.isMember("pl_open"))
		{
			if (root["pl_open"].isNull())
				pSensor->payload_open = "";
			else
				pSensor->payload_open = root["pl_open"].asString();
		}
		if (root.isMember("payload_close"))
		{
			if (root["payload_close"].isNull())
				pSensor->payload_close = "";
			else
				pSensor->payload_close = root["payload_close"].asString();
		}
		else if (root.isMember("pl_cls"))
		{
			if (root["pl_cls"].isNull())
				pSensor->payload_close = "";
			else
				pSensor->payload_close = root["pl_cls"].asString();
		}
		if (root.isMember("payload_stop"))
		{
			if (root["payload_stop"].isNull())
				pSensor->payload_stop = "";
			else
				pSensor->payload_stop = root["payload_stop"].asString();
		}
		else if (root.isMember("pl_stop"))
		{
			if (root["pl_stop"].isNull())
				pSensor->payload_stop = "";
			else
				pSensor->payload_stop = root["pl_stop"].asString();
		}
		if (!root["position_open"].empty())
			pSensor->position_open = root["position_open"].asInt();
		else if (!root["pos_open"].empty())
			pSensor->position_open = root["pos_open"].asInt();
		if (!root["position_closed"].empty())
			pSensor->position_closed = root["position_closed"].asInt();
		else if (!root["pos_clsd"].empty())
			pSensor->position_closed = root["pos_clsd"].asInt();

		else if (!root["optimistic"].empty())
			pSensor->bIsOptimistic = JSonGetBool(root["optimistic"], false);

		if (!root["on_command_type"].empty())
			pSensor->on_command_type = root["on_command_type"].asString();

		// Cover text states reported on state_topic (Home Assistant cover spec)
		if (!root["state_open"].empty())
			pSensor->state_open = root["state_open"].asString();
		else if (!root["stat_open"].empty())
			pSensor->state_open = root["stat_open"].asString();
		if (!root["state_closed"].empty())
			pSensor->state_closed = root["state_closed"].asString();
		else if (!root["stat_clsd"].empty())
			pSensor->state_closed = root["stat_clsd"].asString();
		if (!root["state_opening"].empty())
			pSensor->state_opening = root["state_opening"].asString();
		else if (!root["stat_opening"].empty())
			pSensor->state_opening = root["stat_opening"].asString();
		if (!root["state_closing"].empty())
			pSensor->state_closing = root["state_closing"].asString();
		else if (!root["stat_closing"].empty())
			pSensor->state_closing = root["stat_closing"].asString();
		if (!root["state_stopped"].empty())
			pSensor->state_stopped = root["state_stopped"].asString();
		else if (!root["stat_stopped"].empty())
			pSensor->state_stopped = root["stat_stopped"].asString();

		if (!root["payload_available"].empty())
			pSensor->payload_available = root["payload_available"].asString();
		else if (!root["pl_avail"].empty())
			pSensor->payload_available = root["pl_avail"].asString();
		if (!root["payload_not_available"].empty())
			pSensor->payload_not_available = root["payload_not_available"].asString();
		else if (!root["pl_not_avail"].empty())
			pSensor->payload_not_available = root["pl_not_avail"].asString();

		if (!root["payload_lock"].empty())
			pSensor->payload_lock = root["payload_lock"].asString();
		else if (!root["pl_lock"].empty())
			pSensor->payload_lock = root["pl_lock"].asString();
		if (!root["payload_unlock"].empty())
			pSensor->payload_unlock = root["payload_unlock"].asString();
		else if (!root["pl_unlk"].empty())
			pSensor->payload_unlock = root["pl_unlk"].asString();
		if (!root["state_locked"].empty())
			pSensor->state_locked = root["state_locked"].asString();
		else if (!root["stat_locked"].empty())
			pSensor->state_locked = root["stat_locked"].asString();
		if (!root["state_unlocked"].empty())
			pSensor->state_unlocked = root["state_unlocked"].asString();
		else if (!root["stat_unlocked"].empty())
			pSensor->state_unlocked = root["stat_unlocked"].asString();
		if (!root["payload_press"].empty())
			pSensor->payload_press = root["payload_press"].asString();
		else if (!root["pl_prs"].empty())
			pSensor->payload_press = root["pl_prs"].asString();

		if (!root["percentage_command_topic"].empty())
			pSensor->percentage_command_topic = root["percentage_command_topic"].asString();
		if (!root["pct_cmd_t"].empty())
			pSensor->percentage_command_topic = root["pct_cmd_t"].asString();
		if (!root["percentage_command_template"].empty())
			pSensor->percentage_command_template = root["percentage_command_template"].asString();
		if (!root["pct_cmd_tpl"].empty())
			pSensor->percentage_command_template = root["pct_cmd_tpl"].asString();
		CleanValueTemplate(pSensor->percentage_command_template);

		if (!root["percentage_state_topic"].empty())
			pSensor->percentage_state_topic = root["percentage_state_topic"].asString();
		if (!root["pct_stat_t"].empty())
			pSensor->percentage_state_topic = root["pct_stat_t"].asString();
		if (!root["percentage_value_template"].empty())
			pSensor->percentage_value_template = root["percentage_value_template"].asString();
		if (!root["pct_val_tpl"].empty())
			pSensor->percentage_value_template = root["pct_val_tpl"].asString();
		CleanValueTemplate(pSensor->percentage_value_template);

		if (!root["speed_range_max"].empty())
			pSensor->speed_range_max = root["speed_range_max"].asInt();
		if (!root["spd_rng_max"].empty())
			pSensor->speed_range_max = root["spd_rng_max"].asInt();
		if (!root["speed_range_min"].empty())
			pSensor->speed_range_min = root["speed_range_min"].asInt();
		if (!root["spd_rng_min"].empty())
			pSensor->speed_range_min = root["spd_rng_min"].asInt();
		if (pSensor->speed_range_min < 1)
			pSensor->speed_range_min = 1;
		pSensor->speed_range_min--; //include off
		if (pSensor->speed_range_max <= pSensor->speed_range_min)
			pSensor->speed_range_max = pSensor->speed_range_min + 1;

		if (!root["brightness"].empty())
		{
			pSensor->bBrightness = (root["brightness"].asString() == "true");
			if (pSensor->bBrightness)
				pSensor->bHave_brightness_scale = true;
		}

		if (!root["rgb_value_template"].empty())
			pSensor->rgb_value_template = root["rgb_value_template"].asString();
		if (!root["rgb_val_tpl"].empty())
			pSensor->rgb_value_template = root["rgb_val_tpl"].asString();
		CleanValueTemplate(pSensor->rgb_value_template);

		if (!root["rgb_command_template"].empty())
			pSensor->rgb_command_template = root["rgb_command_template"].asString();
		if (!root["rgb_cmd_tpl"].empty())
			pSensor->rgb_command_template = root["rgb_cmd_tpl"].asString();
		CleanValueTemplate(pSensor->rgb_command_template);

		if (!root["color_temp_command_template"].empty())
			pSensor->color_temp_command_template = root["color_temp_command_template"].asString();
		if (!root["color_temp_cmd_tpl"].empty())
			pSensor->color_temp_command_template = root["color_temp_cmd_tpl"].asString();

		if (!root["rgb_command_topic"].empty())
			pSensor->rgb_command_topic = root["rgb_command_topic"].asString();
		if (!root["rgb_cmd_t"].empty())
			pSensor->rgb_command_topic = root["rgb_cmd_t"].asString();
		if (!root["rgb_state_topic"].empty())
			pSensor->rgb_state_topic = root["rgb_state_topic"].asString();
		if (!root["rgb_stat_t"].empty())
			pSensor->rgb_state_topic = root["rgb_stat_t"].asString();

		if (!root["color_mode"].empty()) // documentation is a bit unclear, color_mode = true, hs, rgb
			pSensor->bColor_mode = (root["color_mode"].asString() != "false");
		if (
			(!root["supported_color_modes"].empty())
			|| (!root["sup_clrm"].empty())
			)
		{
			// onoff, brightness, color_temp, hs, xy, rgb, rgbw, rgbww.
			for (const auto& itt : root["supported_color_modes"])
			{
				pSensor->supported_color_modes[itt.asString()] = 1;
			}
			for (const auto& itt : root["sup_clrm"])
			{
				pSensor->supported_color_modes[itt.asString()] = 1;
			}

			if (pSensor->supported_color_modes.find("brightness") != pSensor->supported_color_modes.end())
			{
				pSensor->bBrightness = true;

				if (pSensor->supported_color_modes.size() == 1)
				{
					//we only support brightness, so it is a normal dimmer and does not support setting a color
					pSensor->bColor_mode = false;
					pSensor->supported_color_modes.clear();
				}
			}

			if (pSensor->supported_color_modes.find("onoff") != pSensor->supported_color_modes.end())
			{
				if (pSensor->supported_color_modes.size() == 1)
				{
					//we only support onoff, so it is a normal switch and does not support setting a color
					pSensor->bColor_mode = false;
					pSensor->supported_color_modes.clear();
				}
			}
		}
		else
		{
			if (!root["rgb"].empty()) {
				if ((root["rgb"].asString() != "false"))
				{
					pSensor->bColor_mode = true;
					pSensor->supported_color_modes["rgbcct"] = 1;
				}
			}
			if (!root["color_temp"].empty())
			{
				if (root["color_temp"].asString() != "false")
				{
					pSensor->supported_color_modes["color_temp"] = 1;
				}
			}

			// If there is an rgb_command_topic, add RGB colormode
			if (!root["rgb_command_topic"].empty() || !root["rgb_cmd_t"].empty())
			{
				// Note: there is currently no distinction between RGB and RGBW. All will be treated as RGBW devices!
				pSensor->supported_color_modes["rgbw"] = 1;
				pSensor->bColor_mode = true;
			}

			// If there is an hs_command_topic, add HS colormode
			if (!root["hs_command_topic"].empty() || !root["hs_cmd_t"].empty())
			{
				pSensor->supported_color_modes["hs"] = 1;
				pSensor->bColor_mode = true;

				if (!root["hs_value_template"].empty())
					pSensor->hs_value_template = root["hs_value_template"].asString();
				else if (!root["hs_val_tpl"].empty())
					pSensor->hs_value_template = root["hs_val_tpl"].asString();
				CleanValueTemplate(pSensor->hs_value_template);

				if (!root["hs_command_topic"].empty())
					pSensor->rgb_command_topic = root["hs_command_topic"].asString();
				else if (!root["hs_cmd_t"].empty())
					pSensor->rgb_command_topic = root["hs_cmd_t"].asString();

			}

			// If there is a color_temp_command_topic, add color temperature colormode
			if (!root["color_temp_command_topic"].empty() || !root["clr_temp_cmd_t"].empty())
			{
				pSensor->supported_color_modes["color temp"] = 1;
				pSensor->bColor_mode = true;
			}
		}

		if (!root["min_mireds"].empty())
			pSensor->min_mireds = root["min_mireds"].asInt();
		if (!root["min_mirs"].empty())
			pSensor->min_mireds = root["min_mirs"].asInt();
		if (!root["max_mireds"].empty())
			pSensor->max_mireds = root["max_mireds"].asInt();
		if (!root["max_mirs"].empty())
			pSensor->max_mireds = root["max_mirs"].asInt();

		if (!root["color_temp_value_template"].empty())
			pSensor->color_temp_value_template = root["color_temp_value_template"].asString();
		else if (!root["clr_temp_val_tpl"].empty())
			pSensor->color_temp_value_template = root["clr_temp_val_tpl"].asString();
		CleanValueTemplate(pSensor->color_temp_value_template);

		if (!root["mode"].empty())
			pSensor->mode = root["mode"].asString();

		//Select
		if (!root["options"].empty())
		{
			for (const auto& ittMode : root["options"])
			{
				pSensor->select_options.push_back(ittMode.asString());
			}
		}
		if (!root["ops"].empty())
		{
			for (const auto& ittMode : root["ops"])
			{
				pSensor->select_options.push_back(ittMode.asString());
			}
		}
		if ((pSensor->component_type == "select") && (pSensor->select_options.empty()))
		{
			Log(LOG_ERROR, "MQTT_Discovery: component_type 'select' received without options! (%s/%s)!", topic.c_str(), qMessage.c_str());
			return;
		}

		//Climate
		if (!root["mode_command_topic"].empty())
			pSensor->mode_command_topic = root["mode_command_topic"].asString();
		if (!root["mode_cmd_t"].empty())
			pSensor->mode_command_topic = root["mode_cmd_t"].asString();
		if (!root["mode_command_template"].empty())
			pSensor->mode_command_template = root["mode_command_template"].asString();
		if (!root["mode_cmd_tpl"].empty())
			pSensor->mode_command_template = root["mode_cmd_tpl"].asString();
		if (!root["mode_state_topic"].empty())
			pSensor->mode_state_topic = root["mode_state_topic"].asString();
		if (!root["mode_stat_t"].empty())
			pSensor->mode_state_topic = root["mode_stat_t"].asString();
		if (!root["mode_state_template"].empty())
			pSensor->mode_state_template = root["mode_state_template"].asString();
		if (!root["mode_stat_tpl"].empty())
			pSensor->mode_state_template = root["mode_stat_tpl"].asString();
		if (!root["modes"].empty())
		{
			for (const auto& ittMode : root["modes"])
			{
				pSensor->climate_modes.push_back(ittMode.asString());
			}
		}
		if (!root["temperature_command_topic"].empty())
			pSensor->temperature_command_topic = root["temperature_command_topic"].asString();
		if (!root["temperature_command_template"].empty())
			pSensor->temperature_command_template = root["temperature_command_template"].asString();
		if (!root["temp_cmd_t"].empty())
			pSensor->temperature_command_topic = root["temp_cmd_t"].asString();
		if (!root["temperature_state_topic"].empty())
			pSensor->temperature_state_topic = root["temperature_state_topic"].asString();
		if (!root["temp_stat_t"].empty())
			pSensor->temperature_state_topic = root["temp_stat_t"].asString();
		if (!root["temperature_state_template"].empty())
			pSensor->temperature_state_template = root["temperature_state_template"].asString();
		if (!root["temp_stat_tpl"].empty())
			pSensor->temperature_state_template = root["temp_stat_tpl"].asString();

		if (!root["temperature_high_command_topic"].empty())
			pSensor->temperature_high_command_topic = root["temperature_high_command_topic"].asString();
		if (!root["temp_hi_cmd_t"].empty())
			pSensor->temperature_high_command_topic = root["temp_hi_cmd_t"].asString();
		if (!root["temperature_high_command_template"].empty())
			pSensor->temperature_high_command_template = root["temperature_high_command_template"].asString();
		if (!root["temp_hi_cmd_tpl"].empty())
			pSensor->temperature_high_command_template = root["temp_hi_cmd_tpl"].asString();
		if (!root["temperature_high_state_template"].empty())
			pSensor->temperature_high_state_template = root["temperature_high_state_template"].asString();
		if (!root["temp_hi_stat_tpl"].empty())
			pSensor->temperature_high_state_template = root["temp_hi_stat_tpl"].asString();
		if (!root["temperature_high_state_topic"].empty())
			pSensor->temperature_high_state_topic = root["temperature_high_state_topic"].asString();
		if (!root["temp_hi_stat_t"].empty())
			pSensor->temperature_high_state_topic = root["temp_hi_stat_t"].asString();
		if (!root["temperature_low_command_topic"].empty())
			pSensor->temperature_low_command_topic = root["temperature_low_command_topic"].asString();
		if (!root["temp_lo_cmd_t"].empty())
			pSensor->temperature_low_command_topic = root["temp_lo_cmd_t"].asString();
		if (!root["temperature_low_command_template"].empty())
			pSensor->temperature_low_command_template = root["temperature_low_command_template"].asString();
		if (!root["temp_lo_cmd_tpl"].empty())
			pSensor->temperature_low_command_template = root["temp_lo_cmd_tpl"].asString();
		if (!root["temperature_low_state_template"].empty())
			pSensor->temperature_low_state_template = root["temperature_low_state_template"].asString();
		if (!root["temp_lo_stat_tpl"].empty())
			pSensor->temperature_low_state_template = root["temp_lo_stat_tpl"].asString();
		if (!root["temperature_low_state_topic"].empty())
			pSensor->temperature_low_state_topic = root["temperature_low_state_topic"].asString();
		if (!root["temp_lo_stat_t"].empty())
			pSensor->temperature_low_state_topic = root["temp_lo_stat_t"].asString();

		if (!root["temperature_unit"].empty())
			pSensor->temperature_unit = root["temperature_unit"].asString();
		if (!root["temp_unit"].empty())
			pSensor->temperature_unit = root["temp_unit"].asString();
		//Set default min/max temperature based on unit
		if (pSensor->temperature_unit == "C")
		{
			pSensor->temp_max = 35;
			pSensor->temp_min = 7;
		}
		else
		{
			pSensor->temp_max = 95;
			pSensor->temp_min = 44.6;
		}
		if (!root["min_temp"].empty())
			pSensor->temp_min = atof(root["min_temp"].asString().c_str());
		if (!root["max_temp"].empty())
			pSensor->temp_max = atof(root["max_temp"].asString().c_str());
		if (!root["temp_step"].empty())
			pSensor->temp_step = atof(root["temp_step"].asString().c_str());
		if (!root["current_temperature_topic"].empty())
			pSensor->current_temperature_topic = root["current_temperature_topic"].asString();
		if (!root["curr_temp_t"].empty())
			pSensor->current_temperature_topic = root["curr_temp_t"].asString();
		if (!root["current_temperature_template"].empty())
			pSensor->current_temperature_template = root["current_temperature_template"].asString();
		if (!root["curr_temp_tpl"].empty())
			pSensor->current_temperature_template = root["curr_temp_tpl"].asString();
		if (!root["current_humidity_topic"].empty())
			pSensor->current_humidity_topic = root["current_humidity_topic"].asString();
		if (!root["curr_hum_t"].empty())
			pSensor->current_humidity_topic = root["curr_hum_t"].asString();
		if (!root["current_humidity_template"].empty())
			pSensor->current_humidity_template = root["current_humidity_template"].asString();
		if (!root["curr_hum_tpl"].empty())
			pSensor->current_humidity_template = root["curr_hum_tpl"].asString();
		if (!root["preset_modes"].empty())
		{
			for (const auto& ittMode : root["preset_modes"])
			{
				pSensor->preset_modes.push_back(ittMode.asString());
			}
		}
		if (!root["pr_modes"].empty())
		{
			for (const auto& ittMode : root["pr_modes"])
			{
				pSensor->preset_modes.push_back(ittMode.asString());
			}
		}
		if (!root["preset_mode_command_topic"].empty())
			pSensor->preset_mode_command_topic = root["preset_mode_command_topic"].asString();
		if (!root["preset_mode_command_template"].empty())
			pSensor->preset_mode_command_template = root["preset_mode_command_template"].asString();
		if (!root["preset_mode_state_topic"].empty())
			pSensor->preset_mode_state_topic = root["preset_mode_state_topic"].asString();
		if (!root["preset_mode_value_template"].empty())
			pSensor->preset_mode_value_template = root["preset_mode_value_template"].asString();
		if (!root["pr_mode_cmd_t"].empty())
			pSensor->preset_mode_command_topic = root["pr_mode_cmd_t"].asString();
		if (!root["pr_mode_cmd_tpl"].empty())
			pSensor->preset_mode_command_template = root["pr_mode_cmd_tpl"].asString();
		if (!root["pr_mode_stat_t"].empty())
			pSensor->preset_mode_state_topic = root["pr_mode_stat_t"].asString();
		if (!root["pr_mode_val_tpl"].empty())
			pSensor->preset_mode_value_template = root["pr_mode_val_tpl"].asString();

		if (!root["fan_mode_command_topic"].empty())
			pSensor->fan_command_topic = root["fan_mode_command_topic"].asString();
		if (!root["fan_mode_cmd_t"].empty())
			pSensor->fan_command_topic = root["fan_mode_cmd_t"].asString();
		if (!root["fan_mode_command_template"].empty())
			pSensor->fan_command_template = root["fan_mode_command_template"].asString();
		if (!root["fan_mode_cmd_tpl"].empty())
			pSensor->fan_command_template = root["fan_mode_cmd_tpl"].asString();
		if (!root["fan_mode_state_topic"].empty())
			pSensor->fan_state_topic = root["fan_mode_state_topic"].asString();
		if (!root["fan_mode_stat_t"].empty())
			pSensor->fan_state_topic = root["fan_mode_stat_t"].asString();
		if (!root["fan_mode_state_template"].empty())
			pSensor->fan_state_template = root["fan_mode_state_template"].asString();
		if (!root["fan_mode_stat_tpl"].empty())
			pSensor->fan_state_template = root["fan_mode_stat_tpl"].asString();
		if (!root["fan_modes"].empty())
		{
			for (const auto& ittMode : root["fan_modes"])
			{
				pSensor->fan_modes.push_back(ittMode.asString());
			}
		}

		if (!root["swing_mode_command_topic"].empty())
			pSensor->swing_command_topic = root["swing_mode_command_topic"].asString();
		if (!root["swing_mode_cmd_t"].empty())
			pSensor->swing_command_topic = root["swing_mode_cmd_t"].asString();
		if (!root["swing_mode_command_template"].empty())
			pSensor->swing_command_template = root["swing_mode_command_template"].asString();
		if (!root["swing_mode_cmd_tpl"].empty())
			pSensor->swing_command_template = root["swing_mode_cmd_tpl"].asString();
		if (!root["swing_mode_state_topic"].empty())
			pSensor->swing_state_topic = root["swing_mode_state_topic"].asString();
		if (!root["swing_mode_stat_t"].empty())
			pSensor->swing_state_topic = root["swing_mode_stat_t"].asString();
		if (!root["swing_mode_state_template"].empty())
			pSensor->swing_state_template = root["swing_mode_state_template"].asString();
		if (!root["swing_mode_stat_tpl"].empty())
			pSensor->swing_state_template = root["swing_mode_stat_tpl"].asString();
		if (!root["swing_modes"].empty())
		{
			for (const auto& ittMode : root["swing_modes"])
			{
				pSensor->swing_modes.push_back(ittMode.asString());
			}
		}

		//Special case for Fan percentage_command_template
		if (pSensor->component_type == "fan")
		{
			if (!pSensor->percentage_command_template.empty())
			{
				std::string tstring = GetLegacyTemplate(pSensor->percentage_command_template);
				stdreplace(tstring, "[value]", "");
				std::vector<std::string> strarray;
				StringSplit(tstring, ",", strarray);

				for (const auto& ittMode : strarray)
				{
					std::vector<std::string> strarray2;
					StringSplit(ittMode, ":", strarray2);
					if (strarray2.size() == 2)
					{
						stdstring_trim(strarray2[0]);
						stdstring_trim(strarray2[1]);
						pSensor->preset_modes.push_back(strarray2[1]);
						//named speeds (percentage -> name), shown in the same selector as the preset modes
						if (is_number(strarray2[0]))
							pSensor->fan_speed_names[atoi(strarray2[0].c_str())] = strarray2[1];
					}
				}
			}
		}

		if (!root["action_topic"].empty())
			pSensor->action_topic = root["action_topic"].asString();
		if (!root["act_t"].empty())
			pSensor->action_topic = root["act_t"].asString();
		if (!root["action_template"].empty())
			pSensor->action_template = root["action_template"].asString();
		if (!root["act_tpl"].empty())
			pSensor->action_template = root["act_tpl"].asString();
		//Special case for Climate action_template
		if (pSensor->component_type == "climate")
		{
			if (!pSensor->action_template.empty())
			{
				parseMapTemplate(pSensor->action_template, pSensor->action_modes, pSensor->action_template);
			}
		}

		CleanValueTemplate(pSensor->mode_state_template);
		CleanValueTemplate(pSensor->mode_command_template);
		CleanValueTemplate(pSensor->fan_state_template);
		CleanValueTemplate(pSensor->fan_command_template);
		CleanValueTemplate(pSensor->swing_state_template);
		CleanValueTemplate(pSensor->swing_command_template);
		CleanValueTemplate(pSensor->temperature_state_template);
		CleanValueTemplate(pSensor->temperature_high_state_template);
		CleanValueTemplate(pSensor->temperature_low_state_template);
		CleanValueTemplate(pSensor->current_temperature_template);
		CleanValueTemplate(pSensor->current_humidity_template);
		CleanValueTemplate(pSensor->preset_mode_value_template);
		CleanValueTemplate(pSensor->preset_mode_command_template);
		CleanValueTemplate(pSensor->action_template);

		FixCommandTopic(pSensor->mode_command_topic, pSensor->mode_command_template);
		FixCommandTopic(pSensor->fan_command_topic, pSensor->fan_command_template);
		FixCommandTopic(pSensor->swing_command_topic, pSensor->swing_command_template);
		FixCommandTopic(pSensor->temperature_command_topic, pSensor->temperature_command_template);
		FixCommandTopic(pSensor->temperature_high_command_topic, pSensor->temperature_high_command_template);
		FixCommandTopic(pSensor->temperature_low_command_topic, pSensor->temperature_low_command_template);

		FixCommandTopic(pSensor->preset_mode_command_topic, pSensor->preset_mode_command_template);
		FixCommandTopic(pSensor->action_topic, pSensor->action_template);

		//number (some configs use strings instead of numbers)
		if (!root["min"].empty())
			pSensor->number_min = root["min"].isDouble() ? root["min"].asDouble() : atof(root["min"].asString().c_str());
		if (!root["max"].empty())
			pSensor->number_max = root["max"].isDouble() ? root["max"].asDouble() : atof(root["max"].asString().c_str());
		if (!root["step"].empty())
			pSensor->number_step = root["step"].isDouble() ? root["step"].asDouble() : atof(root["step"].asString().c_str());

		if (!root["qos"].empty())
			pSensor->qos = atoi(root["qos"].asString().c_str());

		for (const auto ittMember : root.getMemberNames())
		{
			if (root[ittMember].isString())
				pSensor->keys[ittMember] = root[ittMember].asString();
		}

		pDevice->sensor_ids[pSensor->unique_id] = true;

		if (pSensor->supported_color_modes.empty())
			Log(LOG_STATUS, "Discovered: %s/%s (unique_id: %s)", pDevice->name.c_str(), pSensor->name.c_str(), pSensor->unique_id.c_str());
		else
			Log(LOG_STATUS, "Discovered: %s/%s (unique_id: %s)  supported_color_modes: %s", pDevice->name.c_str(), pSensor->name.c_str(), pSensor->unique_id.c_str(), std_map_to_string(pSensor->supported_color_modes).c_str());

		//Sanity checks
		if (pSensor->component_type == "sensor")
		{
			if (pSensor->state_topic.empty())
			{
				Log(LOG_ERROR, "A sensor should have a state_topic!");
				return;
			}
		}
		else if (
			(pSensor->component_type == "switch")
			|| (pSensor->component_type == "light")
			|| (pSensor->component_type == "lock")
			)
		{
			if (pSensor->command_topic.empty())
			{
				Log(LOG_ERROR, "Missing command_topic!");
				return;
			}
			InsertUpdateSwitch(pSensor);
		}
		else if (pSensor->component_type == "cover")
		{
			UpdateBlindPosition(pSensor);
		}
		else if (pSensor->component_type == "select")
		{
			if (pSensor->command_topic.empty())
			{
				Log(LOG_ERROR, "Missing command_topic!");
				return;
			}
			handle_auto_discovery_select(pSensor, message);
		}
		else if (pSensor->component_type == "climate")
		{
			if (
				(pSensor->temperature_command_topic.empty())
				&& (pSensor->temperature_high_command_topic.empty())
				&& (pSensor->temperature_low_command_topic.empty())
				)
			{
				Log(LOG_ERROR, "Missing temperature_command_topic!");
				return;
			}
			handle_auto_discovery_climate(pSensor, message);
		}
		else if (pSensor->component_type == "binary_sensor")
		{
			handle_auto_discovery_binary_sensor(pSensor, message);
		}
		else if (pSensor->component_type == "button")
		{
			handle_auto_discovery_button(pSensor, message);
		}
		else if (pSensor->component_type == "number")
		{
			if (pSensor->state_topic.empty())
			{
				Log(LOG_ERROR, "A number should have a state_topic!");
				return;
			}
		}
		else if (pSensor->component_type == "device_automation")
		{
			if (pSensor->state_topic.empty())
			{
				Log(LOG_ERROR, "device_automation should have a topic!");
				return;
			}
		}
		else if (pSensor->component_type == "fan")
		{
			if (
				pSensor->percentage_command_topic.empty()
				&& pSensor->preset_modes.empty()
				)
			{
				Log(LOG_ERROR, "A fan should have a percentage_command_topic or preset modes!");
				return;
			}
			handle_auto_discovery_fan(pSensor, message, "");

			//Should below not be done for climate as well?
			SubscribeTopic(pSensor->preset_mode_state_topic, pSensor->qos);
		}

		//Check if we want to subscribe to this sensor
		bool bDoSubscribe = false;

		//Only subscribe to the below compontent_types for now
		bDoSubscribe =
			(
				(pSensor->component_type == "sensor")
				|| (pSensor->component_type == "binary_sensor")
				|| (pSensor->component_type == "switch")
				|| (pSensor->component_type == "light")
				|| (pSensor->component_type == "lock")
				|| (pSensor->component_type == "select")
				|| (pSensor->component_type == "cover")
				|| (pSensor->component_type == "climate")
				|| (pSensor->component_type == "button")
				|| (pSensor->component_type == "number")
				|| (pSensor->component_type == "device_automation")
				|| (pSensor->component_type == "fan")
				|| (pSensor->component_type == "text")
				);

		if (bDoSubscribe)
		{
			SubscribeTopic(pSensor->availability_topic, pSensor->qos);
			if (!pSensor->position_topic.empty())
				SubscribeTopic(pSensor->position_topic, pSensor->qos);
			else
				SubscribeTopic(pSensor->state_topic, pSensor->qos);
			SubscribeTopic(pSensor->brightness_state_topic, pSensor->qos);
			SubscribeTopic(pSensor->mode_state_topic, pSensor->qos);
			SubscribeTopic(pSensor->current_temperature_topic, pSensor->qos);
			SubscribeTopic(pSensor->temperature_state_topic, pSensor->qos);
			SubscribeTopic(pSensor->temperature_high_state_topic, pSensor->qos);
			SubscribeTopic(pSensor->temperature_low_state_topic, pSensor->qos);
			SubscribeTopic(pSensor->rgb_state_topic, pSensor->qos);
			SubscribeTopic(pSensor->percentage_state_topic, pSensor->qos);
			SubscribeTopic(pSensor->action_topic, pSensor->qos);
			SubscribeTopic(pSensor->preset_mode_state_topic, pSensor->qos);
			SubscribeTopic(pSensor->fan_state_topic, pSensor->qos);
			SubscribeTopic(pSensor->swing_state_topic, pSensor->qos);

		}
	}
	catch (const std::exception& e)
	{
		Log(LOG_ERROR, "MQTT_Discovery (on_auto_discovery_message): Error: %s! (topic: %s, message: %s", e.what(), org_topic.c_str(), qMessage.c_str());
	}
	return;
disovery_invaliddata:
	Log(LOG_ERROR, "MQTT_Discovery: Invalid/Unhandled data received! (topic: %s, message: %s)", org_topic.c_str(), qMessage.c_str());
}

void MQTTAutoDiscover::ApplySignalLevelDevice(const _tMQTTASensor* pSensor)
{
	for (auto& itt : m_discovered_sensors)
	{
		_tMQTTASensor* pDevSensor = &itt.second;
		if (pDevSensor->device_identifiers == pSensor->device_identifiers)
		{
			pDevSensor->SignalLevel = pSensor->SignalLevel;
		}
	}
}

void MQTTAutoDiscover::handle_auto_discovery_sensor_message(const struct mosquitto_message* message, const std::string& subscribed_topic)
{
	std::string topic = subscribed_topic;
	std::string qMessage;
	if (message->payload != nullptr && message->payloadlen > 0)
		qMessage = std::string((char*)message->payload, (char*)message->payload + message->payloadlen);

	if (qMessage.empty())
		return;

	bool bIsJSON = false;
	Json::Value root;
	bool ret = ParseJSon(qMessage, root);
	if (ret)
	{
		bIsJSON = root.isObject();
	}

	// Collect matching sensor keys first to avoid iterator invalidation
	// (sub-handlers may insert into m_discovered_sensors via operator[])
	enum class MatchType { State, Availability };
	std::vector<std::pair<std::string, MatchType>> matching_keys;

	for (const auto& itt : m_discovered_sensors)
	{
		const _tMQTTASensor* pSensor = &itt.second;

		if (
			(pSensor->state_topic == topic)
			|| (pSensor->position_topic == topic)
			|| (pSensor->brightness_state_topic == topic)
			|| (pSensor->rgb_state_topic == topic)
			|| (pSensor->mode_state_topic == topic)
			|| (pSensor->temperature_state_topic == topic)
			|| (pSensor->temperature_high_state_topic == topic)
			|| (pSensor->temperature_low_state_topic == topic)
			|| (pSensor->current_temperature_topic == topic)
			|| (pSensor->percentage_state_topic == topic)
			|| (pSensor->preset_mode_state_topic == topic)
			|| (pSensor->action_topic == topic)
			|| (pSensor->fan_state_topic == topic)
			|| (pSensor->swing_state_topic == topic)
			)
		{
			matching_keys.emplace_back(itt.first, MatchType::State);
		}
		else if (pSensor->availability_topic == topic)
		{
			matching_keys.emplace_back(itt.first, MatchType::Availability);
		}
	}

	for (const auto& match : matching_keys)
	{
		auto sit = m_discovered_sensors.find(match.first);
		if (sit == m_discovered_sensors.end())
			continue;
		_tMQTTASensor* pSensor = &sit->second;

		if (match.second == MatchType::Availability)
		{
			handle_auto_discovery_availability(pSensor, qMessage, message);
			continue;
		}

		std::string szValue;
		bool isNull = false;
		if (bIsJSON)
		{
			if (!root["linkquality"].empty())
			{
				int linkquality = std::min(root["linkquality"].asInt(), 132);
				pSensor->SignalLevel = static_cast<int>(round((10.0F / 132.0F) * linkquality));
			}
			if (!root["battery"].empty())
			{
				if (!root["battery"].isObject())
					pSensor->BatteryLevel = root["battery"].asInt();
				else
				{
					if (
						(!pSensor->value_template.empty())
						&& (pSensor->value_template.find("battery") != std::string::npos)
						)
					{
						szValue = GetValueFromTemplate(root, pSensor->value_template, isNull);
						if (!szValue.empty() && is_number(szValue))
						{
							pSensor->BatteryLevel = atoi(szValue.c_str());
						}
					}
				}
			}

			if (!pSensor->position_template.empty())
			{
				szValue = GetValueFromTemplate(root, pSensor->position_template, isNull);
			}
			else if (!pSensor->value_template.empty())
			{
				szValue = GetValueFromTemplate(root, pSensor->value_template, pSensor->bIsNull);
				if (szValue.empty())
				{
					// key not found or value 'null'!
					continue;
				}
				if (pSensor->value_template.find("RSSI") != std::string::npos)
				{
					pSensor->SignalLevel = (int)round((10.0F / 255.0F) * atof(szValue.c_str()));
					ApplySignalLevelDevice(pSensor);
				}
			}
			else
				szValue = qMessage;
		}
		else
		{
			szValue = qMessage;
			//A plain payload with a template that works on it, like: {{ value | float * 0.1 }}
			if (
				(match.second == MatchType::State)
				&& (pSensor->state_topic == topic)
				&& IsJinjaTemplate(pSensor->value_template)
				&& JinjaUsesValueVariable(GetJinjaSource(pSensor->value_template))
				)
			{
				std::string szRendered;
				if (RenderStateTemplate(pSensor->value_template, Json::Value(qMessage), szRendered) && !szRendered.empty())
				{
					if (szRendered == "None")
						continue;
					szValue = szRendered;
				}
			}
		}
		if (pSensor->component_type == "sensor")
		{
			//A sensor with a numeric unit should carry a finite number. "nan" (or "inf") is what
			//ESPHome and others publish when there is no reading. Ignore it and keep the last good
			//value, instead of storing it: a non-finite value corrupts the daily min/max/avg rollup
			//and SQLite sorts it (as text) above every real number.
			//"text" and "variable" units deliberately carry strings, so a literal "nan"/"inf" there
			//is a valid value and must not be dropped.
			std::string szUnit = utf8_to_string(pSensor->unit_of_measurement);
			stdlower(szUnit);
			if (
				!szUnit.empty()
				&& (szUnit != "text")
				&& (szUnit != "variable")
				)
			{
				char* pEnd = nullptr;
				const double dValue = strtod(szValue.c_str(), &pEnd);
				//skip trailing whitespace so "nan " and "inf\n" are caught as well: strtod stops
				//before it, which would otherwise leave *pEnd != 0 and let the value through.
				while ((*pEnd != 0) && (std::isspace(static_cast<unsigned char>(*pEnd)) != 0))
					pEnd++;
				if ((pEnd != szValue.c_str()) && (*pEnd == 0) && !std::isfinite(dValue))
					continue;
			}
		}
		pSensor->last_value = szValue;
		pSensor->value_seq++;
		pSensor->bValueRetained = message->retain;
		pSensor->last_received = mytime(nullptr);
		pSensor->last_topic = topic;
		pSensor->bIsJSON = bIsJSON;
		if (bIsJSON)
		{
			pSensor->last_json_value = qMessage;
		}
#ifdef _DEBUG
		std::string lvalue = pSensor->last_value;
		if (lvalue.size() > 100)
			lvalue = lvalue.substr(0, 100);
		std::string szLogMessage = std_format("%s (value: %s", pSensor->name.c_str(), lvalue.c_str());
		if (!pSensor->unit_of_measurement.empty())
		{
			szLogMessage += " " + utf8_to_string(pSensor->unit_of_measurement);
		}
		szLogMessage += ")";
		Log(LOG_NORM, "MQTT received: %s", szLogMessage.c_str());
#endif
		if (pSensor->component_type == "sensor")
			handle_auto_discovery_sensor(pSensor, message);
		else if (pSensor->component_type == "switch")
			handle_auto_discovery_switch(pSensor, message);
		else if (pSensor->component_type == "binary_sensor")
			handle_auto_discovery_binary_sensor(pSensor, message);
		else if (pSensor->component_type == "device_automation")
			handle_auto_discovery_device_autiomation_sensor(pSensor, message);
		else if (pSensor->component_type == "light")
			handle_auto_discovery_light(pSensor, message);
		else if (pSensor->component_type == "cover")
			handle_auto_discovery_cover(pSensor, message);
		else if (pSensor->component_type == "select")
			handle_auto_discovery_select(pSensor, message);
		else if (pSensor->component_type == "climate")
			handle_auto_discovery_climate(pSensor, message);
		else if (pSensor->component_type == "lock")
			handle_auto_discovery_lock(pSensor, message);
		else if (pSensor->component_type == "button")
			handle_auto_discovery_button(pSensor, message);
		else if (pSensor->component_type == "number")
			handle_auto_discovery_number(pSensor, message);
		else if (pSensor->component_type == "fan")
			handle_auto_discovery_fan(pSensor, message, subscribed_topic);
		else if (pSensor->component_type == "text")
			handle_auto_discovery_text(pSensor, message);
	}
}

uint64_t MQTTAutoDiscover::UpdateValueInt(int HardwareID, const char* ID, unsigned char unit, unsigned char devType, unsigned char subType, unsigned char signallevel, unsigned char batterylevel, int nValue,
	const char* sValue, std::string& devname, bool bUseOnOffAction, const std::string& user)
{
	std::string effectiveUser = user;
	if (effectiveUser.empty())
	{
		auto it = m_discovered_sensors.find(ID);
		if (it != m_discovered_sensors.end() && !it->second.pending_user.empty())
		{
			if (time(nullptr) - it->second.pending_user_time <= PENDING_USER_TIMEOUT_SECONDS)
			{
				effectiveUser = it->second.pending_user;
			}
			it->second.pending_user.clear();
			it->second.pending_user_time = 0;
		}
	}
	uint64_t DeviceRowIdx = m_sql.UpdateValue(HardwareID, 0, ID, unit, devType, subType, signallevel, batterylevel, nValue, sValue, devname, bUseOnOffAction, (!effectiveUser.empty()) ? effectiveUser.c_str() : m_Name.c_str());
	if (DeviceRowIdx == (uint64_t)-1)
		return -1;
	if (m_bOutputLog)
	{
		std::string szLogString = RFX_Type_Desc(devType, 1) + std::string("/") + std::string(RFX_Type_SubType_Desc(devType, subType)) + " (" + devname + ")";
		Log(LOG_NORM, szLogString);
	}
	m_mainworker.sOnDeviceReceived(m_HwdID, DeviceRowIdx, devname, nullptr);
	//UpdateValue above stores/applies calibration on the raw sValue; the notification check needs the same
	//calibrated value the device now shows, so look it up the same way CSQLHelper::UpdateValueInt did.
	std::string sValueCalibrated = m_sql.GetCalibratedValue(HardwareID, ID, unit, devType, subType, sValue);
	m_notifications.CheckAndHandleNotification(DeviceRowIdx, m_HwdID, ID, devname, unit, devType, subType, nValue, sValueCalibrated);
	m_mainworker.CheckSceneCode(DeviceRowIdx, devType, subType, nValue, sValue, "MQTT Auto");
	return DeviceRowIdx;
}

void MQTTAutoDiscover::handle_auto_discovery_availability(_tMQTTASensor* pSensor, const std::string& payload, const struct mosquitto_message* message)
{
	if (message->retain)
		return;
	if (pSensor->devType == 0)
		return; //not in system yet
	pSensor->bOnline = (payload == "online");
	if (!pSensor->payload_available.empty())
		pSensor->bOnline = (payload == pSensor->payload_available);
	else if (!pSensor->payload_not_available.empty())
		pSensor->bOnline = !(payload == pSensor->payload_not_available);
	if (pSensor->bOnline)
	{
		// update last seen
		m_sql.safe_query("UPDATE DeviceStatus SET LastUpdate='%s' WHERE (HardwareID==%d) AND (DeviceID=='%q') AND (Unit==%d)", TimeToString(nullptr, TF_DateTime).c_str(), m_HwdID,
			pSensor->unique_id.c_str(), pSensor->devUnit);
	}
}

//An energy or power sensor for what goes back to the grid, like 'returned_energy' or 'energy_export'
static bool IsReturnedEnergySensor(const std::string& szUniqueID, const std::string& szName)
{
	std::string szText = szUniqueID + " " + szName;
	stdlower(szText);
	return (szText.find("return") != std::string::npos) || (szText.find("export") != std::string::npos);
}

bool MQTTAutoDiscover::HaveReturnedEnergySensor(const _tMQTTASensor* pSensor)
{
	auto itt = m_discovered_devices.find(pSensor->device_identifiers);
	if (itt == m_discovered_devices.end())
		return false;
	for (const auto& ittSensorID : itt->second.sensor_ids)
	{
		auto ittSensor = m_discovered_sensors.find(ittSensorID.first);
		if (ittSensor == m_discovered_sensors.end())
			continue;
		std::string szUnit = utf8_to_string(ittSensor->second.unit_of_measurement);
		stdlower(szUnit);
		if (((szUnit == "kwh") || (szUnit == "wh")) && IsReturnedEnergySensor(ittSensor->second.unique_id, ittSensor->second.name))
			return true;
	}
	return false;
}

bool MQTTAutoDiscover::GuessSensorTypeValue(_tMQTTASensor* pSensor, uint8_t& devType, uint8_t& subType, std::string& szOptions, int& nValue, std::string& sValue)
{
	devType = pTypeGeneral;
	subType = sTypeCustom;
	szOptions = "";
	nValue = 0;
	sValue = "";

	std::string szUnit = utf8_to_string(pSensor->unit_of_measurement);
	stdlower(szUnit);

	if (szUnit.empty())
	{
		if (!is_number(pSensor->last_value))
		{
			// conversion failed because the input wasn't a number
			// make it a text sensor
			szUnit = "text";
		}
	}

	//a pressure that is not the air pressure, like a tyre (TPMS), water or tank pressure, gets a Pressure device in bar
	std::string szPressureID = pSensor->unique_id + " " + pSensor->name;
	stdlower(szPressureID);
	const bool bIsTyrePressure = (szUnit == "kpa")
		&& ((szPressureID.find("tpms") != std::string::npos) || (szPressureID.find("tire") != std::string::npos) || (szPressureID.find("tyre") != std::string::npos));

	if (
		(szUnit == "bar")
		|| (szUnit == "psi")
		|| bIsTyrePressure
		)
	{
		devType = pTypeGeneral;
		subType = sTypePressure;
		float pressure = static_cast<float>(atof(pSensor->last_value.c_str()));
		if (szUnit == "kpa")
			pressure /= 100.0F;
		else if (szUnit == "psi")
			pressure *= 0.0689476F;
		sValue = std_format("%.2f", pressure);
	}
	else if (
		(szUnit == "hpa")
		|| (szUnit == "mbar")
		|| (szUnit == "kpa")
		|| (pSensor->value_template.find("pressure") != std::string::npos)
		)
	{
		devType = pTypeGeneral;
		subType = sTypeBaro;
		float pressure = static_cast<float>(atof(pSensor->last_value.c_str()));
		if (szUnit == "kpa")
			pressure *= 10.0F;
		int nforecast = bmpbaroforecast_cloudy;
		if (pressure <= 980)
			nforecast = bmpbaroforecast_thunderstorm;
		else if (pressure <= 995)
			nforecast = bmpbaroforecast_rain;
		else if (pressure >= 1029)
			nforecast = bmpbaroforecast_sunny;
		sValue = std_format("%.02f;%d", pressure, nforecast);
	}
	else if (
		(szUnit == "ppm")
		|| (pSensor->icon.find("molecule") != std::string::npos)
		)
	{
		devType = pTypeAirQuality;
		subType = sTypeVoc;
		nValue = atoi(pSensor->last_value.c_str());
	}
	else if (szUnit == "v")
	{
		devType = pTypeGeneral;
		subType = sTypeVoltage;
		sValue = std_format("%.3f", static_cast<float>(atof(pSensor->last_value.c_str())));
	}
	else if (szUnit == "mv")
	{
		devType = pTypeGeneral;
		subType = sTypeVoltage;
		sValue = std_format("%.3f", static_cast<float>(atof(pSensor->last_value.c_str())) / 1000.0F);
	}
	else if (szUnit == "a")
	{
		devType = pTypeGeneral;
		subType = sTypeCurrent;
		sValue = std_format("%.3f", static_cast<float>(atof(pSensor->last_value.c_str())));
	}
	else if (
		(szUnit == "w")
		|| (szUnit == "kw")
		)
	{
		devType = pTypeUsage;
		subType = sTypeElectric;

		float fUsage = static_cast<float>(atof(pSensor->last_value.c_str()));

		if (szUnit == "kw")
			fUsage *= 1000.F;

		if (fUsage < -1000000)
		{
			//Way too negative, probably a bug in the sensor
			return false;
		}

		sValue = std_format("%.3f", fUsage);

		// Trigger an extra update for the energy counters that use this Watt value
		// (a device can have a counter for the used and one for the returned energy)
		std::vector<_tMQTTASensor*> kWhSensors;
		auto ittDevice = m_discovered_devices.find(pSensor->device_identifiers);
		if (ittDevice != m_discovered_devices.end())
		{
			for (const auto& ittSensorID : ittDevice->second.sensor_ids)
			{
				auto ittSensor = m_discovered_sensors.find(ittSensorID.first);
				if (ittSensor == m_discovered_sensors.end())
					continue;
				_tMQTTASensor* pkWhSensor = &ittSensor->second;
				std::string szkWhUnit = utf8_to_string(pkWhSensor->unit_of_measurement);
				stdlower(szkWhUnit);
				if (
					((szkWhUnit == "kwh") || (szkWhUnit == "wh") || (szkWhUnit == "wm"))
					&& (pkWhSensor->component_type == "sensor")
					&& (pkWhSensor->last_received != 0)
					&& (!pkWhSensor->last_value.empty())
					&& (get_auto_discovery_sensor_WATT_unit(pkWhSensor) == pSensor)
					)
					kWhSensors.push_back(pkWhSensor);
			}
		}
		for (auto pkWhSensor : kWhSensors)
		{
			mosquitto_message xmessage;
			xmessage.retain = false;
			handle_auto_discovery_sensor(pkWhSensor, &xmessage);
		}
	}
	else if (
		(szUnit == "kwh")
		|| (szUnit == "wh")
		|| (szUnit == "wm")
		)
	{
		if (pSensor->last_value.empty())
			return false;

		devType = pTypeGeneral;
		subType = sTypeKwh;

		double multiply = 1000.0F;

		if (szUnit == "wh")
			multiply = 1.0;
		else if (szUnit == "wm")
			multiply = 1.0 / 60.0;

		// "total" may go down (a net meter), "total_increasing" only goes up; both can be reset by a restart
		const bool bMayDecrease = (pSensor->state_class == "total");

		double dkWh = atof(pSensor->last_value.c_str());

		if (bMayDecrease || (pSensor->state_class == "total_increasing"))
		{
			// CounterHelper always works in kWh. Convert to kWh regardless of the sensor's
			// native unit before passing in, then convert the combined total back.
			// (For kWh sensors multiply=1000, so the round-trip is a no-op.)
			if (pSensor->counted_seq != pSensor->value_seq)
			{
				const double dkWh_kwh = dkWh * multiply / 1000.0;
				CounterHelper& helper = m_kwh_counter_helper[pSensor->unique_id];
				helper.SetMayDecrease(bMayDecrease);
				pSensor->counted_total = pSensor->bValueRetained
					? helper.PeekTotalCounter(this, pSensor->unique_id, 1, dkWh_kwh)
					: helper.CheckTotalCounter(this, pSensor->unique_id, 1, dkWh_kwh);
				pSensor->counted_seq = pSensor->value_seq;
			}
			dkWh = pSensor->counted_total * 1000.0 / multiply;
		}
		else if (dkWh == 0)
		{
			// a meter that restarts can report 0 for a while: keep the total we have
			auto result = m_sql.safe_query("SELECT sValue FROM DeviceStatus WHERE (HardwareID==%d) AND (DeviceID=='%q') AND (Unit==%d) AND (Type==%d) AND (SubType==%d)",
				m_HwdID, pSensor->unique_id.c_str(), pSensor->devUnit, devType, subType);
			if (!result.empty())
			{
				const size_t pos = result[0][0].find(';');
				if (pos != std::string::npos)
					dkWh = atof(result[0][0].c_str() + pos + 1) / multiply;
			}
		}
		pSensor->prev_value = dkWh;
		double dUsage = 0;
		_tMQTTASensor* pWattSensor = get_auto_discovery_sensor_WATT_unit(pSensor);
		if (pWattSensor && pWattSensor->last_received != 0)
		{
			dUsage = atof(pWattSensor->sValue.c_str());
			if (!IsReturnedEnergySensor(pWattSensor->unique_id, pWattSensor->name))
			{
				//One power sensor for both directions, negative is returned (like Shelly)
				if (IsReturnedEnergySensor(pSensor->unique_id, pSensor->name))
					dUsage = (dUsage < 0) ? -dUsage : 0;
				else if ((dUsage < 0) && HaveReturnedEnergySensor(pSensor))
					dUsage = 0;
			}
		}
		sValue = std_format("%.3f;%.3f", dUsage, dkWh * multiply);
	}
	else if (
		(szUnit == "lx")
		|| (szUnit == "lux")
		|| (pSensor->state_topic.find("illuminance_lux") != std::string::npos)
		)
	{
		devType = pTypeLux;
		subType = sTypeLux;
		sValue = std_format("%.0f", static_cast<float>(atof(pSensor->last_value.c_str())));
	}
	/*
	*	//our distance sensor is in meters or inches
		else if (szUnit == "m")
		{
			devType = pTypeGeneral;
			subType = sTypeDistance;
			sValue = std_format("%.1f", static_cast<float>(atof(pSensor->last_value.c_str())) * 100.0F);
		}
	*/
	else if (szUnit == "cm")
	{
		devType = pTypeGeneral;
		subType = sTypeDistance;
		sValue = std_format("%.1f", static_cast<float>(atof(pSensor->last_value.c_str())));
	}

	else if (
		(szUnit == "l")
		|| (szUnit == "liter")
		)
	{
		if (
			(pSensor->icon.find("counter-inc") != std::string::npos)
			|| (pSensor->icon.find("pulse") != std::string::npos)
			)
		{
			devType = pTypeGeneral;
			subType = sTypeCounterIncremental;
			sValue = pSensor->last_value;
		}
		else
		{
			devType = pTypeRFXMeter;
			subType = sTypeRFXMeterCount;
			double counter = atof(pSensor->last_value.c_str());
			//gizmocuz: should test and implement the helper function
			//counter = m_kwh_counter_helper[pSensor->unique_id].CheckTotalCounter(this, pSensor->unique_id, 0, counter);
			sValue = std_format("%lu", static_cast<int>(counter * 1000.0));
		}
	}
	else if (
		(szUnit == "l/hr")
		|| (szUnit == "l/min")
		)
	{
		devType = pTypeGeneral;
		subType = sTypeWaterflow;

		float fDivision = 1; //our sensor is in Liters / minute
		if (szUnit == "l/hr")
			fDivision = 60.0F;
		sValue = std_format("%.2f", static_cast<float>(atof(pSensor->last_value.c_str())) / fDivision);
	}
	else if (
		(szUnit == "db")
		|| (szUnit == "dba")
		)
	{
		devType = pTypeGeneral;
		subType = sTypeSoundLevel;
		sValue = std_format("%d", atoi(pSensor->last_value.c_str()));
	}
	else if (szUnit == "text")
	{
		devType = pTypeGeneral;
		subType = sTypeTextStatus;
		sValue = pSensor->last_value;
	}
	else if (szUnit == "variable")
	{
		std::string errorMessage;
		_eUsrVariableType varType = USERVARTYPE_STRING;
		if (is_number(pSensor->last_value))
			varType = USERVARTYPE_FLOAT;
		m_sql.AddUserVariableEx(pSensor->name, varType, pSensor->last_value, true, errorMessage);
		return false;
	}
	else if (
		(szUnit == "m³")
		|| (szUnit == "m\xB3")
		|| (szUnit == "cubic meters")
		|| (szUnit == "counter")
		)
	{
		if (
			(pSensor->icon.find("counter-inc") != std::string::npos)
			|| (pSensor->icon.find("pulse") != std::string::npos)
			)
		{
			devType = pTypeGeneral;
			subType = sTypeCounterIncremental;
			sValue = pSensor->last_value;
		}
		else if (pSensor->icon.find("water") != std::string::npos)
		{
			devType = pTypeRAIN;
			subType = sTypeRAIN3;
			float TotalRain = static_cast<float>(atof(pSensor->last_value.c_str()));
			int Rainrate = 0;

			_tMQTTASensor* pRainRateSensor = get_auto_discovery_sensor_unit(pSensor, "mm/h");
			if (pRainRateSensor)
			{
				if (pRainRateSensor->last_received != 0)
				{
					Rainrate = atoi(pRainRateSensor->last_value.c_str());
				}
			}

			sValue = std_format("%d;%.1f", Rainrate, TotalRain * 1000.0F);
		}
		else if (
			(pSensor->icon.find("gas") != std::string::npos)
			|| (pSensor->device_class == "gas")
			)
		{
			devType = pTypeP1Gas;
			subType = sTypeP1Gas;
			float TotalGas = static_cast<float>(atof(pSensor->last_value.c_str()));
			sValue = std_format("%.0f", TotalGas * 1000.0F);
		}
		else if (
			(szUnit == "pulses")
			|| (pSensor->icon.find("pulse") != std::string::npos)
			)
		{
			devType = pTypeGeneral;
			subType = sTypeCounterIncremental;
			sValue = pSensor->last_value;
		}
		else
		{
			devType = pTypeRFXMeter;
			subType = sTypeRFXMeterCount;
			sValue = pSensor->last_value;
		}
	}
	else if (
		(szUnit == "mm/h")
		|| ((szUnit == "mm") && (pSensor->icon == "mdi:weather-rainy"))
		)
	{
		_tMQTTASensor* pRainSensor = get_auto_discovery_sensor_unit(pSensor, "cubic meters");
		if (!pRainSensor)
			pRainSensor = get_auto_discovery_sensor_unit(pSensor, "m³");
		if (pRainSensor)
		{
			if (pRainSensor->last_received != 0)
			{
				float TotalRain = static_cast<float>(atof(pRainSensor->last_value.c_str()));
				int Rainrate = atoi(pSensor->last_value.c_str());

				pRainSensor->sValue = std_format("%d;%.1f", Rainrate, TotalRain * 1000.0F);
				mosquitto_message xmessage;
				xmessage.retain = false;
				handle_auto_discovery_sensor(pRainSensor, &xmessage);
			}
		}
		devType = pTypeGeneral;
		subType = sTypeCustom;
		szOptions = pSensor->unit_of_measurement;
		sValue = pSensor->last_value;
	}
	else if (pSensor->device_class == "illuminance")
	{
		devType = pTypeLux;
		subType = sTypeLux;
		sValue = pSensor->last_value;
	}
	else if (
		(szUnit == "°c")
		|| (szUnit == "\xB0" "c")
		|| (szUnit == "c")
		|| (szUnit == "?c")
		|| (
			// The name/topic hints only apply when the entity is not clearly a percentage or a
			// humidity value, so a humidity entity on a device whose name (and therefore its
			// state topic) contains the word "temperature" is not classified as a temperature.
			(szUnit != "%")
			&& (pSensor->device_class.find("humidity") == std::string::npos)
			&& (
				(pSensor->object_id == "temperature")
				|| (pSensor->value_template.find("temperature") != std::string::npos)
				|| (pSensor->state_topic.find("temperature") != std::string::npos)
				)
			)
		)
	{
		devType = pTypeTEMP;
		subType = sTypeTEMP1;

		double temp = static_cast<float>(atof(pSensor->last_value.c_str()));

		if (
			(szUnit == "°f")
			|| (szUnit == "\xB0" "f")
			|| (szUnit == "f")
			|| (szUnit == "?f")
			)
		{
			temp = ConvertToCelsius(temp);
		}

		//Calibration (Calibration tab AddjValue) is now applied centrally by CSQLHelper::UpdateValueInt.
		sValue = std_format("%.2f", temp);
	}
	else if (szUnit == "%")
	{
		if (
			(pSensor->object_id.find("humidity") != std::string::npos)
			|| (pSensor->device_class.find("humidity") != std::string::npos)
			|| (pSensor->state_topic.find("humidity") != std::string::npos)
			|| (pSensor->unique_id.find("humidity") != std::string::npos)
			|| (pSensor->value_template.find("humidity") != std::string::npos)
			)
		{
			devType = pTypeHUM;
			subType = sTypeHUM2;
			nValue = atoi(pSensor->last_value.c_str());
			sValue = std_format("%d", Get_Humidity_Level(pSensor->nValue));
		}
		else
		{
			devType = pTypeGeneral;
			subType = sTypePercentage;
			szOptions = pSensor->unit_of_measurement;
			sValue = pSensor->last_value;
		}
	}

	/*
		else if (pSensor->state_class == "total_increasing")
		{
			devType = pTypeRFXMeter;
			subType = sTypeRFXMeterCount;
			sValue = pSensor->last_value;
		}
	*/
	else
	{
		devType = pTypeGeneral;
		subType = sTypeCustom;
		szOptions = pSensor->unit_of_measurement;
		sValue = pSensor->last_value;
	}

	if ((devType == pTypeGeneral) && (subType == sTypeCustom) && pSensor->szOptions.empty())
		szOptions = "??";
	return true;
}

MQTTAutoDiscover::_tMQTTASensor* MQTTAutoDiscover::get_auto_discovery_sensor_unit(const _tMQTTASensor* pSensor, const std::string& szMeasurementUnit)
{
	//Retrieved sensor from same device with specified measurement unit
	_tMQTTADevice* pDevice = &m_discovered_devices[pSensor->device_identifiers];
	if (pDevice == nullptr)
		return nullptr; //device not found!?

	int iUIDMatch = -1;
	_tMQTTASensor* pDeviceSensor = nullptr;

	// Check for the correct sensor with the largest match in the UID
	for (const auto ittSensorID : pDevice->sensor_ids)
	{
		if (m_discovered_sensors.find(ittSensorID.first) != m_discovered_sensors.end())
		{
			_tMQTTASensor* pTmpDeviceSensor = &m_discovered_sensors[ittSensorID.first];

			if (
				(pTmpDeviceSensor->component_type != "sensor")
				|| (std_ends_with(pTmpDeviceSensor->object_id, "_min"))
				|| (std_ends_with(pTmpDeviceSensor->object_id, "_max"))
				|| (pTmpDeviceSensor->object_id.find("min_") == 0)
				|| (pTmpDeviceSensor->object_id.find("max_") == 0)
				|| (pTmpDeviceSensor->object_id.find("sensitivity") != std::string::npos)
				|| (pTmpDeviceSensor->object_id.find("alarm") != std::string::npos)
				)
				continue; //ignore sensor

			if (szMeasurementUnit == "w")
			{
				//some devices have multiple power sensors, we need to find the correct one
				//for instance power_a, power_b, power_c
				if (
					(pTmpDeviceSensor->object_id.find("power_a") == 0)
					|| (pTmpDeviceSensor->object_id.find("power_b") == 0)
					|| (pTmpDeviceSensor->object_id.find("power_c") == 0)
					)
					continue; //ignore these sensors
			}

			std::string szUnit = utf8_to_string(pTmpDeviceSensor->unit_of_measurement);
			stdlower(szUnit);

			if (szUnit == szMeasurementUnit)
			{
				if (pSensor->unique_id == pTmpDeviceSensor->unique_id)
					return pTmpDeviceSensor;

				// Check the "match length" of the UID of the DEVICE with the UID of the SENSOR to get the correct subdevice in case the are multiple
				auto ittUnID1 = pSensor->unique_id.begin();
				auto ittUnID2 = pTmpDeviceSensor->unique_id.begin();
				size_t iTlen = (pSensor->unique_id.size() < pTmpDeviceSensor->unique_id.size()) ? pSensor->unique_id.size() : pTmpDeviceSensor->unique_id.size();
				for (int i = 1; i < (int)iTlen; ++i)
				{
					if (*++ittUnID1 != *++ittUnID2)
					{
						// In case of a longer matching string we assume this is a better sensor to use.
						if (i > iUIDMatch)
						{
							iUIDMatch = i;
							pDeviceSensor = pTmpDeviceSensor;
						}
						break;
					}
				}
			}
		}
	}
	return pDeviceSensor;
}

static bool IsDerivedStandaloneSensor(const std::string& object_id, const std::string& unique_id)
{
	// dew_point (degrees, otherwise counted as a second temperature) and vpd / vapour pressure
	// deficit (kPa, otherwise counted as a barometer) are derived values, not part of the real
	// temp/hum/baro combination. They must not block the temperature+humidity merge, must not be
	// picked as the combined device's temperature/pressure source, and should become standalone.
	auto has = [](const std::string& s) {
		return (s.find("dew_point") != std::string::npos) || (s.find("dewpoint") != std::string::npos) || (s.find("vpd") != std::string::npos);
	};
	return has(object_id) || has(unique_id);
}

MQTTAutoDiscover::_tMQTTASensor* MQTTAutoDiscover::get_auto_discovery_sensor_unit(const _tMQTTASensor* pSensor, const uint8_t devType, const int subType, const int devUnit)
{
	//Retrieved sensor from same device with specified device type/subtype/unit
	_tMQTTADevice* pDevice = &m_discovered_devices[pSensor->device_identifiers];
	if (pDevice == nullptr)
		return nullptr; //device not found!?

	for (const auto ittSensorID : pDevice->sensor_ids)
	{
		if (m_discovered_sensors.find(ittSensorID.first) != m_discovered_sensors.end())
		{
			_tMQTTASensor* pDeviceSensor = &m_discovered_sensors[ittSensorID.first];

			if (
				(pDeviceSensor->component_type != "sensor")
				|| (std_ends_with(pDeviceSensor->object_id, "_min"))
				|| (std_ends_with(pDeviceSensor->object_id, "_max"))
				|| (pDeviceSensor->object_id.find("min_") == 0)
				|| (pDeviceSensor->object_id.find("max_") == 0)
				|| (pDeviceSensor->object_id.find("sensitivity") != std::string::npos)
				|| (pDeviceSensor->object_id.find("alarm") != std::string::npos)
				|| IsDerivedStandaloneSensor(pDeviceSensor->object_id, pDeviceSensor->unique_id)
				)
				continue; //ignore sensor

			uint8_t devsensor_devType, devsensor_subType;
			std::string szOptions;
			int nValue = 0;
			std::string sValue;

			if (!GuessSensorTypeValue(pDeviceSensor, devsensor_devType, devsensor_subType, szOptions, nValue, sValue))
				return nullptr;

			if (devsensor_devType == devType)
			{
				if ((devsensor_subType == subType) || (subType == -1))
				{
					if ((pDeviceSensor->devUnit == devUnit) || (devUnit == -1))
					{
						return pDeviceSensor;
					}
				}
			}
		}
	}
	return nullptr;
}

//This is a special routine that first tries to return the value of COMMAND_CLASS_SENSOR_MULTILEVEL else from COMMAND_CLASS_METER for ZWave nodes
MQTTAutoDiscover::_tMQTTASensor* MQTTAutoDiscover::get_auto_discovery_sensor_WATT_unit(const _tMQTTASensor* pSensor)
{
	//Retrieved sensor from same device with specified measurement unit
	_tMQTTADevice* pDevice = &m_discovered_devices[pSensor->device_identifiers];
	if (pDevice == nullptr)
		return nullptr; //device not found!?

	if (pSensor->unique_id.find("zwave") != 0)
	{
		//not ZWave
		_tMQTTASensor* pSensorReturn = get_auto_discovery_sensor_unit(pSensor, "w");
		if (pSensorReturn == nullptr)
			pSensorReturn = get_auto_discovery_sensor_unit(pSensor, "kw");
		return pSensorReturn;
	}

	std::vector<std::string> strarraySensor;
	StringSplit(pSensor->unique_id, "-", strarraySensor);

	_tMQTTASensor* pSensor2Return = nullptr;

	// Check for the correct sensor with the largest match in the UID
	for (const auto ittSensorID : pDevice->sensor_ids)
	{
		//if (m_discovered_sensors.find(ittSensorID.first) != m_discovered_sensors.end())
		{
			_tMQTTASensor* pTmpDeviceSensor = &m_discovered_sensors[ittSensorID.first];

			std::string szUnit = utf8_to_string(pTmpDeviceSensor->unit_of_measurement);
			stdlower(szUnit);

			if ((szUnit == "w") || (szUnit == "kw"))
			{
				if (pSensor->unique_id == pTmpDeviceSensor->unique_id)
					return pTmpDeviceSensor; //non-zwave?

				std::vector<std::string> strarrayTmp;
				StringSplit(pTmpDeviceSensor->unique_id, "-", strarrayTmp);
				if (strarrayTmp.size() < 4)
					continue; //not interested

				if (
					(strarrayTmp[0] == strarraySensor[0])
					&& (strarrayTmp[2] == strarraySensor[2])
					)
				{
					if (
						(pSensor2Return == nullptr)
						|| (strarrayTmp[1] == "49") //zwavejs2mqtt
						|| (strarrayTmp[3] == "49") //zwave-js-ui
						)
						pSensor2Return = pTmpDeviceSensor;
				}
			}
		}
	}
	return pSensor2Return;
}


void MQTTAutoDiscover::handle_auto_discovery_battery(_tMQTTASensor* pSensor, const struct mosquitto_message* message)
{
	if (pSensor->last_value.empty())
		return;

	int iLevel = 100;

	if (is_number(pSensor->last_value))
	{
		iLevel = atoi(pSensor->last_value.c_str());
	}
	else
	{
		//could be a boolean isLow indicator (dead path for zwave-js-ui, which sends isLow as a binary_sensor)
		if (pSensor->last_value == "true")
			iLevel = 0;
	}

	//Update the in-memory battery level for every sensor of this node, and collect the distinct
	//DeviceID forms its device rows use (standalone = unique_id, combined temp/hum/baro =
	//device_identifiers) so all of the node's rows can be updated in a single statement.
	std::set<std::string> deviceIDs;
	for (auto& itt : m_discovered_sensors)
	{
		_tMQTTASensor* pDevSensor = &itt.second;
		if (pDevSensor->device_identifiers == pSensor->device_identifiers)
		{
			pDevSensor->BatteryLevel = iLevel;
			deviceIDs.insert(pDevSensor->unique_id);
		}
	}
	deviceIDs.insert(pSensor->device_identifiers);

	//Build a quoted, comma-separated IN() list. DeviceIDs come from the broker, so escape each as
	//a SQL string literal (double any single quote) before embedding.
	std::string inList;
	for (const auto& id : deviceIDs)
	{
		if (!inList.empty())
			inList += ",";
		inList += "'";
		for (const char c : id)
		{
			if (c == '\'')
				inList += '\'';
			inList += c;
		}
		inList += "'";
	}

	//Persist the new battery level to every already-created device row of this node, so all of the
	//node's devices show the current battery immediately instead of lazily updating only when each
	//device next emits state. First select just the rows that will actually change (none in steady
	//state, so this is a cheap indexed no-op), then update them in one statement and refresh the
	//event system for exactly those rows. We touch BatteryLevel only (never nValue/sValue), so this
	//does not trigger scenes/scripts.
	std::vector<std::vector<std::string> > results = m_sql.safe_query(
		"SELECT ID FROM DeviceStatus WHERE (HardwareID==%d) AND (BatteryLevel<>%d) AND (DeviceID IN (%s))",
		m_HwdID, iLevel, inList.c_str());
	if (results.empty())
		return;

	m_sql.safe_query(
		"UPDATE DeviceStatus SET BatteryLevel=%d WHERE (HardwareID==%d) AND (BatteryLevel<>%d) AND (DeviceID IN (%s))",
		iLevel, m_HwdID, iLevel, inList.c_str());

	for (const auto& sd : results)
	{
		uint64_t rowID = std::stoull(sd[0]);
		m_mainworker.m_eventsystem.UpdateBatteryLevel(rowID, (unsigned char)iLevel);
	}
}

void MQTTAutoDiscover::handle_auto_discovery_number(_tMQTTASensor* pSensor, const struct mosquitto_message* message)
{
	if (!pSensor->bEnabled_by_default)
		return;
	// A 'number' marked as a configuration or diagnostic entity is a tuning knob, not primary device
	// state (Home Assistant hides these behind the device's settings). Keep those in the gateway
	// Configuration page only and do not create a Domoticz device for them. A plain 'number' with no
	// entity_category is a primary, controllable value (for example a TRV valve position), so it is
	// exposed as a settable Setpoint device below.
	if ((pSensor->entity_category == "config") || (pSensor->entity_category == "diagnostic"))
		return;
	if (pSensor->command_topic.empty())
		return; //not settable, nothing to control
	if (pSensor->last_value.empty())
		return;
	if (!is_number(pSensor->last_value))
		return;

	double dValue = atof(pSensor->last_value.c_str());

	pSensor->nValue = 0;
	pSensor->sValue = std_format("%g", dValue);
	pSensor->devType = pTypeSetpoint;
	pSensor->subType = sTypeSetpoint;

	const uint8_t Unit = 1;
	std::vector<std::vector<std::string>> result = m_sql.safe_query(
		"SELECT ID, Name, sValue FROM DeviceStatus WHERE (HardwareID==%d) AND (DeviceID=='%q') AND (Unit==%d) AND (Type==%d) AND (Subtype==%d)",
		m_HwdID, pSensor->unique_id.c_str(), Unit, pSensor->devType, pSensor->subType);
	if (result.empty())
	{
		// Insert
		if (!m_sql.m_bAcceptNewHardware)
		{
			Log(LOG_NORM, "Accept new hardware disabled. Ignoring new sensor %s", pSensor->name.c_str());
			return;
		}
		int iUsed = (m_bEnableNewDevicesByDefault && pSensor->bEnabled_by_default) ? 1 : 0;
		m_sql.safe_query("INSERT INTO DeviceStatus (HardwareID, OrgHardwareID, DeviceID, Unit, Type, SubType, SignalLevel, BatteryLevel, Name, Used, nValue, sValue) "
			"VALUES (%d, %d, '%q', %d, %d, %d, %d, %d, '%q', %d, %d, '%q')",
			m_HwdID, 0, pSensor->unique_id.c_str(), Unit, pSensor->devType, pSensor->subType, pSensor->SignalLevel, pSensor->BatteryLevel, pSensor->name.c_str(), iUsed,
			pSensor->nValue, pSensor->sValue.c_str());
		result = m_sql.safe_query("SELECT ID FROM DeviceStatus WHERE (HardwareID==%d) AND (DeviceID=='%q') AND (Unit==%d) AND (Type==%d) AND (Subtype==%d)",
			m_HwdID, pSensor->unique_id.c_str(), Unit, pSensor->devType, pSensor->subType);
		if (result.empty())
			return;
		// The options string is ';'/':' delimited, so a unit carrying those characters would corrupt it.
		std::string szUnit;
		for (char c : pSensor->unit_of_measurement)
			if ((c != ';') && (c != ':'))
				szUnit += c;
		std::string new_options = std_format("ValueStep:%g;ValueMin:%g;ValueMax:%g;ValueUnit:%s;",
			pSensor->number_step, pSensor->number_min, pSensor->number_max, szUnit.c_str());
		uint64_t ullidx = std::stoull(result[0][0]);
		m_sql.SetDeviceOptions(ullidx, m_sql.BuildDeviceOptions(new_options, false));
	}
	else
	{
		// Update
		std::string sName = result[0][1];
		std::string old_value = result[0][2];
		if (old_value != pSensor->sValue)
			UpdateValueInt(m_HwdID, pSensor->unique_id.c_str(), Unit, pSensor->devType, pSensor->subType, pSensor->SignalLevel, pSensor->BatteryLevel,
				pSensor->nValue, pSensor->sValue.c_str(), sName);
		else
			m_sql.UpdateLastUpdate(result[0][0]);
	}
}

bool MQTTAutoDiscover::HaveSingleTempHumBaro(const std::string& device_identifiers)
{
	//check if device has only one temp/hum/baro sensor
	int nTemp = 0;
	int nHum = 0;
	int nBaro = 0;

	auto pDevice = m_discovered_devices.find(device_identifiers);
	if (pDevice == m_discovered_devices.end())
		return false; //not discovered yet!?

	for (const auto ittSensorID : pDevice->second.sensor_ids)
	{
		auto pSensorBase = m_discovered_sensors.find(ittSensorID.first);
		if (pSensorBase == m_discovered_sensors.end())
			continue;

		_tMQTTASensor* pSensor = &pSensorBase->second;
		if (pSensor->component_type == "number")
			continue; //ignore number sensors
		if (IsDerivedStandaloneSensor(pSensor->object_id, pSensor->unique_id))
			continue; //dew_point/vpd are derived values, not part of the temp/hum/baro combination

		uint8_t devType, subType;
		std::string szOptions, sValue;
		int nValue;

		if (!GuessSensorTypeValue(pSensor, devType, subType, szOptions, nValue, sValue))
			continue;

		if (
			(devType == pTypeTEMP)
			&& (subType == sTypeTEMP1)
			)
		{
			nTemp++;
		}
		else if (
			(devType == pTypeHUM)
			&& (subType == sTypeHUM2)
			)
		{
			nHum++;
		}
		else if (
			(devType == pTypeGeneral)
			&& (subType == sTypeBaro)
			)
		{
			nBaro++;
		}
	}

	return ((nTemp <= 1) && (nHum <= 1) && (nBaro <= 1));
}

void MQTTAutoDiscover::handle_auto_discovery_sensor(_tMQTTASensor* pSensor, const struct mosquitto_message* message)
{
	if (
		(pSensor->value_template == "action")
		|| (pSensor->value_template == "click")
		|| (pSensor->object_id.find("scene_state_scene") != std::string::npos)
		|| (pSensor->object_id == "action")
		)
	{
		//Scene
		if (pSensor->last_value == "wakeup")
			return;

		InsertUpdateSwitch(pSensor);
		return;
	}

	if (
		(pSensor->object_id == "battery")
		|| (pSensor->object_id == "battery_low")
		|| (pSensor->object_id == "battery_level")
		)
	{
		//A battery diagnostic entity of the node: absorb it into the node's battery level
		//indicator instead of creating a standalone device
		handle_auto_discovery_battery(pSensor, message);
		return;
	}
	if (
		(pSensor->device_class == "battery")
		&& (pSensor->entity_category == "diagnostic")
		&& is_number(pSensor->last_value)
		)
	{
		//Also detect a battery percentage by the standard discovery markers, so it is not tied to a
		//specific object_id naming. Restricted to numeric values; the main dispatch routes only
		//component_type "sensor" here, so the isLow binary_sensor (which also carries device_class
		//"battery") is not routed to this percentage path.
		//entity_category "diagnostic" is what bridges set on the battery entity of a battery powered
		//node. Without it the sensor is the node's primary state instead: home energy storage systems
		//(inverters, Zendure, EcoFlow, ...) report their state of charge with device_class "battery"
		//while running on mains, and that charge level is not a battery level of the node.
		//Keep the sensor as a standalone device as well, so the node's own charge level stays visible.
		handle_auto_discovery_battery(pSensor, message);
	}

	if (
		(std_ends_with(pSensor->object_id, "_min"))
		|| (std_ends_with(pSensor->object_id, "_max"))
		|| (pSensor->object_id.find("min_") == 0)
		|| (pSensor->object_id.find("max_") == 0)
		|| (pSensor->object_id.find("sensitivity") != std::string::npos)
		|| (pSensor->object_id.find("alarm") != std::string::npos)
		)
	{
		//this is probably a configuration value that is specified as a sensor (it should not be here)
		return;
	}

	std::string szUnit = utf8_to_string(pSensor->unit_of_measurement);
	if (szUnit == "dBm")
	{
		// probably WIFI strength, should be handled differently and used as signal strength
		return;
	}

	pSensor->devUnit = 1;
	bool bIsTemp = false;
	bool bIsHum = false;
	bool bIsBaro = false;

	if (!GuessSensorTypeValue(pSensor, pSensor->devType, pSensor->subType, pSensor->szOptions, pSensor->nValue, pSensor->sValue))
		return;

	if (
		(pSensor->devType == pTypeGeneral)
		&& (pSensor->subType == sTypeTextStatus)
		)
	{
		if (pSensor->object_id == "learned_ir_code")
		{
			pSensor->devType = pTypeGeneralSwitch;
			pSensor->subType = sSwitchGeneralSwitch;
			handle_auto_discovery_ir_code(pSensor);
		}
		else
			handle_auto_discovery_text(pSensor, message);
		return;
	}

	if (
		(pSensor->devType == pTypeTEMP)
		&& (pSensor->subType == sTypeTEMP1)
		)
	{
		bIsTemp = true;
	}
	else if (
		(pSensor->devType == pTypeHUM)
		&& (pSensor->subType == sTypeHUM2)
		)
	{
		bIsHum = true;
	}
	else if (
		(pSensor->devType == pTypeGeneral)
		&& (pSensor->subType == sTypeBaro)
		)
	{
		bIsBaro = true;
	}

	if (bIsTemp || bIsHum || bIsBaro)
	{
		if (m_discovered_devices.find(pSensor->device_identifiers) == m_discovered_devices.end())
			return; //not discovered yet!?

		std::string szDeviceID = pSensor->device_identifiers;
		std::string sDeviceName = m_discovered_devices[pSensor->device_identifiers].name;

		int nValue = 0;
		std::string sValue;
		uint8_t devType = pSensor->devType;
		uint8_t subType = pSensor->subType;

		float temp = 0;
		int humidity = 0;
		float pressure = 0;

		_tMQTTASensor* pTempSensor = (bIsTemp) ? pSensor : nullptr;
		_tMQTTASensor* pHumSensor = (bIsHum) ? pSensor : nullptr;
		_tMQTTASensor* pBaroSensor = (bIsBaro) ? pSensor : nullptr;

		bool bTreatStandAlone = false;

		if (
			IsDerivedStandaloneSensor(pSensor->object_id, pSensor->unique_id)
			|| (pSensor->state_topic.find("Dew_point") != std::string::npos)
			)
		{
			//it's a standalone sensor
			bTreatStandAlone = true;
		}

		if (!HaveSingleTempHumBaro(pSensor->device_identifiers))
		{
			//we have multiple temperature, humidity and/or baro sensors, threat them all standalone
			bTreatStandAlone = true;
		}


		if (!bTreatStandAlone)
		{
			if (!pTempSensor)
				pTempSensor = get_auto_discovery_sensor_unit(pSensor, pTypeTEMP, sTypeTEMP1);
			if (!pHumSensor)
			{
				pHumSensor = get_auto_discovery_sensor_unit(pSensor, pTypeHUM, sTypeHUM2);
				if (pHumSensor != nullptr)
				{
					if (pHumSensor->last_received == 0)
					{
						if (pHumSensor->bIsNull)
						{
							//special case where sensors report it has temp+hum, but send 'null' as value
							pHumSensor = nullptr;
						}
					}
				}
			}
			if (!pBaroSensor)
				pBaroSensor = get_auto_discovery_sensor_unit(pSensor, pTypeGeneral, sTypeBaro);
		}

		if (pTempSensor)
			temp = static_cast<float>(atof(pTempSensor->sValue.c_str()));
		if (pHumSensor)
			humidity = pHumSensor->nValue;
		if (pBaroSensor)
		{
			pressure = static_cast<float>(atof(pBaroSensor->last_value.c_str()));
			if (pBaroSensor->unit_of_measurement == "kPa")
				pressure *= 10.0F;
		}

		if (pTempSensor && pHumSensor && pBaroSensor)
		{
			//Temp + Hum + Baro
			if (
				(pTempSensor->last_received == 0)
				|| (pHumSensor->last_received == 0)
				|| (pBaroSensor->last_received == 0)
				)
				return; //not all 3 received yet
			devType = pTypeTEMP_HUM_BARO;
			subType = sTypeTHBFloat;

			uint8_t nforecast = wsbaroforecast_some_clouds;
			if (pressure <= 980)
				nforecast = wsbaroforecast_heavy_rain;
			else if (pressure <= 995)
			{
				if (temp > 1)
					nforecast = wsbaroforecast_rain;
				else
					nforecast = wsbaroforecast_snow;
			}
			else if (pressure >= 1029)
				nforecast = wsbaroforecast_sunny;
			sValue = std_format("%.2f;%d;%d;%.1f;%d", temp, humidity, Get_Humidity_Level(humidity), pressure, nforecast);
		}
		else if (pTempSensor && pHumSensor)
		{
			//Temp + Hum
			if (
				(pTempSensor->last_received == 0)
				|| (pHumSensor->last_received == 0)
				)
				return; // not all 2 received yet
			devType = pTypeTEMP_HUM;
			subType = sTypeTH1;

			sValue = std_format("%.2f;%d;%d", temp, humidity, Get_Humidity_Level(humidity));
		}
		else
		{
			//No combination found, use original device parameters
			devType = pSensor->devType;
			subType = pSensor->subType;
			szDeviceID = pSensor->unique_id;
			sDeviceName = pSensor->name;

			nValue = pSensor->nValue;
			sValue = pSensor->sValue;
		}
		std::vector<std::vector<std::string>> result;
		result = m_sql.safe_query("SELECT ID, Name, nValue, sValue FROM DeviceStatus WHERE (HardwareID==%d) AND (DeviceID=='%q') AND (Unit == %d) AND (Type==%d) AND (Subtype==%d)",
			m_HwdID, szDeviceID.c_str(), 1, devType, subType);
		if (result.empty())
		{
			// Insert
			if (!m_sql.m_bAcceptNewHardware)
			{
				Log(LOG_NORM, "Accept new hardware disabled. Ignoring new sensor %s", sDeviceName.c_str());
				return;
			}
			int iUsed = (m_bEnableNewDevicesByDefault && pSensor->bEnabled_by_default) ? 1 : 0;
			m_sql.safe_query("INSERT INTO DeviceStatus (HardwareID, OrgHardwareID, DeviceID, Unit, Type, SubType, SignalLevel, BatteryLevel, Name, Used, nValue, sValue) "
				"VALUES (%d, %d, '%q', 1, %d, %d, %d, %d, '%q', %d, %d, '%q')",
				m_HwdID, 0, szDeviceID.c_str(), devType, subType, pSensor->SignalLevel, pSensor->BatteryLevel, sDeviceName.c_str(), iUsed, nValue, sValue.c_str());
		}
		else
		{
			// Update
			if (message->retain)
				return; // only update when a new value is received
			UpdateValueInt(m_HwdID, szDeviceID.c_str(), 1, devType, subType, pSensor->SignalLevel, pSensor->BatteryLevel, nValue, sValue.c_str(), result[0][1]);

			if (pTempSensor)
			{
				uint64_t DevRowIdx = std::stoull(result[0][0]);
				uint64_t tID = ((uint64_t)(m_HwdID & 0x7FFFFFFF) << 32) | (DevRowIdx & 0x7FFFFFFF);
				m_mainworker.m_trend_calculator[tID].AddValueAndReturnTendency(static_cast<double>(temp), _tTrendCalculator::TAVERAGE_TEMP);
			}
		}
	}
	else
	{
		std::vector<std::vector<std::string>> result;
		result = m_sql.safe_query("SELECT Name,nValue,sValue FROM DeviceStatus WHERE (HardwareID==%d) AND (DeviceID=='%q') AND (Unit == %d) AND (Type==%d) AND (Subtype==%d)", m_HwdID,
			pSensor->unique_id.c_str(), pSensor->devUnit, pSensor->devType, pSensor->subType);
		if (result.empty())
		{
			//Insert
			if (!m_sql.m_bAcceptNewHardware)
			{
				Log(LOG_NORM, "Accept new hardware disabled. Ignoring new sensor %s", pSensor->name.c_str());
				return;
			}

			int iUsed = (m_bEnableNewDevicesByDefault && pSensor->bEnabled_by_default) ? 1 : 0;
			uint8_t SwitchType = 0;

			if (
				(pSensor->devType == pTypeGeneral)
				&& (pSensor->subType == sTypeCounterIncremental)
				)
			{
				if (
					(szUnit == "l")
					|| (szUnit == "liter")
					)
					SwitchType = MTYPE_WATER;
			}
			m_sql.safe_query("INSERT INTO DeviceStatus (HardwareID, OrgHardwareID, DeviceID, Unit, Type, SubType, SwitchType, SignalLevel, BatteryLevel, Name, Used, Options, nValue, sValue) "
				"VALUES (%d, %d, '%q', %d, %d, %d, %d, %d, %d, '%q', %d, '1;%q', %d, '%q')",
				m_HwdID, 0, pSensor->unique_id.c_str(), pSensor->devUnit, pSensor->devType, pSensor->subType, SwitchType, pSensor->SignalLevel, pSensor->BatteryLevel, pSensor->name.c_str(), iUsed,
				pSensor->szOptions.c_str(), pSensor->nValue, pSensor->sValue.c_str());
		}
		else
		{
			//Update
			if (message->retain)
				return; //only update when a new value is received

			UpdateValueInt(m_HwdID, pSensor->unique_id.c_str(), pSensor->devUnit, pSensor->devType, pSensor->subType, pSensor->SignalLevel, pSensor->BatteryLevel, pSensor->nValue,
				pSensor->sValue.c_str(), result[0][0]);
		}
	}
}

void MQTTAutoDiscover::handle_auto_discovery_switch(_tMQTTASensor* pSensor, const struct mosquitto_message* message)
{
	InsertUpdateSwitch(pSensor);
}

void MQTTAutoDiscover::handle_auto_discovery_binary_sensor(_tMQTTASensor* pSensor, const struct mosquitto_message* message)
{
	//	if (pSensor->object_id.find("battery") != std::string::npos)
		//	return;
	InsertUpdateSwitch(pSensor);
}

void MQTTAutoDiscover::handle_auto_discovery_device_autiomation_sensor(_tMQTTASensor* pSensor, const struct mosquitto_message* message)
{
	std::string topic(message->topic);
	std::string qMessage = std::string((char*)message->payload, (char*)message->payload + message->payloadlen);

	_tMQTTASensor* pRealSensor = nullptr;

	bool bIsJSON = false;
	Json::Value root;
	if (pSensor->bIsJSON)
	{
		bool ret = ParseJSon(qMessage, root);
		if (ret)
		{
			bIsJSON = root.isObject();
		}
	}

	std::string szValue;
	if (!bIsJSON)
		szValue = qMessage;
	else
	{
		std::string szKey = "action";
		if (root[szKey].empty())
		{
			Log(LOG_ERROR, "Could not find '%s' in device_automation object (topic: %s, value: %s)", szKey.c_str(), topic.c_str(), qMessage.c_str());
			return;
		}
		szValue = root[szKey].asString();
	}

	if (
		(pSensor->state_topic == topic)
		&& (pSensor->component_type == "device_automation")
		&& (pSensor->payload_on == szValue)
		)
	{
		pSensor->last_value = szValue;
		InsertUpdateSwitch(pSensor);
	}
}

void MQTTAutoDiscover::handle_auto_discovery_button(_tMQTTASensor* pSensor, const struct mosquitto_message* message)
{
	InsertUpdateSwitch(pSensor);
}

void MQTTAutoDiscover::handle_auto_discovery_fan(_tMQTTASensor* pSensor, const struct mosquitto_message* message, const std::string& topic)
{
	//handle it as a switch/drimmer
	if (pSensor->preset_modes.empty())
	{
		InsertUpdateSwitch(pSensor);
		return;
	}

	// Create/update Selector device for preset_modes
	bool bValid = true;
	pSensor->devType = pTypeGeneralSwitch;
	pSensor->subType = sSwitchGeneralSwitch;
	int switchType = STYPE_Selector;

	bool bIsNewDevice = false;

	uint8_t unit = FAN_PRESET_UNIT; //preset mode

	std::vector<std::vector<std::string>> result;
	result = m_sql.safe_query("SELECT ID,Name,nValue,sValue,Options FROM DeviceStatus WHERE (HardwareID==%d) AND (DeviceID=='%q') AND (Type==%d) AND (SubType==%d) AND (Unit==%d)", m_HwdID, pSensor->unique_id.c_str(), pSensor->devType, pSensor->subType, unit);
	if (result.empty())
	{
		// New switch, add it to the system
		if (!m_sql.m_bAcceptNewHardware)
		{
			Log(LOG_NORM, "Accept new hardware disabled. Ignoring new sensor %s", pSensor->name.c_str());
			return;
		}
		bIsNewDevice = true;
		int iUsed = (m_bEnableNewDevicesByDefault && pSensor->bEnabled_by_default) ? 1 : 0;
		m_sql.safe_query("INSERT INTO DeviceStatus (HardwareID, OrgHardwareID, DeviceID, Unit, Type, SubType, switchType, SignalLevel, BatteryLevel, Name, Used, nValue, sValue) "
			"VALUES (%d, %d, '%q', %d, %d, %d, %d, %d, %d, '%q', %d, %d, '0')",
			m_HwdID, 0, pSensor->unique_id.c_str(), unit, pSensor->devType, pSensor->subType, switchType, pSensor->SignalLevel, pSensor->BatteryLevel, pSensor->name.c_str(), iUsed, 0);
		result = m_sql.safe_query("SELECT ID,Name,nValue,sValue,Options FROM DeviceStatus WHERE (HardwareID==%d) AND (DeviceID=='%q') AND (Type==%d) AND (SubType==%d) AND (Unit==%d)", m_HwdID, pSensor->unique_id.c_str(), pSensor->devType, pSensor->subType, unit);
		if (result.empty())
			return; // should not happen!
	}

	if (
		(pSensor->preset_mode_state_topic == topic)
		|| (bIsNewDevice)
		)
	{
		bool bIsJSON = false;
		Json::Value root;
		bool ret = ParseJSon(pSensor->last_value, root);
		if (ret)
		{
			bIsJSON = root.isObject();
		}

		std::string current_mode;
		if (
			(!pSensor->preset_mode_value_template.empty())
			&& (bIsJSON)
			)
		{
			bool isNull = false;
			current_mode = GetValueFromTemplate(root, pSensor->preset_mode_value_template, isNull);
			if (current_mode.empty() && !pSensor->fan_speed_names.empty() && !pSensor->percentage_value_template.empty())
			{
				//No preset active: show the named speed, which shares this selector
				bool isSpeedNull = false;
				std::string szSpeed = GetValueFromTemplate(root, pSensor->percentage_value_template, isSpeedNull);
				if (is_number(szSpeed))
				{
					auto itt = pSensor->fan_speed_names.find(atoi(szSpeed.c_str()));
					if (itt != pSensor->fan_speed_names.end())
					{
						current_mode = itt->second;
						isNull = false;
					}
				}
			}
			if ((pSensor->preset_mode_state_topic == topic) && current_mode.empty() && !isNull)
			{
				Log(LOG_ERROR, "Climate device no idea how to interpret preset_mode_state value (%s)", pSensor->unique_id.c_str());
				bValid = false;
			}
		}
		else
			current_mode = pSensor->last_value;

		if (bValid)
		{
			std::string szIdx = result[0][0];
			uint64_t DevRowIdx = std::stoull(szIdx);
			std::string szDeviceName = result[0][1];
			int nValue = atoi(result[0][2].c_str());
			std::string sValue = result[0][3];
			std::string sOptions = result[0][4];

			int iActualIndex = current_mode.empty() ? 0 : -1;

			// Build switch options
			int iValueIndex = 0;
			std::string tmpOptionString;
			for (const auto& ittOptions : pSensor->preset_modes)
			{
				if (ittOptions == current_mode)
					iActualIndex = iValueIndex;
				if (!tmpOptionString.empty())
					tmpOptionString += "|";
				tmpOptionString += ittOptions;
				iValueIndex += 10;
			}

			if (iActualIndex == -1)
			{
				Log(LOG_ERROR, "Climate device invalid/unknown preset_mode received! (%s: %s)", pSensor->unique_id.c_str(), current_mode.c_str());
				bValid = false;
			}

			if (bValid)
			{
				std::map<std::string, std::string> optionsMap;
				optionsMap["SelectorStyle"] = "0";
				optionsMap["LevelOffHidden"] = "false";
				optionsMap["LevelNames"] = tmpOptionString;

				std::string newOptions = m_sql.FormatDeviceOptions(optionsMap);
				if (newOptions != sOptions)
					m_sql.SetDeviceOptions(DevRowIdx, optionsMap);

				pSensor->nValue = (iActualIndex == 0) ? 0 : 2;
				pSensor->sValue = std_format("%d", iActualIndex);

				if ((pSensor->nValue != nValue) || (pSensor->sValue != sValue))
				{
					UpdateValueInt(m_HwdID, pSensor->unique_id.c_str(), unit, pSensor->devType, pSensor->subType, pSensor->SignalLevel, pSensor->BatteryLevel, pSensor->nValue,
						pSensor->sValue.c_str(), szDeviceName);
				}
			}
		}
	}
}

void MQTTAutoDiscover::handle_auto_discovery_light(_tMQTTASensor* pSensor, const struct mosquitto_message* message)
{
	InsertUpdateSwitch(pSensor);
}

void MQTTAutoDiscover::handle_auto_discovery_lock(_tMQTTASensor* pSensor, const struct mosquitto_message* message)
{
	InsertUpdateSwitch(pSensor);
}

void MQTTAutoDiscover::handle_auto_discovery_cover(_tMQTTASensor* pSensor, const struct mosquitto_message* message)
{
	InsertUpdateSwitch(pSensor);
}

void MQTTAutoDiscover::handle_auto_discovery_scene(_tMQTTASensor* pSensor, const struct mosquitto_message* message)
{
	InsertUpdateSwitch(pSensor);
}

void MQTTAutoDiscover::handle_auto_discovery_select(_tMQTTASensor* pSensor, const struct mosquitto_message* message)
{
	std::string topic = message->topic;
	std::string qMessage = std::string((char*)message->payload, (char*)message->payload + message->payloadlen);

	if (qMessage.empty())
		return;

	bool bIsJSON = false;
	Json::Value root;
	bool ret = ParseJSon(qMessage, root);
	if (ret)
	{
		bIsJSON = root.isObject();
	}

	if (pSensor->select_options.empty())
		return;

	// Create/update Selector device for config and update payloads 
	std::string current_mode;
	if (!bIsJSON)
	{
		// Assume the payload is the new current value
		current_mode = qMessage;
	}
	else
	{
		if (!pSensor->value_template.empty())
		{
			bool isNull = false;
			current_mode = GetValueFromTemplate(root, pSensor->value_template, isNull);
			if (!pSensor->select_value_map.empty())
			{
				//The raw value received on the wire needs to be translated to the human readable option
				for (const auto& itt : pSensor->select_value_map)
				{
					if (std::get<0>(itt) == current_mode)
					{
						current_mode = std::get<1>(itt);
						break;
					}
				}
			}
			if ((pSensor->state_topic == topic) && current_mode.empty())
			{
				Log(LOG_ERROR, "Select device no idea how to interpret state values (%s)", pSensor->unique_id.c_str());
				return;
			}
		}
	}

	pSensor->devType = pTypeGeneralSwitch;
	pSensor->subType = sSwitchGeneralSwitch;
	int switchType = STYPE_Selector;

	std::vector<std::vector<std::string>> result;
	result = m_sql.safe_query("SELECT ID,Name,nValue,sValue,Options FROM DeviceStatus WHERE (HardwareID==%d) AND (DeviceID=='%q') AND (Type==%d) AND (SubType==%d)", m_HwdID, pSensor->unique_id.c_str(), pSensor->devType, pSensor->subType);
	if (result.empty())
	{
		// New switch, add it to the system
		if (!m_sql.m_bAcceptNewHardware)
		{
			Log(LOG_NORM, "Accept new hardware disabled. Ignoring new sensor %s", pSensor->name.c_str());
			return;
		}
		int iUsed = (m_bEnableNewDevicesByDefault && pSensor->bEnabled_by_default) ? 1 : 0;
		m_sql.safe_query("INSERT INTO DeviceStatus (HardwareID, OrgHardwareID, DeviceID, Unit, Type, SubType, switchType, SignalLevel, BatteryLevel, Name, Used, nValue, sValue, Options) "
			"VALUES (%d, %d, '%q', 1, %d, %d, %d, %d, %d, '%q', %d, %d, '0', null)",
			m_HwdID, 0, pSensor->unique_id.c_str(), pSensor->devType, pSensor->subType, switchType, pSensor->SignalLevel, pSensor->BatteryLevel, pSensor->name.c_str(), iUsed, 0);
		result = m_sql.safe_query("SELECT ID,Name,nValue,sValue,Options FROM DeviceStatus WHERE (HardwareID==%d) AND (DeviceID=='%q') AND (Type==%d) AND (SubType==%d)", m_HwdID, pSensor->unique_id.c_str(), pSensor->devType,
			pSensor->subType);
		if (result.empty())
			return; // should not happen!
	}
	else {
		if (pSensor->last_value.empty())
			return;
		if (pSensor->select_options.size() == 1)
		{
			// Assume the only one option is the current value (used as a push button for some sensors)
			std::string szIdx = result[0][0];
			m_sql.UpdateLastUpdate(szIdx);
			return;
		}
	}

	std::string szIdx = result[0][0];
	uint64_t DevRowIdx = std::stoull(szIdx);
	std::string szDeviceName = result[0][1];
	int nValue = atoi(result[0][2].c_str());
	std::string sValue = result[0][3];

	std::string sOldOptions = result[0][4];
	std::map<std::string, std::string> oldOptionsMap = m_sql.BuildDeviceOptions(sOldOptions);

	int iActualIndex = ((current_mode != "") ? -1 : 0);

	// Build switch options
	int iValueIndex = 0;
	std::string tmpOptionString;
	for (const auto& ittOptions : pSensor->select_options)
	{
		if (ittOptions == current_mode)
			iActualIndex = iValueIndex;
		if (!tmpOptionString.empty())
			tmpOptionString += "|";
		tmpOptionString += ittOptions;
		iValueIndex += 10;
	}

	if (iActualIndex == -1) {
		Log(LOG_ERROR, "Select device \"%s\" doesn't have the option for received STATE \"%s\")", szDeviceName.c_str(), current_mode.c_str());
		iActualIndex = atoi(sValue.c_str());
	}

	std::map<std::string, std::string> optionsMap;
	if (oldOptionsMap.find("SelectorStyle") == oldOptionsMap.end())
	{
		optionsMap["SelectorStyle"] = (pSensor->select_options.size() > 5) ? "1" : "0";
		optionsMap["LevelOffHidden"] = "false";
	}
	else
	{
		optionsMap["SelectorStyle"] = oldOptionsMap["SelectorStyle"];
		optionsMap["LevelOffHidden"] = oldOptionsMap["LevelOffHidden"];
	}

	std::vector<std::string> strarray;
	StringSplit(tmpOptionString, "|", strarray);

	size_t totalOptions = strarray.size();
	size_t totalOldOptions = 0;

	if (oldOptionsMap.find("LevelNames") != oldOptionsMap.end())
	{
		StringSplit(tmpOptionString, "|", strarray);
		totalOldOptions = strarray.size();
	}

	if (totalOptions != totalOldOptions)
	{
		//Avoid renamed level names by user in Domoticz
		optionsMap["LevelNames"] = tmpOptionString;
	}
	else
	{
		optionsMap["LevelNames"] = oldOptionsMap["LevelNames"];
		if (oldOptionsMap.find("LevelActions") != oldOptionsMap.end())
			optionsMap["LevelActions"] = oldOptionsMap["LevelActions"];
	}

	std::string newOptions = m_sql.FormatDeviceOptions(optionsMap);
	if (newOptions != sOldOptions)
		m_sql.SetDeviceOptions(DevRowIdx, optionsMap);

	pSensor->nValue = (iActualIndex == 0) ? 0 : 2;
	pSensor->sValue = std_format("%d", iActualIndex);

	if ((pSensor->nValue != nValue) || (pSensor->sValue != sValue))
	{
		UpdateValueInt(m_HwdID, pSensor->unique_id.c_str(), pSensor->devUnit, pSensor->devType, pSensor->subType, pSensor->SignalLevel, pSensor->BatteryLevel, pSensor->nValue,
			pSensor->sValue.c_str(), szDeviceName);
	}
}

// For a climate device with only a heating (low) and cooling (high) setpoint:
// mode 'cool' uses the cooling setpoint, every other mode the heating setpoint
bool MQTTAutoDiscover::UseHighClimateSetpoint(const _tMQTTASensor* pSensor)
{
	if (pSensor->temperature_low_command_topic.empty())
		return !pSensor->temperature_high_command_topic.empty();
	if (pSensor->temperature_high_command_topic.empty())
		return false;
	return (pSensor->climate_mode == "cool");
}

bool MQTTAutoDiscover::GetActiveClimateSetpoint(const _tMQTTASensor* pSensor, double& setpoint)
{
	if (UseHighClimateSetpoint(pSensor))
	{
		if (!pSensor->bHaveSetpointHigh)
			return false;
		setpoint = pSensor->setpoint_high;
		return true;
	}
	if (!pSensor->bHaveSetpointLow)
		return false;
	setpoint = pSensor->setpoint_low;
	return true;
}

bool MQTTAutoDiscover::InsertUpdateSetpoint(
	_tMQTTASensor* pSensor,
	const std::string& command_topic,
	const std::string& state_topic,
	const std::string& state_template,
	const int Unit,
	const struct mosquitto_message* message
)
{
	if (command_topic.empty())
		return false;

	std::string topic = message->topic;
	std::string qMessage = std::string((char*)message->payload, (char*)message->payload + message->payloadlen);

	if (qMessage.empty())
		return false;

	bool bIsJSON = false;
	Json::Value root;
	bool ret = ParseJSon(qMessage, root);
	if (ret)
	{
		bIsJSON = root.isObject();
	}

	// Create/update Selector device for config and update payloads 

	bool isNull = false;
	bool bValid = true;

	double temp_setpoint = 18;
	bool bHaveReceiveValue = false;
	if (state_topic == topic)
	{
		if (bIsJSON)
		{
			//Current Setpoint
			if (!state_template.empty())
			{
				std::string tstring = GetValueFromTemplate(root, state_template, isNull);
				if (tstring.empty())
				{
					//No temperature_state provided
					//Log(LOG_ERROR, "Climate device unhandled temperature_state_template (%s)", pSensor->unique_id.c_str());
					bValid = false;
				}
				else
					temp_setpoint = static_cast<double>(atof(tstring.c_str()));
			}
		}
		else
			temp_setpoint = static_cast<double>(atof(qMessage.c_str()));
		bHaveReceiveValue = true;
	}
	if (bValid)
	{
		if (pSensor->temperature_unit == "F")
		{
			// Convert back to Celsius
			temp_setpoint = ConvertToCelsius(temp_setpoint);
		}

		pSensor->nValue = 0;
		pSensor->sValue = std_format("%.2f", temp_setpoint);
		pSensor->devType = pTypeSetpoint;
		pSensor->subType = sTypeSetpoint;
		std::vector<std::vector<std::string>> result;
		result = m_sql.safe_query("SELECT ID, Name, sValue FROM DeviceStatus WHERE (HardwareID==%d) AND (DeviceID=='%q') AND (Unit == %d) AND (Type==%d) AND (Subtype==%d)", m_HwdID,
			pSensor->unique_id.c_str(), Unit, pSensor->devType, pSensor->subType);
		if (result.empty())
		{
			// Insert
			if (!m_sql.m_bAcceptNewHardware)
			{
				Log(LOG_NORM, "Accept new hardware disabled. Ignoring new sensor %s", pSensor->name.c_str());
				return false;
			}
			int iUsed = (m_bEnableNewDevicesByDefault && pSensor->bEnabled_by_default) ? 1 : 0;
			m_sql.safe_query("INSERT INTO DeviceStatus (HardwareID, OrgHardwareID, DeviceID, Unit, Type, SubType, SignalLevel, BatteryLevel, Name, Used, nValue, sValue) "
				"VALUES (%d, %d, '%q', %d, %d, %d, %d, %d, '%q', %d, %d, '%q')",
				m_HwdID, 0, pSensor->unique_id.c_str(), Unit, pSensor->devType, pSensor->subType, pSensor->SignalLevel, pSensor->BatteryLevel, pSensor->name.c_str(), iUsed,
				pSensor->nValue, pSensor->sValue.c_str());
			result = m_sql.safe_query("SELECT ID FROM DeviceStatus WHERE (HardwareID==%d) AND (DeviceID=='%q') AND (Unit == %d) AND (Type==%d) AND (Subtype==%d)", m_HwdID,
				pSensor->unique_id.c_str(), Unit, pSensor->devType, pSensor->subType);
			//Set options
			std::string new_options = std_format("ValueStep:%g;ValueMin:%g;ValueMax:%g;ValueUnit:%s;", pSensor->temp_step, pSensor->temp_min, pSensor->temp_max, pSensor->temperature_unit.c_str());
			uint64_t ullidx = std::stoull(result[0][0]);
			m_sql.SetDeviceOptions(ullidx, m_sql.BuildDeviceOptions(new_options, false));
		}
		else
		{
			// Update
			if (bHaveReceiveValue)
			{
				std::string sID = result[0][0];
				std::string sName = result[0][1];
				std::string old_value = result[0][2];
				//check if different
				if (old_value != pSensor->sValue)
				{
					UpdateValueInt(m_HwdID, pSensor->unique_id.c_str(), Unit, pSensor->devType, pSensor->subType, pSensor->SignalLevel, pSensor->BatteryLevel, pSensor->nValue,
						pSensor->sValue.c_str(),
						sName);
				}
				else
					m_sql.UpdateLastUpdate(sID);
			}
		}
	}
	return true;
}


void MQTTAutoDiscover::handle_auto_discovery_climate(_tMQTTASensor* pSensor, const struct mosquitto_message* message)
{
	std::string topic = message->topic;
	std::string qMessage = std::string((char*)message->payload, (char*)message->payload + message->payloadlen);

	if (qMessage.empty())
		return;

	bool bIsJSON = false;
	Json::Value root;
	bool ret = ParseJSon(qMessage, root);
	if (ret)
	{
		bIsJSON = root.isObject();
	}

	// Check for legacy devices once on first message
	if (pSensor->devType == 0)
	{
		// If both topics exist, check database for old devices
		bool bHasSetpointTopic = !pSensor->temperature_command_topic.empty()
			|| !pSensor->temperature_low_command_topic.empty()
			|| !pSensor->temperature_high_command_topic.empty();
		if (bHasSetpointTopic && !pSensor->current_temperature_topic.empty())
		{
			std::vector<std::vector<std::string>> old_dev;
			old_dev = m_sql.safe_query("SELECT COUNT(*) FROM DeviceStatus WHERE (HardwareID==%d) AND (DeviceID=='%q') AND (Unit==%d) AND (Type==%d OR Type==%d)",
				m_HwdID, pSensor->unique_id.c_str(), CLIMATE_TEMP_SETPOINT_UNIT, pTypeTEMP, pTypeSetpoint);
			pSensor->bUseLegacyClimate = !old_dev.empty() && atoi(old_dev[0][0].c_str()) > 0;
		}
		else
		{
			// Without both topics, always use legacy standalone handlers
			pSensor->bUseLegacyClimate = true;
		}
	}

	// Create/update Selector device for config and update payloads 
	bool bValid = true;
	bool isNull = false;
	if (!pSensor->climate_modes.empty())
	{
		pSensor->devType = pTypeGeneralSwitch;
		pSensor->subType = sSwitchGeneralSwitch;
		int switchType = STYPE_Selector;

		bool bIsNewDevice = false;

		uint8_t unit = CLIMATE_MODE_UNIT;

		std::vector<std::vector<std::string>> result;
		result = m_sql.safe_query("SELECT ID,Name,nValue,sValue,Options FROM DeviceStatus WHERE (HardwareID==%d) AND (DeviceID=='%q') AND (Type==%d) AND (SubType==%d) AND (Unit==%d)", m_HwdID, pSensor->unique_id.c_str(), pSensor->devType, pSensor->subType, unit);
		if (result.empty())
		{
			// New switch, add it to the system
			if (!m_sql.m_bAcceptNewHardware)
			{
				Log(LOG_NORM, "Accept new hardware disabled. Ignoring new sensor %s", pSensor->name.c_str());
				return;
			}
			bIsNewDevice = true;
			int iUsed = (m_bEnableNewDevicesByDefault && pSensor->bEnabled_by_default) ? 1 : 0;
			std::string szName = pSensor->name + " Mode";
			m_sql.safe_query("INSERT INTO DeviceStatus (HardwareID, OrgHardwareID, DeviceID, Unit, Type, SubType, switchType, SignalLevel, BatteryLevel, Name, Used, nValue, sValue, Options) "
				"VALUES (%d, %d, '%q', %d, %d, %d, %d, %d, %d, '%q', %d, %d, '0', null)",
				m_HwdID, 0, pSensor->unique_id.c_str(), unit, pSensor->devType, pSensor->subType, switchType, pSensor->SignalLevel, pSensor->BatteryLevel, szName.c_str(), iUsed, 0);
			result = m_sql.safe_query("SELECT ID,Name,nValue,sValue,Options FROM DeviceStatus WHERE (HardwareID==%d) AND (DeviceID=='%q') AND (Type==%d) AND (SubType==%d) AND (Unit==%d)", m_HwdID, pSensor->unique_id.c_str(), pSensor->devType, pSensor->subType, unit);
			if (result.empty())
				return; // should not happen!
		}

		if (
			(pSensor->mode_state_topic == topic)
			|| (bIsNewDevice)
			)
		{
			std::string current_mode;
			if (!bIsNewDevice)
			{
				if (bIsJSON)
				{
					if (!pSensor->mode_state_template.empty())
					{
						current_mode = GetValueFromTemplate(root, pSensor->mode_state_template, isNull);
						if ((pSensor->mode_state_topic == topic) && current_mode.empty())
						{
							//Mode not provided
							//Log(LOG_ERROR, "Climate device no idea how to interpret state values (%s)", pSensor->unique_id.c_str());
							bValid = false;
						}
					}
					else
					{
						//should have a template for a json value!
						Log(LOG_ERROR, "Climate device no idea how to interpret state values (no state template!)(%s)", pSensor->unique_id.c_str());
						bValid = false;
					}
				}
				else
				{
					if (!pSensor->mode_state_template.empty())
					{
						current_mode = GetValueFromTemplate(qMessage, pSensor->mode_state_template, isNull);
						if ((pSensor->mode_state_topic == topic) && current_mode.empty())
						{
							//silence error for now
							current_mode = qMessage;
							//Log(LOG_ERROR, "Climate device no idea how to interpret state values (%s)", pSensor->unique_id.c_str());
							//bValid = false;
						}
					}
					else
						current_mode = qMessage;
				}
			}

			if (bValid)
			{
				std::string szIdx = result[0][0];
				uint64_t DevRowIdx = std::stoull(szIdx);
				std::string szDeviceName = result[0][1];
				int nValue = atoi(result[0][2].c_str());
				std::string sValue = result[0][3];
				std::string sOldOptions = result[0][4];
				std::map<std::string, std::string> oldOptionsMap = m_sql.BuildDeviceOptions(sOldOptions);

				std::vector<std::string> strarray;

				size_t totalOldOptions = 0;
				if (oldOptionsMap.find("LevelNames") != oldOptionsMap.end())
				{
					StringSplit(oldOptionsMap["LevelNames"], "|", strarray);
					totalOldOptions = strarray.size();
				}

				int iActualIndex = current_mode.empty() ? 0 : -1;

				// Build switch options
				int iValueIndex = 0;
				std::string tmpOptionString;
				for (const auto& ittOptions : pSensor->climate_modes)
				{
					if (ittOptions == current_mode)
						iActualIndex = iValueIndex;
					if (!tmpOptionString.empty())
						tmpOptionString += "|";
					tmpOptionString += ittOptions;
					iValueIndex += 10;
				}

				if (iActualIndex == -1)
				{
					Log(LOG_ERROR, "Climate device invalid/unknown mode received! (%s: %s)", pSensor->unique_id.c_str(), current_mode.c_str());
					bValid = false;
				}
				else if (!current_mode.empty())
					pSensor->climate_mode = current_mode;

				if (bValid)
				{
					std::map<std::string, std::string> optionsMap;
					optionsMap["SelectorStyle"] = (pSensor->climate_modes.size() > 5) ? "1" : "0";
					optionsMap["LevelOffHidden"] = "false";

					StringSplit(tmpOptionString, "|", strarray);
					size_t totalOptions = strarray.size();

					if (totalOptions != totalOldOptions)
					{
						//Avoid renamed level names by user in Domoticz
						optionsMap["LevelNames"] = tmpOptionString;
					}
					else
					{
						optionsMap["LevelNames"] = oldOptionsMap["LevelNames"];
						if (oldOptionsMap.find("LevelActions") != oldOptionsMap.end())
							optionsMap["LevelActions"] = oldOptionsMap["LevelActions"];
						optionsMap["SelectorStyle"] = oldOptionsMap["SelectorStyle"];
						optionsMap["LevelOffHidden"] = oldOptionsMap["LevelOffHidden"];
					}

					std::string newOptions = m_sql.FormatDeviceOptions(optionsMap);
					if (newOptions != sOldOptions)
						m_sql.SetDeviceOptions(DevRowIdx, optionsMap);

					pSensor->nValue = (iActualIndex == 0) ? 0 : 2;
					pSensor->sValue = std_format("%d", iActualIndex);

					if ((pSensor->nValue != nValue) || (pSensor->sValue != sValue))
					{
						UpdateValueInt(m_HwdID, pSensor->unique_id.c_str(), unit, pSensor->devType, pSensor->subType, pSensor->SignalLevel, pSensor->BatteryLevel, pSensor->nValue,
							pSensor->sValue.c_str(), szDeviceName);
					}
				}
			}
		}
	}

	// Create/update Selector device for preset_modes
	bValid = true;
	if (!pSensor->preset_modes.empty())
	{
		pSensor->devType = pTypeGeneralSwitch;
		pSensor->subType = sSwitchGeneralSwitch;
		int switchType = STYPE_Selector;

		bool bIsNewDevice = false;

		uint8_t unit = CLIMATE_PRESET_UNIT; //preset mode

		std::vector<std::vector<std::string>> result;
		result = m_sql.safe_query("SELECT ID,Name,nValue,sValue,Options FROM DeviceStatus WHERE (HardwareID==%d) AND (DeviceID=='%q') AND (Type==%d) AND (SubType==%d) AND (Unit==%d)", m_HwdID, pSensor->unique_id.c_str(), pSensor->devType, pSensor->subType, unit);
		if (result.empty())
		{
			// New switch, add it to the system
			if (!m_sql.m_bAcceptNewHardware)
			{
				Log(LOG_NORM, "Accept new hardware disabled. Ignoring new sensor %s", pSensor->name.c_str());
				return;
			}
			bIsNewDevice = true;
			int iUsed = (m_bEnableNewDevicesByDefault && pSensor->bEnabled_by_default) ? 1 : 0;
			m_sql.safe_query("INSERT INTO DeviceStatus (HardwareID, OrgHardwareID, DeviceID, Unit, Type, SubType, switchType, SignalLevel, BatteryLevel, Name, Used, nValue, sValue, Options) "
				"VALUES (%d, %d, '%q', %d, %d, %d, %d, %d, %d, '%q', %d, %d, '0', null)",
				m_HwdID, 0, pSensor->unique_id.c_str(), unit, pSensor->devType, pSensor->subType, switchType, pSensor->SignalLevel, pSensor->BatteryLevel, pSensor->name.c_str(), iUsed, 0);
			result = m_sql.safe_query("SELECT ID,Name,nValue,sValue,Options FROM DeviceStatus WHERE (HardwareID==%d) AND (DeviceID=='%q') AND (Type==%d) AND (SubType==%d) AND (Unit==%d)", m_HwdID, pSensor->unique_id.c_str(), pSensor->devType, pSensor->subType, unit);
			if (result.empty())
				return; // should not happen!
		}

		if (
			(pSensor->preset_mode_state_topic == topic)
			|| (bIsNewDevice)
			)
		{
			std::string current_mode;
			if (!bIsNewDevice)
			{
				if (
					(!pSensor->preset_mode_value_template.empty())
					&& (bIsJSON)
					)
				{
					current_mode = GetValueFromTemplate(root, pSensor->preset_mode_value_template, isNull);
					if ((pSensor->preset_mode_state_topic == topic) && current_mode.empty())
					{
						//No preset mode provided
						//Log(LOG_ERROR, "Climate device no idea how to interpret preset_mode_state value (%s)", pSensor->unique_id.c_str());
						bValid = false;
					}
				}
				else
					current_mode = qMessage;
			}

			if (bValid)
			{
				std::string szIdx = result[0][0];
				uint64_t DevRowIdx = std::stoull(szIdx);
				std::string szDeviceName = result[0][1];
				int nValue = atoi(result[0][2].c_str());
				std::string sValue = result[0][3];
				std::string sOldOptions = result[0][4];

				std::map<std::string, std::string> oldOptionsMap = m_sql.BuildDeviceOptions(sOldOptions);

				std::vector<std::string> strarray;

				size_t totalOldOptions = 0;
				if (oldOptionsMap.find("LevelNames") != oldOptionsMap.end())
				{
					StringSplit(oldOptionsMap["LevelNames"], "|", strarray);
					totalOldOptions = strarray.size();
				}

				int iActualIndex = current_mode.empty() ? 0 : -1;

				// Build switch options
				int iValueIndex = 0;
				std::string tmpOptionString;
				for (const auto& ittOptions : pSensor->preset_modes)
				{
					if (ittOptions == current_mode)
						iActualIndex = iValueIndex;
					if (!tmpOptionString.empty())
						tmpOptionString += "|";
					tmpOptionString += ittOptions;
					iValueIndex += 10;
				}

				if (iActualIndex == -1)
				{
					Log(LOG_ERROR, "Climate device invalid/unknown preset_mode received! (%s: %s)", pSensor->unique_id.c_str(), current_mode.c_str());
					bValid = false;
				}

				if (bValid)
				{
					std::map<std::string, std::string> optionsMap;
					optionsMap["SelectorStyle"] = (pSensor->preset_modes.size() > 5) ? "1" : "0";
					optionsMap["LevelOffHidden"] = "false";

					StringSplit(tmpOptionString, "|", strarray);
					size_t totalOptions = strarray.size();

					if (totalOptions != totalOldOptions)
					{
						//Avoid renamed level names by user in Domoticz
						optionsMap["LevelNames"] = tmpOptionString;
					}
					else
					{
						optionsMap["LevelNames"] = oldOptionsMap["LevelNames"];
						if (oldOptionsMap.find("LevelActions") != oldOptionsMap.end())
							optionsMap["LevelActions"] = oldOptionsMap["LevelActions"];
						optionsMap["SelectorStyle"] = oldOptionsMap["SelectorStyle"];
						optionsMap["LevelOffHidden"] = oldOptionsMap["LevelOffHidden"];
					}

					std::string newOptions = m_sql.FormatDeviceOptions(optionsMap);
					if (newOptions != sOldOptions)
						m_sql.SetDeviceOptions(DevRowIdx, optionsMap);

					pSensor->nValue = (iActualIndex == 0) ? 0 : 2;
					pSensor->sValue = std_format("%d", iActualIndex);

					if ((pSensor->nValue != nValue) || (pSensor->sValue != sValue))
					{
						UpdateValueInt(m_HwdID, pSensor->unique_id.c_str(), unit, pSensor->devType, pSensor->subType, pSensor->SignalLevel, pSensor->BatteryLevel, pSensor->nValue,
							pSensor->sValue.c_str(), szDeviceName);
					}
				}
			}
		}
	}

	bValid = true;
	if (!pSensor->fan_modes.empty())
	{
		pSensor->devType = pTypeGeneralSwitch;
		pSensor->subType = sSwitchGeneralSwitch;
		int switchType = STYPE_Selector;

		bool bIsNewDevice = false;

		uint8_t unit = CLIMATE_FAN_MODE_UNIT;

		std::vector<std::vector<std::string>> result;
		result = m_sql.safe_query("SELECT ID,Name,nValue,sValue,Options FROM DeviceStatus WHERE (HardwareID==%d) AND (DeviceID=='%q') AND (Type==%d) AND (SubType==%d) AND (Unit==%d)", m_HwdID, pSensor->unique_id.c_str(), pSensor->devType, pSensor->subType, unit);
		if (result.empty())
		{
			// New switch, add it to the system
			if (!m_sql.m_bAcceptNewHardware)
			{
				Log(LOG_NORM, "Accept new hardware disabled. Ignoring new sensor %s", pSensor->name.c_str());
				return;
			}
			bIsNewDevice = true;
			int iUsed = (m_bEnableNewDevicesByDefault && pSensor->bEnabled_by_default) ? 1 : 0;
			std::string szName = pSensor->name + " Fan Mode";
			m_sql.safe_query("INSERT INTO DeviceStatus (HardwareID, OrgHardwareID, DeviceID, Unit, Type, SubType, switchType, SignalLevel, BatteryLevel, Name, Used, nValue, sValue, Options) "
				"VALUES (%d, %d, '%q', %d, %d, %d, %d, %d, %d, '%q', %d, %d, '0', null)",
				m_HwdID, 0, pSensor->unique_id.c_str(), unit, pSensor->devType, pSensor->subType, switchType, pSensor->SignalLevel, pSensor->BatteryLevel, szName.c_str(), iUsed, 0);
			result = m_sql.safe_query("SELECT ID,Name,nValue,sValue,Options FROM DeviceStatus WHERE (HardwareID==%d) AND (DeviceID=='%q') AND (Type==%d) AND (SubType==%d) AND (Unit==%d)", m_HwdID, pSensor->unique_id.c_str(), pSensor->devType, pSensor->subType, unit);
			if (result.empty())
				return; // should not happen!
		}

		if (
			(pSensor->fan_state_topic == topic)
			|| (bIsNewDevice)
			)
		{
			std::string current_mode;
			if (!bIsNewDevice)
			{
				if (bIsJSON)
				{
					if (!pSensor->fan_state_template.empty())
					{
						current_mode = GetValueFromTemplate(root, pSensor->fan_state_template, isNull);
						if ((pSensor->fan_state_topic == topic) && current_mode.empty())
						{
							//Mode not provided
							bValid = false;
						}
					}
					else
					{
						//should have a template for a json value!
						Log(LOG_ERROR, "Climate device no idea how to interpret fan state values (no fan state template!)(%s)", pSensor->unique_id.c_str());
						bValid = false;
					}
				}
				else
				{
					if (!pSensor->fan_state_template.empty())
					{
						current_mode = GetValueFromTemplate(qMessage, pSensor->fan_state_template, isNull);
						if ((pSensor->fan_state_topic == topic) && current_mode.empty())
						{
							//silence error for now
							current_mode = qMessage;
							//Log(LOG_ERROR, "Climate device no idea how to interpret state values (%s)", pSensor->unique_id.c_str());
							//bValid = false;
						}
					}
					else
						current_mode = qMessage;
				}
			}

			if (bValid)
			{
				std::string szIdx = result[0][0];
				uint64_t DevRowIdx = std::stoull(szIdx);
				std::string szDeviceName = result[0][1];
				int nValue = atoi(result[0][2].c_str());
				std::string sValue = result[0][3];
				std::string sOldOptions = result[0][4];

				std::map<std::string, std::string> oldOptionsMap = m_sql.BuildDeviceOptions(sOldOptions);

				std::vector<std::string> strarray;

				size_t totalOldOptions = 0;
				if (oldOptionsMap.find("LevelNames") != oldOptionsMap.end())
				{
					StringSplit(oldOptionsMap["LevelNames"], "|", strarray);
					totalOldOptions = strarray.size();
				}

				int iActualIndex = current_mode.empty() ? 0 : -1;

				// Build switch options
				int iValueIndex = 0;
				std::string tmpOptionString;
				for (const auto& ittOptions : pSensor->fan_modes)
				{
					if (ittOptions == current_mode)
						iActualIndex = iValueIndex;
					if (!tmpOptionString.empty())
						tmpOptionString += "|";
					tmpOptionString += ittOptions;
					iValueIndex += 10;
				}

				if (iActualIndex == -1)
				{
					Log(LOG_ERROR, "Climate device invalid/unknown fan mode received! (%s: %s)", pSensor->unique_id.c_str(), current_mode.c_str());
					bValid = false;
				}

				std::map<std::string, std::string> optionsMap;
				optionsMap["SelectorStyle"] = (pSensor->fan_modes.size() > 5) ? "1" : "0";
				optionsMap["LevelOffHidden"] = "false";

				StringSplit(tmpOptionString, "|", strarray);
				size_t totalOptions = strarray.size();

				if (totalOptions != totalOldOptions)
				{
					//Avoid renamed level names by user in Domoticz
					optionsMap["LevelNames"] = tmpOptionString;
				}
				else
				{
					optionsMap["LevelNames"] = oldOptionsMap["LevelNames"];
					if (oldOptionsMap.find("LevelActions") != oldOptionsMap.end())
						optionsMap["LevelActions"] = oldOptionsMap["LevelActions"];
					optionsMap["SelectorStyle"] = oldOptionsMap["SelectorStyle"];
					optionsMap["LevelOffHidden"] = oldOptionsMap["LevelOffHidden"];
				}

				std::string newOptions = m_sql.FormatDeviceOptions(optionsMap);
				if (newOptions != sOldOptions)
					m_sql.SetDeviceOptions(DevRowIdx, optionsMap);

				pSensor->nValue = (iActualIndex == 0) ? 0 : 2;
				pSensor->sValue = std_format("%d", iActualIndex);

				if ((pSensor->nValue != nValue) || (pSensor->sValue != sValue))
				{
					UpdateValueInt(m_HwdID, pSensor->unique_id.c_str(), unit, pSensor->devType, pSensor->subType, pSensor->SignalLevel, pSensor->BatteryLevel, pSensor->nValue,
						pSensor->sValue.c_str(), szDeviceName);
				}
			}
		}
	}

	bValid = true;
	if (!pSensor->swing_modes.empty())
	{
		pSensor->devType = pTypeGeneralSwitch;
		pSensor->subType = sSwitchGeneralSwitch;
		int switchType = STYPE_Selector;

		bool bIsNewDevice = false;

		uint8_t unit = CLIMATE_SWING_MODE_UNIT;

		std::vector<std::vector<std::string>> result;
		result = m_sql.safe_query("SELECT ID,Name,nValue,sValue,Options FROM DeviceStatus WHERE (HardwareID==%d) AND (DeviceID=='%q') AND (Type==%d) AND (SubType==%d) AND (Unit==%d)", m_HwdID, pSensor->unique_id.c_str(), pSensor->devType, pSensor->subType, unit);
		if (result.empty())
		{
			// New switch, add it to the system
			if (!m_sql.m_bAcceptNewHardware)
			{
				Log(LOG_NORM, "Accept new hardware disabled. Ignoring new sensor %s", pSensor->name.c_str());
				return;
			}
			bIsNewDevice = true;
			int iUsed = (m_bEnableNewDevicesByDefault && pSensor->bEnabled_by_default) ? 1 : 0;
			std::string szName = pSensor->name + " Swing Mode";
			m_sql.safe_query("INSERT INTO DeviceStatus (HardwareID, OrgHardwareID, DeviceID, Unit, Type, SubType, switchType, SignalLevel, BatteryLevel, Name, Used, nValue, sValue, Options) "
				"VALUES (%d, %d, '%q', %d, %d, %d, %d, %d, %d, '%q', %d, %d, '0', null)",
				m_HwdID, 0, pSensor->unique_id.c_str(), unit, pSensor->devType, pSensor->subType, switchType, pSensor->SignalLevel, pSensor->BatteryLevel, szName.c_str(), iUsed, 0);
			result = m_sql.safe_query("SELECT ID,Name,nValue,sValue,Options FROM DeviceStatus WHERE (HardwareID==%d) AND (DeviceID=='%q') AND (Type==%d) AND (SubType==%d) AND (Unit==%d)", m_HwdID, pSensor->unique_id.c_str(), pSensor->devType, pSensor->subType, unit);
			if (result.empty())
				return; // should not happen!
		}

		if (
			(pSensor->swing_state_topic == topic)
			|| (bIsNewDevice)
			)
		{
			std::string current_mode;
			if (!bIsNewDevice)
			{
				if (bIsJSON)
				{
					if (!pSensor->swing_state_template.empty())
					{
						current_mode = GetValueFromTemplate(root, pSensor->swing_state_template, isNull);
						if ((pSensor->swing_state_topic == topic) && current_mode.empty())
						{
							//Mode not provided
							bValid = false;
						}
					}
					else
					{
						//should have a template for a json value!
						Log(LOG_ERROR, "Climate device no idea how to interpret swing state values (no swing state template!)(%s)", pSensor->unique_id.c_str());
						bValid = false;
					}
				}
				else
				{
					if (!pSensor->swing_state_template.empty())
					{
						current_mode = GetValueFromTemplate(qMessage, pSensor->swing_state_template, isNull);
						if ((pSensor->swing_state_topic == topic) && current_mode.empty())
						{
							//silence error for now
							current_mode = qMessage;
							//Log(LOG_ERROR, "Climate device no idea how to interpret state values (%s)", pSensor->unique_id.c_str());
							//bValid = false;
						}
					}
					else
						current_mode = qMessage;
				}
			}

			if (bValid)
			{
				std::string szIdx = result[0][0];
				uint64_t DevRowIdx = std::stoull(szIdx);
				std::string szDeviceName = result[0][1];
				int nValue = atoi(result[0][2].c_str());
				std::string sValue = result[0][3];
				std::string sOldOptions = result[0][4];
				std::map<std::string, std::string> oldOptionsMap = m_sql.BuildDeviceOptions(sOldOptions);

				std::vector<std::string> strarray;

				size_t totalOldOptions = 0;
				if (oldOptionsMap.find("LevelNames") != oldOptionsMap.end())
				{
					StringSplit(oldOptionsMap["LevelNames"], "|", strarray);
					totalOldOptions = strarray.size();
				}

				int iActualIndex = current_mode.empty() ? 0 : -1;

				// Build switch options
				int iValueIndex = 0;
				std::string tmpOptionString;
				for (const auto& ittOptions : pSensor->swing_modes)
				{
					if (ittOptions == current_mode)
						iActualIndex = iValueIndex;
					if (!tmpOptionString.empty())
						tmpOptionString += "|";
					tmpOptionString += ittOptions;
					iValueIndex += 10;
				}

				if (iActualIndex == -1)
				{
					Log(LOG_ERROR, "Climate device invalid/unknown swing mode received! (%s: %s)", pSensor->unique_id.c_str(), current_mode.c_str());
					bValid = false;
				}

				std::map<std::string, std::string> optionsMap;
				optionsMap["SelectorStyle"] = (pSensor->swing_modes.size() > 5) ? "1" : "0";
				optionsMap["LevelOffHidden"] = "false";

				StringSplit(tmpOptionString, "|", strarray);
				size_t totalOptions = strarray.size();

				if (totalOptions != totalOldOptions)
				{
					//Avoid renamed level names by user in Domoticz
					optionsMap["LevelNames"] = tmpOptionString;
				}
				else
				{
					optionsMap["LevelNames"] = oldOptionsMap["LevelNames"];
					if (oldOptionsMap.find("LevelActions") != oldOptionsMap.end())
						optionsMap["LevelActions"] = oldOptionsMap["LevelActions"];
					optionsMap["SelectorStyle"] = oldOptionsMap["SelectorStyle"];
					optionsMap["LevelOffHidden"] = oldOptionsMap["LevelOffHidden"];
				}


				std::string newOptions = m_sql.FormatDeviceOptions(optionsMap);
				if (newOptions != sOldOptions)
					m_sql.SetDeviceOptions(DevRowIdx, optionsMap);

				pSensor->nValue = (iActualIndex == 0) ? 0 : 2;
				pSensor->sValue = std_format("%d", iActualIndex);

				if ((pSensor->nValue != nValue) || (pSensor->sValue != sValue))
				{
					UpdateValueInt(m_HwdID, pSensor->unique_id.c_str(), unit, pSensor->devType, pSensor->subType, pSensor->SignalLevel, pSensor->BatteryLevel, pSensor->nValue,
						pSensor->sValue.c_str(), szDeviceName);
				}
			}
		}
	}

	bValid = true;
	if (!pSensor->action_modes.empty())
	{
		pSensor->devType = pTypeGeneralSwitch;
		pSensor->subType = sSwitchGeneralSwitch;
		int switchType = STYPE_Selector;

		bool bIsNewDevice = false;

		uint8_t unit = CLIMATE_ACTION_UNIT;

		std::vector<std::vector<std::string>> result;
		result = m_sql.safe_query("SELECT ID,Name,nValue,sValue,Options FROM DeviceStatus WHERE (HardwareID==%d) AND (DeviceID=='%q') AND (Type==%d) AND (SubType==%d) AND (Unit==%d)", m_HwdID, pSensor->unique_id.c_str(), pSensor->devType, pSensor->subType, unit);
		if (result.empty())
		{
			// New switch, add it to the system
			if (!m_sql.m_bAcceptNewHardware)
			{
				Log(LOG_NORM, "Accept new hardware disabled. Ignoring new sensor %s", pSensor->name.c_str());
				return;
			}
			bIsNewDevice = true;
			int iUsed = (m_bEnableNewDevicesByDefault && pSensor->bEnabled_by_default) ? 1 : 0;
			std::string szName = pSensor->name + " Action Mode";
			m_sql.safe_query("INSERT INTO DeviceStatus (HardwareID, OrgHardwareID, DeviceID, Unit, Type, SubType, switchType, SignalLevel, BatteryLevel, Name, Used, nValue, sValue, Options) "
				"VALUES (%d, %d, '%q', %d, %d, %d, %d, %d, %d, '%q', %d, %d, '0', null)",
				m_HwdID, 0, pSensor->unique_id.c_str(), unit, pSensor->devType, pSensor->subType, switchType, pSensor->SignalLevel, pSensor->BatteryLevel, szName.c_str(), iUsed, 0);
			result = m_sql.safe_query("SELECT ID,Name,nValue,sValue,Options FROM DeviceStatus WHERE (HardwareID==%d) AND (DeviceID=='%q') AND (Type==%d) AND (SubType==%d) AND (Unit==%d)", m_HwdID, pSensor->unique_id.c_str(), pSensor->devType, pSensor->subType, unit);
			if (result.empty())
				return; // should not happen!
		}

		if (
			(pSensor->action_topic == topic)
			|| (bIsNewDevice)
			)
		{
			std::string current_mode;
			if (!bIsNewDevice)
			{
				if (bIsJSON)
				{
					if (!pSensor->action_template.empty())
					{
						current_mode = GetValueFromTemplate(root, pSensor->action_template, isNull);
						if ((pSensor->action_topic == topic) && current_mode.empty())
						{
							//Mode not provided
							bValid = false;
						}
					}
					else
					{
						//should have a template for a json value!
						Log(LOG_ERROR, "Climate device no idea how to interpret action state values (no action template!)(%s)", pSensor->unique_id.c_str());
						bValid = false;
					}
				}
				else
				{
					if (!pSensor->action_template.empty())
					{
						current_mode = GetValueFromTemplate(qMessage, pSensor->action_template, isNull);
						if ((pSensor->action_topic == topic) && current_mode.empty())
						{
							//silence error for now
							current_mode = qMessage;
							//Log(LOG_ERROR, "Climate device no idea how to interpret state values (%s)", pSensor->unique_id.c_str());
							//bValid = false;
						}
					}
					else
						current_mode = qMessage;
				}
			}

			if (bValid)
			{
				std::string szIdx = result[0][0];
				uint64_t DevRowIdx = std::stoull(szIdx);
				std::string szDeviceName = result[0][1];
				int nValue = atoi(result[0][2].c_str());
				std::string sValue = result[0][3];
				std::string sOldOptions = result[0][4];
				std::map<std::string, std::string> oldOptionsMap = m_sql.BuildDeviceOptions(sOldOptions);

				std::vector<std::string> strarray;

				size_t totalOldOptions = 0;
				if (oldOptionsMap.find("LevelNames") != oldOptionsMap.end())
				{
					StringSplit(oldOptionsMap["LevelNames"], "|", strarray);
					totalOldOptions = strarray.size();
				}

				int iActualIndex = current_mode.empty() ? 0 : -1;

				// Build switch options
				int iValueIndex = 0;
				std::string tmpOptionString;

				for (const auto& itt : pSensor->action_modes)
				{
					std::string szKey = std::get<0>(itt);
					std::string szValue = std::get<1>(itt);

					if (
						(szKey == current_mode)
						|| (szValue == current_mode)
						)
						iActualIndex = iValueIndex;
					if (!tmpOptionString.empty())
						tmpOptionString += "|";
					tmpOptionString += szValue;
					iValueIndex += 10;
				}

				if (iActualIndex == -1)
				{
					Log(LOG_ERROR, "Climate device invalid/unknown action mode received! (%s: %s)", pSensor->unique_id.c_str(), current_mode.c_str());
					bValid = false;
				}

				std::map<std::string, std::string> optionsMap;
				optionsMap["SelectorStyle"] = (pSensor->action_modes.size() > 5) ? "1" : "0";
				optionsMap["LevelOffHidden"] = "false";

				StringSplit(tmpOptionString, "|", strarray);
				size_t totalOptions = strarray.size();

				if (totalOptions != totalOldOptions)
				{
					//Avoid renamed level names by user in Domoticz
					optionsMap["LevelNames"] = tmpOptionString;
				}
				else
				{
					optionsMap["LevelNames"] = oldOptionsMap["LevelNames"];
					if (oldOptionsMap.find("LevelActions") != oldOptionsMap.end())
						optionsMap["LevelActions"] = oldOptionsMap["LevelActions"];
					optionsMap["SelectorStyle"] = oldOptionsMap["SelectorStyle"];
					optionsMap["LevelOffHidden"] = oldOptionsMap["LevelOffHidden"];
				}

				std::string newOptions = m_sql.FormatDeviceOptions(optionsMap);
				if (newOptions != sOldOptions)
					m_sql.SetDeviceOptions(DevRowIdx, optionsMap);

				pSensor->nValue = (iActualIndex == 0) ? 0 : 2;
				pSensor->sValue = std_format("%d", iActualIndex);

				if ((pSensor->nValue != nValue) || (pSensor->sValue != sValue))
				{
					UpdateValueInt(m_HwdID, pSensor->unique_id.c_str(), unit, pSensor->devType, pSensor->subType, pSensor->SignalLevel, pSensor->BatteryLevel, pSensor->nValue,
						pSensor->sValue.c_str(), szDeviceName);
				}
			}
		}
	}

	// Create/update SetPoint High Thermostat for config and update payloads 
	bValid = InsertUpdateSetpoint(
		pSensor,
		pSensor->temperature_high_command_topic,
		pSensor->temperature_high_state_topic,
		pSensor->temperature_high_state_template,
		CLIMATE_HIGH_TEMP_SETPOINT_UNIT,
		message);

	// Create/update SetPoint Low Thermostat for config and update payloads 
	bValid = InsertUpdateSetpoint(
		pSensor,
		pSensor->temperature_low_command_topic,
		pSensor->temperature_low_state_topic,
		pSensor->temperature_low_state_template,
		CLIMATE_LOW_TEMP_SETPOINT_UNIT,
		message);

	// Create/update combined Thermostat6 device for temp+setpoint
	if (!pSensor->bUseLegacyClimate)
	{
		// Use new combined Thermostat6 device
		double temp_current = 0;
		double temp_setpoint = 18;
		int humidity = 50;
		int humidity_status = 1;
		bool bHaveTemp = false;
		bool bHaveSetpoint = false;
		bool bHaveHumidity = false;

		// Parse current temperature
		if (pSensor->current_temperature_topic == topic)
		{
			if (bIsJSON && !pSensor->current_temperature_template.empty())
			{
				std::string tstring = GetValueFromTemplate(root, pSensor->current_temperature_template, isNull);
				if (!tstring.empty())
				{
					temp_current = atof(tstring.c_str());
					bHaveTemp = true;
				}
			}
			else if (!bIsJSON)
			{
				temp_current = atof(qMessage.c_str());
				bHaveTemp = true;
			}
		}

		// Parse setpoint temperature
		if (pSensor->temperature_state_topic == topic)
		{
			if (bIsJSON && !pSensor->temperature_state_template.empty())
			{
				std::string tstring = GetValueFromTemplate(root, pSensor->temperature_state_template, isNull);
				if (!tstring.empty())
				{
					temp_setpoint = atof(tstring.c_str());
					bHaveSetpoint = true;
				}
			}
			else if (!bIsJSON)
			{
				temp_setpoint = atof(qMessage.c_str());
				bHaveSetpoint = true;
			}
		}

		// No single setpoint: show the heating (low) or cooling (high) setpoint that belongs to the mode
		if (pSensor->temperature_command_topic.empty())
		{
			auto parseSetpoint = [&](const std::string& state_topic, const std::string& state_template, double& value, bool& bHave) {
				if (state_topic != topic)
					return false;
				std::string tstring;
				if (bIsJSON && !state_template.empty())
					tstring = GetValueFromTemplate(root, state_template, isNull);
				else if (!bIsJSON)
					tstring = qMessage;
				if (tstring.empty())
					return false;
				value = atof(tstring.c_str());
				bHave = true;
				return true;
			};
			bool bChanged = parseSetpoint(pSensor->temperature_low_state_topic, pSensor->temperature_low_state_template, pSensor->setpoint_low, pSensor->bHaveSetpointLow);
			bChanged |= parseSetpoint(pSensor->temperature_high_state_topic, pSensor->temperature_high_state_template, pSensor->setpoint_high, pSensor->bHaveSetpointHigh);
			if (bChanged || (pSensor->mode_state_topic == topic))
				bHaveSetpoint = GetActiveClimateSetpoint(pSensor, temp_setpoint);
		}

		// Parse current humidity
		if (!pSensor->current_humidity_topic.empty() && pSensor->current_humidity_topic == topic)
		{
			if (bIsJSON && !pSensor->current_humidity_template.empty())
			{
				std::string hstring = GetValueFromTemplate(root, pSensor->current_humidity_template, isNull);
				if (!hstring.empty())
				{
					humidity = atoi(hstring.c_str());
					bHaveHumidity = true;
				}
			}
			else if (!bIsJSON)
			{
				humidity = atoi(qMessage.c_str());
				bHaveHumidity = true;
			}
		}

		// Convert from Fahrenheit if needed
		std::string szUnit = pSensor->temperature_unit;
		stdlower(szUnit);
		if (szUnit == "°f" || szUnit == "\xB0" "f" || szUnit == "f" || szUnit == "?f")
		{
			if (bHaveTemp)
				temp_current = ConvertToCelsius(temp_current);
			if (bHaveSetpoint)
				temp_setpoint = ConvertToCelsius(temp_setpoint);
		}

		if (bHaveTemp || bHaveSetpoint || bHaveHumidity)
		{
			int Unit = CLIMATE_TEMP_SETPOINT_UNIT;
			pSensor->devType = pTypeThermostat6;

			// Determine subtype based on available data
			bool bHasHumidity = !pSensor->current_humidity_topic.empty();
			pSensor->subType = bHasHumidity ? sTypeThermostat6TempHum : sTypeThermostat6Temp;

			// Query existing device to get current values
			std::vector<std::vector<std::string>> result;
			result = m_sql.safe_query("SELECT ID, Name, sValue FROM DeviceStatus WHERE (HardwareID==%d) AND (DeviceID=='%q') AND (Unit==%d) AND (Type==%d) AND (Subtype==%d)",
				m_HwdID, pSensor->unique_id.c_str(), Unit, pSensor->devType, pSensor->subType);

			if (!result.empty())
			{
				// Parse existing values
				std::vector<std::string> fields;
				StringSplit(result[0][2], ";", fields);
				if (bHasHumidity && fields.size() >= 4)
				{
					if (!bHaveTemp)
						temp_current = atof(fields[0].c_str());
					if (!bHaveSetpoint)
						temp_setpoint = atof(fields[1].c_str());
					if (!bHaveHumidity)
					{
						humidity = atoi(fields[2].c_str());
						humidity_status = atoi(fields[3].c_str());
					}
				}
				else if (!bHasHumidity && fields.size() >= 2)
				{
					if (!bHaveTemp)
						temp_current = atof(fields[0].c_str());
					if (!bHaveSetpoint)
						temp_setpoint = atof(fields[1].c_str());
				}
			}

			// Calculate humidity status
			if (bHaveHumidity)
				humidity_status = Get_Humidity_Level(humidity);

			pSensor->nValue = 0;
			if (bHasHumidity)
				pSensor->sValue = std_format("%.1f;%.1f;%d;%d", temp_current, temp_setpoint, humidity, humidity_status);
			else
				pSensor->sValue = std_format("%.1f;%.1f", temp_current, temp_setpoint);

			if (result.empty())
			{
				// Insert new device
				if (!m_sql.m_bAcceptNewHardware)
				{
					Log(LOG_NORM, "Accept new hardware disabled. Ignoring new sensor %s", pSensor->name.c_str());
					return;
				}
				int iUsed = (m_bEnableNewDevicesByDefault && pSensor->bEnabled_by_default) ? 1 : 0;
				m_sql.safe_query("INSERT INTO DeviceStatus (HardwareID, OrgHardwareID, DeviceID, Unit, Type, SubType, SignalLevel, BatteryLevel, Name, Used, nValue, sValue) "
					"VALUES (%d, %d, '%q', %d, %d, %d, %d, %d, '%q', %d, %d, '%q')",
					m_HwdID, 0, pSensor->unique_id.c_str(), Unit, pSensor->devType, pSensor->subType, pSensor->SignalLevel, pSensor->BatteryLevel, pSensor->name.c_str(), iUsed,
					pSensor->nValue, pSensor->sValue.c_str());
				result = m_sql.safe_query("SELECT ID FROM DeviceStatus WHERE (HardwareID==%d) AND (DeviceID=='%q') AND (Unit == %d) AND (Type==%d) AND (Subtype==%d)", m_HwdID,
					pSensor->unique_id.c_str(), Unit, pSensor->devType, pSensor->subType);
				//Set options
				std::string new_options = std_format("ValueStep:%g;ValueMin:%g;ValueMax:%g;ValueUnit:%s;", pSensor->temp_step, pSensor->temp_min, pSensor->temp_max, pSensor->temperature_unit.c_str());
				uint64_t ullidx = std::stoull(result[0][0]);
				m_sql.SetDeviceOptions(ullidx, m_sql.BuildDeviceOptions(new_options, false));
			}
			else
			{
				// Update
				UpdateValueInt(m_HwdID, pSensor->unique_id.c_str(), Unit, pSensor->devType, pSensor->subType, pSensor->SignalLevel, pSensor->BatteryLevel, pSensor->nValue,
					pSensor->sValue.c_str(), result[0][1]);

				if (bHaveTemp)
				{
					uint64_t DevRowIdx = std::stoull(result[0][0]);
					uint64_t tID = ((uint64_t)(m_HwdID & 0x7FFFFFFF) << 32) | (DevRowIdx & 0x7FFFFFFF);
					m_mainworker.m_trend_calculator[tID].AddValueAndReturnTendency(static_cast<double>(temp_current), _tTrendCalculator::TAVERAGE_TEMP);
				}
			}
		}

			return; // Don't fall through to legacy handlers
	}

	// Standalone setpoint device (when no temp topic, or legacy mode with both topics)
	if (!pSensor->temperature_command_topic.empty())
	{
		bValid = InsertUpdateSetpoint(
			pSensor,
			pSensor->temperature_command_topic,
			pSensor->temperature_state_topic,
			pSensor->temperature_state_template,
			CLIMATE_TEMP_SETPOINT_UNIT,
			message);
	}

	// Standalone temp device (when no setpoint topic, or legacy mode with both topics)
	bValid = true;
	if (pSensor->current_temperature_topic == topic)
	{
		double temp_current = 0;
		if (bIsJSON)
		{
			//Current temperature
			if (!pSensor->current_temperature_template.empty())
			{
				std::string tstring = GetValueFromTemplate(root, pSensor->current_temperature_template, isNull);
				if (tstring.empty())
				{
					//No current temperature provided
					//Log(LOG_ERROR, "Climate device unhandled current_temperature_template (%s)", pSensor->unique_id.c_str());
					bValid = false;
				}
				temp_current = static_cast<double>(atof(tstring.c_str()));
			}
		}
		else
			temp_current = static_cast<double>(atof(qMessage.c_str()));

		if (bValid)
		{
			std::string szUnit = pSensor->temperature_unit;
			stdlower(szUnit);
			if (
				(szUnit == "°f")
				|| (szUnit == "\xB0" "f")
				|| (szUnit == "f")
				|| (szUnit == "?f")
				)
			{
				// Convert back to Celsius
				temp_current = ConvertToCelsius(temp_current);
			}

			pSensor->devType = pTypeTEMP;
			pSensor->subType = sTypeTEMP1;

			pSensor->nValue = 0;

			//Calibration (Calibration tab AddjValue) is now applied centrally by CSQLHelper::UpdateValueInt,
			//keyed on the actual row being written below (pTypeTEMP/sTypeSetpoint at CLIMATE_TEMP_SETPOINT_UNIT).
			pSensor->sValue = std_format("%.1f", temp_current);

			pSensor->subType = sTypeSetpoint;

			int Unit = CLIMATE_TEMP_SETPOINT_UNIT;

			std::vector<std::vector<std::string>> result;
			result = m_sql.safe_query("SELECT ID, Name, nValue, sValue FROM DeviceStatus WHERE (HardwareID==%d) AND (DeviceID=='%q') AND (Unit == %d) AND (Type==%d) AND (Subtype==%d)", m_HwdID,
				pSensor->unique_id.c_str(), Unit, pSensor->devType, pSensor->subType);
			if (result.empty())
			{
				// Insert
				if (!m_sql.m_bAcceptNewHardware)
				{
					Log(LOG_NORM, "Accept new hardware disabled. Ignoring new sensor %s", pSensor->name.c_str());
					return;
				}
				int iUsed = (m_bEnableNewDevicesByDefault && pSensor->bEnabled_by_default) ? 1 : 0;
				m_sql.safe_query("INSERT INTO DeviceStatus (HardwareID, OrgHardwareID, DeviceID, Unit, Type, SubType, SignalLevel, BatteryLevel, Name, Used, nValue, sValue) "
					"VALUES (%d, %d, '%q', %d, %d, %d, %d, %d, '%q', %d, %d, '%q')",
					m_HwdID, 0, pSensor->unique_id.c_str(), Unit, pSensor->devType, pSensor->subType, pSensor->SignalLevel, pSensor->BatteryLevel, pSensor->name.c_str(), iUsed,
					pSensor->nValue, pSensor->sValue.c_str());
			}
			else
			{
				// Update
				UpdateValueInt(m_HwdID, pSensor->unique_id.c_str(), Unit, pSensor->devType, pSensor->subType, pSensor->SignalLevel, pSensor->BatteryLevel, pSensor->nValue,
					pSensor->sValue.c_str(), result[0][1]);

				uint64_t DevRowIdx = std::stoull(result[0][0]);
				uint64_t tID = ((uint64_t)(m_HwdID & 0x7FFFFFFF) << 32) | (DevRowIdx & 0x7FFFFFFF);
				m_mainworker.m_trend_calculator[tID].AddValueAndReturnTendency(static_cast<double>(temp_current), _tTrendCalculator::TAVERAGE_TEMP);
			}
		}
	}
}

void MQTTAutoDiscover::handle_auto_discovery_text(_tMQTTASensor* pSensor, const struct mosquitto_message* message)
{
	pSensor->devType = pTypeGeneral;
	pSensor->subType = sTypeTextStatus;
	pSensor->nValue = 0;
	pSensor->sValue = pSensor->last_value;

	auto result = m_sql.safe_query("SELECT ID, Name, nValue, sValue FROM DeviceStatus WHERE (HardwareID==%d) AND (DeviceID=='%q') AND (Unit == %d) AND (Type==%d) AND (Subtype==%d)", m_HwdID,
		pSensor->unique_id.c_str(), 1, pSensor->devType, pSensor->subType);
	if (result.empty())
	{
		// Insert
		if (!m_sql.m_bAcceptNewHardware)
		{
			Log(LOG_NORM, "Accept new hardware disabled. Ignoring new sensor %s", pSensor->name.c_str());
			return;
		}
		int iUsed = (m_bEnableNewDevicesByDefault && pSensor->bEnabled_by_default) ? 1 : 0;
		m_sql.safe_query("INSERT INTO DeviceStatus (HardwareID, OrgHardwareID, DeviceID, Unit, Type, SubType, SignalLevel, BatteryLevel, Name, Used, nValue, sValue) "
			"VALUES (%d, %d, '%q', 1, %d, %d, %d, %d, '%q', %d, %d, '%q')",
			m_HwdID, 0, pSensor->unique_id.c_str(), pSensor->devType, pSensor->subType, pSensor->SignalLevel, pSensor->BatteryLevel, pSensor->name.c_str(), iUsed,
			pSensor->nValue, pSensor->sValue.c_str());
	}
	else
	{
		// Update
		std::string szIdx = result[0].at(0);
		std::string devname = result[0].at(1);
		std::string oldsValue = result[0].at(3);
		if (pSensor->bForce_update || oldsValue != pSensor->sValue)
		{
			//Prevent log entry
			//m_sql.safe_query(
				//"UPDATE DeviceStatus SET sValue='%q', LastUpdate='%s' WHERE (ID = %s)", pSensor->sValue.c_str(), TimeToString(nullptr, TF_DateTime).c_str(), szIdx.c_str());

			UpdateValueInt(m_HwdID, pSensor->unique_id.c_str(), 1, pSensor->devType, pSensor->subType, pSensor->SignalLevel, pSensor->BatteryLevel, pSensor->nValue,
				pSensor->sValue.c_str(), result[0][0]);
		}
	}
}

void MQTTAutoDiscover::handle_auto_discovery_ir_code(_tMQTTASensor* pSensor)
{
	if (pSensor->last_value.empty())
		return;

	uint64_t c64 = Crc64((const uint8_t*)pSensor->last_value.c_str(), pSensor->last_value.size());
	std::string c64_hex = int_to_hex(c64);
	std::string devID = std_format("%s_ir:%s", pSensor->unique_id.c_str(), c64_hex.c_str());
	std::string devName = std_format("IR Code: %s", c64_hex.c_str());

	auto result = m_sql.safe_query("SELECT ID, Name, Options FROM DeviceStatus WHERE (HardwareID==%d) AND (DeviceID=='%q') AND (Unit == %d) AND (Type==%d) AND (Subtype==%d)", m_HwdID,
		devID.c_str(), 1, pSensor->devType, pSensor->subType);
	if (result.empty())
	{
		// Insert
		if (!m_sql.m_bAcceptNewHardware)
		{
			Log(LOG_NORM, "Accept new hardware disabled. Ignoring new sensor %s", pSensor->name.c_str());
			return;
		}
		int iUsed = (m_bEnableNewDevicesByDefault && pSensor->bEnabled_by_default) ? 1 : 0;
		m_sql.safe_query("INSERT INTO DeviceStatus (HardwareID, OrgHardwareID, DeviceID, Unit, Type, SubType, SignalLevel, BatteryLevel, Name, Used, nValue, Options) "
			"VALUES (%d, %d, '%q', 1, %d, %d, %d, %d, '%q', %d, %d, '%q')",
			m_HwdID, 0, devID.c_str(), pSensor->devType, pSensor->subType, pSensor->SignalLevel, pSensor->BatteryLevel, devName.c_str(), iUsed,
			pSensor->nValue, pSensor->sValue.c_str());
	}
}


void MQTTAutoDiscover::InsertUpdateSwitch(_tMQTTASensor* pSensor)
{
	pSensor->devUnit = 1;
	pSensor->devType = pTypeGeneralSwitch;
	pSensor->subType = sSwitchGeneralSwitch;

	if (pSensor->component_type == "cover")
	{
		UpdateBlindPosition(pSensor);
		return;
	}

	int iUsed = (m_bEnableNewDevicesByDefault && pSensor->bEnabled_by_default) ? 1 : 0;
	std::string szSwitchCmd = pSensor->last_value;
	int level = 0;
	bool bHaveActionLevel = false;
	int switchType = STYPE_OnOff;
	std::string szSensorName = pSensor->name;

	if ((pSensor->bColor_mode) || (!pSensor->supported_color_modes.empty()))
	{
		pSensor->devType = pTypeColorSwitch;
		pSensor->subType = sTypeColor_RGB;

		bool bHaveBrightness = (
			(pSensor->supported_color_modes.find("brightness") != pSensor->supported_color_modes.end())
			|| (pSensor->bBrightness)
			);
		bool bHaveColor = (
			(pSensor->bColor_mode)
			|| (pSensor->supported_color_modes.find("xy") != pSensor->supported_color_modes.end())
			|| (pSensor->supported_color_modes.find("rgb") != pSensor->supported_color_modes.end())
			|| (pSensor->supported_color_modes.find("rgbw") != pSensor->supported_color_modes.end())
			|| (pSensor->supported_color_modes.find("rgbww") != pSensor->supported_color_modes.end())
			|| (pSensor->supported_color_modes.find("rgbcct") != pSensor->supported_color_modes.end())
			);
		bool bHaveColorTemp = (pSensor->supported_color_modes.find("color_temp") != pSensor->supported_color_modes.end());

		if (bHaveColor)
		{
			if (pSensor->supported_color_modes.find("rgbw") != pSensor->supported_color_modes.end())
			{
				pSensor->subType = sTypeColor_RGB_W_Z;
			}
			else if ((pSensor->supported_color_modes.find("rgb") != pSensor->supported_color_modes.end())
				&& (pSensor->supported_color_modes.find("white") != pSensor->supported_color_modes.end()))
			{
				// Per the HA MQTT Light spec, "white" denotes a single white channel and is
				// mutually exclusive with "color_temp"; a device with two white channels
				// advertises "color_temp" (handled below) or "rgbww". Z-Wave JS emits a
				// coldWhite/warmWhite color_temp_command_template even for single-white
				// devices, so scanning that template is ambiguous. Treat
				// supported_color_modes as authoritative.
				if (bHaveColorTemp)
				{
					pSensor->subType = sTypeColor_RGB_CW_WW_Z;
				}
				else
				{
					pSensor->subType = sTypeColor_RGB_W_Z;
				}
			}
			else if (
				(pSensor->supported_color_modes.find("rgbww") != pSensor->supported_color_modes.end())
				|| (pSensor->supported_color_modes.find("rgb") != pSensor->supported_color_modes.end() && bHaveColorTemp)
				|| (pSensor->supported_color_modes.find("xy") != pSensor->supported_color_modes.end() && bHaveColorTemp)
				)
			{
				pSensor->subType = sTypeColor_RGB_CW_WW_Z;
			}
			else if (
				(pSensor->supported_color_modes.find("rgb") != pSensor->supported_color_modes.end() && !bHaveColorTemp)
				|| (pSensor->supported_color_modes.find("xy") != pSensor->supported_color_modes.end() && !bHaveColorTemp)
				)
			{
				pSensor->subType = sTypeColor_RGB;
			}
			else if (
				(pSensor->supported_color_modes.find("rgbcct") != pSensor->supported_color_modes.end())
				|| (pSensor->supported_color_modes.find("hs") != pSensor->supported_color_modes.end())
				)
			{
				pSensor->subType = sTypeColor_RGB_CW_WW;
			}
			else if (bHaveColorTemp)
			{
				pSensor->subType = sTypeColor_CW_WW;
			}
			else
			{
				//assume RGB
				pSensor->subType = sTypeColor_RGB;
				//Log(LOG_ERROR, "Unhandled color switch type '%s' (%s)", std_map_to_string(pSensor->supported_color_modes).c_str(), pSensor->name.c_str());
				//return;
			}
		}
		else if (bHaveColorTemp)
		{
			pSensor->subType = sTypeColor_CW_WW;
		}
		else if (bHaveBrightness)
		{
			//a normal dimmer
			pSensor->devType = pTypeGeneralSwitch;
			pSensor->subType = sSwitchGeneralSwitch;
		}
		else
		{
			Log(LOG_ERROR, "Unhandled color switch type '%s' (%s)", std_map_to_string(pSensor->supported_color_modes).c_str(), pSensor->name.c_str());
			return;
		}
		switchType = STYPE_Dimmer;
	}
	else if (
		(pSensor->bBrightness)
		|| (!pSensor->brightness_command_topic.empty())
		|| (!pSensor->brightness_state_topic.empty())
		)
	{
		switchType = STYPE_Dimmer;
	}
	else if (!pSensor->percentage_command_topic.empty())
	{
		switchType = STYPE_Dimmer;
	}
	else if (
		(pSensor->component_type == "binary_sensor")
		|| (pSensor->component_type == "device_automation")
		)
	{
		if (
			(pSensor->object_id.find("_status") != std::string::npos)
			|| (pSensor->object_id.find("_unknown") != std::string::npos)
			|| (pSensor->object_id.find("tamper") != std::string::npos)
			)
		{
			//Don't add these into our system used
			iUsed = 0;
		}
	}
	if (pSensor->object_id == "occupancy")
		switchType = STYPE_Motion;
	else if (pSensor->object_id == "motion")
		switchType = STYPE_Motion;
	else if (pSensor->object_id == "contact")
		switchType = STYPE_DoorContact;
	else if (pSensor->object_id == "smoke")
		switchType = STYPE_SMOKEDETECTOR;
	else if (pSensor->object_id == "door-window")
		switchType = STYPE_DoorContact;
	else if (pSensor->object_id == "door_state")
		switchType = STYPE_DoorContact;
	else if (pSensor->component_type == "binary_sensor" && !pSensor->device_class.empty() && pSensor->device_class == "door")
		switchType = STYPE_DoorContact;
	else if (pSensor->component_type == "binary_sensor" && !pSensor->device_class.empty() && pSensor->device_class == "motion")
		switchType = STYPE_Motion;
	else if (pSensor->component_type == "lock")
		switchType = STYPE_DoorLock;
	else if (
		(pSensor->value_template == "action")
		|| (pSensor->object_id.find("action") == 0)
		|| (pSensor->object_id.find("click") == 0)
		|| (pSensor->value_template == "click")
		)
	{
		//Scene devices
		if (pSensor->last_value.empty())
			return;
		if (pSensor->last_value == "on")
		{
			pSensor->devUnit = 1;
			switchType = STYPE_PushOn;
			szSwitchCmd = "on";
		}
		else if (pSensor->last_value == "off")
		{
			pSensor->devUnit = 2;
			switchType = STYPE_PushOff;
			szSwitchCmd = "off";
		}
		else if (pSensor->last_value == "brightness_up")
		{
			pSensor->devUnit = 3;
			switchType = STYPE_PushOn;
			szSwitchCmd = "on";
		}
		else if (pSensor->last_value == "brightness_down")
		{
			pSensor->devUnit = 4;
			switchType = STYPE_PushOff;
			szSwitchCmd = "off";
		}
		else {
			//Assume action trigger
			pSensor->devUnit = Crc8_strMQ(0, (uint8_t*)pSensor->last_value.c_str(), pSensor->last_value.size());
			switchType = STYPE_PushOn;
			szSwitchCmd = "on";
		}
		szSensorName += "_" + pSensor->last_value;

		// Rotary and scroll controls (IKEA BILRESA/SOMRIG, Aqara cube, ...) send how far
		// they were turned as action_level (0..255) next to the action name. Keep it as
		// the level of the action's push button so scripts can read it; the button
		// itself has no level of its own to lose.
		if (pSensor->bIsJSON)
		{
			Json::Value jPayload;
			if (ParseJSon(pSensor->last_json_value, jPayload) && jPayload.isObject() && jPayload["action_level"].isNumeric())
			{
				const int iActionLevel = jPayload["action_level"].asInt();
				level = std::max(0, std::min(100, (int)round((100.0 / 255.0) * iActionLevel)));
				bHaveActionLevel = true;
			}
		}
	}
	else if (pSensor->object_id.find("scene_state_scene") != std::string::npos)
	{
		pSensor->devUnit = atoi(pSensor->last_value.c_str());
		switchType = STYPE_PushOn;
		szSensorName += "_" + pSensor->last_value;
		szSwitchCmd = "on";
	}
	else if (pSensor->object_id.find("battery") != std::string::npos)
	{
		//99,9% also received as percentage, so don't add this as 'used'
		iUsed = 0;
	}
	else if (pSensor->component_type == "button")
	{
		switchType = STYPE_PushOn;
		if (!pSensor->payload_press.empty())
			szSwitchCmd = pSensor->payload_press;
		else
			szSwitchCmd = "on";
	}
	if (
		(pSensor->unique_id.find("child_lock") != std::string::npos)
		|| (pSensor->unique_id.find("indicator_mode") != std::string::npos)
		)
	{
		//don't add these as used by default
		iUsed = 0;
	}


	std::vector<std::vector<std::string>> result;
	result = m_sql.safe_query("SELECT ID, Name, nValue, sValue, Color, SubType, SwitchType FROM DeviceStatus WHERE (HardwareID==%d) AND (DeviceID=='%q') AND (Unit==%d)", m_HwdID, pSensor->unique_id.c_str(), pSensor->devUnit);
	if (result.empty())
	{
		// New switch, add it to the system
		if (!m_sql.m_bAcceptNewHardware)
		{
			Log(LOG_NORM, "Accept new hardware disabled. Ignoring new sensor %s", pSensor->name.c_str());
			return;
		}
		m_sql.safe_query("INSERT INTO DeviceStatus (HardwareID, OrgHardwareID, DeviceID, Unit, Type, SubType, switchType, SignalLevel, BatteryLevel, Name, Used, nValue, sValue) "
			"VALUES (%d, %d, '%q', %d, %d, %d, %d, %d, %d, '%q', %d, %d, '%q')",
			m_HwdID, 0, pSensor->unique_id.c_str(), pSensor->devUnit, pSensor->devType, pSensor->subType, switchType, pSensor->SignalLevel, pSensor->BatteryLevel, szSensorName.c_str(), iUsed, 0, "0");
		result = m_sql.safe_query("SELECT ID,Name,nValue,sValue,Color,SubType, SwitchType FROM DeviceStatus WHERE (HardwareID==%d) AND (DeviceID=='%q') AND (Unit==%d)", m_HwdID, pSensor->unique_id.c_str(), pSensor->devUnit);
	}
	if (result.empty())
		return; // should not happen!

	if (pSensor->last_value.empty())
		return;

	std::string szIdx = result[0][0];
	uint64_t DevRowIdx = std::stoull(szIdx);
	std::string szDeviceName = result[0][1];
	int nValue = atoi(result[0][2].c_str());
	std::string sValue = result[0][3];
	std::string sColor = result[0][4];
	int subType = atoi(result[0][5].c_str());
	_eSwitchType sSwitchType = (_eSwitchType)atoi(result[0][6].c_str());

	if (pSensor->subType != subType)
		m_sql.UpdateDeviceValue("SubType", subType, szIdx);
	pSensor->subType = subType;

	bool bHaveColorChange = false;
	bool bDoNotUpdateLevel = false;
	bool bHaveLevelChange = false;

	_tColor color_new;
	color_new.mode = ColorModeCustom;

	if (
		(switchType != STYPE_PushOn)
		&& (switchType != STYPE_PushOff)
		)
	{
		bool bOn = false;
		bool bIsJSON = false;
		bool bReceivedFanSpeed = false;
		Json::Value root;
		if (pSensor->bIsJSON)
		{
			bool ret = ParseJSon(pSensor->last_json_value, root);
			if (ret)
			{
				bIsJSON = root.isObject();
			}
		}

		_tColor color_old;
		color_old.mode = ColorModeCustom;

		if (bIsJSON)
		{
			bool bReceivedLevel = false;

			if (root["value"].isObject() && (!root["value"]["red"].empty() && root["value"]["r"].empty()))
			{
				// Color values are defined in "value" object instead of "color" as expected by domoticz (e.g. Fibaro FGRGBW)
				root["color"] = root["value"];
				root.removeMember("value");
			}

			if (root["color"].isObject() && !root["color"]["red"].empty())
			{
				// The device uses "red", "green"... to specify the color components, default for domoticz would be "r", "g"... (e.g. Fibaro FGRGBW)
				JSonRenameKey(root["color"], "red", "r");
				JSonRenameKey(root["color"], "green", "g");
				JSonRenameKey(root["color"], "blue", "b");
				JSonRenameKey(root["color"], "warmWhite", "w");
				JSonRenameKey(root["color"], "coldWhite", "c");
			}

			if (
				root["state"].empty() && root["color"].isObject()
				&& (!pSensor->state_topic.empty())
				&& (pSensor->state_topic != pSensor->last_topic)
				)
			{
				// The on/off state has its own topic (e.g. Z-Wave JS UI, where the color stays set while the
				// level is 0), so a color report keeps the current state
				root["state"] = (nValue != gswitch_sOff) ? pSensor->payload_on : pSensor->payload_off;
			}
			else if (root["state"].empty() && root["color"].isObject())
			{
				// The on/off state is omitted in the message, so guess it from the color components (e.g. Fibaro FGRGBW)
				int r = root["color"]["r"].asInt();
				int g = root["color"]["g"].asInt();
				int b = root["color"]["b"].asInt();
				int w = root["color"]["w"].asInt();
				int c = root["color"]["c"].asInt();
				if (r == 0 && g == 0 && b == 0 && w == 0 && c == 0)
				{
					root["state"] = pSensor->payload_off;
				}
				else
					root["state"] = pSensor->payload_on;
			}

			bool bHandledValue = false;
			if (!pSensor->state_value_template.empty())
			{
				if (pSensor->state_topic == pSensor->last_topic)
				{
					bool isNull = false;
					std::string szValue = GetValueFromTemplate(root, pSensor->state_value_template, isNull);
					if (!szValue.empty())
					{
						bHandledValue = true;
						if (PayloadMatches(szValue, pSensor->state_on))
							szSwitchCmd = pSensor->payload_on;
						else if (PayloadMatches(szValue, pSensor->state_off))
							szSwitchCmd = pSensor->payload_off;
						else
							szSwitchCmd = szValue;
					}
				}
			}
			else if (!pSensor->value_template.empty())
			{
				if (pSensor->state_topic == pSensor->last_topic)
				{
					bool isNull = false;
					std::string szValue = GetValueFromTemplate(root, pSensor->value_template, isNull);
					if (!szValue.empty())
					{
						bHandledValue = true;
						if (PayloadMatches(szValue, pSensor->state_on))
							szSwitchCmd = pSensor->payload_on;
						else if (PayloadMatches(szValue, pSensor->state_off))
							szSwitchCmd = pSensor->payload_off;
						else if (PayloadMatches(szValue, pSensor->state_locked))
							szSwitchCmd = pSensor->payload_on;
						else if (PayloadMatches(szValue, pSensor->state_unlocked))
							szSwitchCmd = pSensor->payload_off;
						else
							szSwitchCmd = szValue;
					}
				}
			}
			if (!bHandledValue)
			{
				if ((!root["state"].empty()) && (pSensor->value_template.empty()))
				{
					szSwitchCmd = root["state"].asString();
				}
				else if (!root["value"].empty())
				{
					szSwitchCmd = root["value"].asString();
					if (
						(szSwitchCmd != pSensor->payload_on)
						&& (szSwitchCmd != pSensor->payload_off)
						)
					{
						if (is_number(szSwitchCmd))
						{
							//must be a level
							level = atoi(szSwitchCmd.c_str());
							bReceivedLevel = true;

							if (pSensor->bHave_brightness_scale)
								level = (int)round((100.0 / pSensor->brightness_scale) * level);

							if (level == 0)
								szSwitchCmd = "off";
							else if (level == 100)
								szSwitchCmd = "on";
							else
								szSwitchCmd = "Set Level";
						}
					}
				}
			}

			// A fan that reports its speed in the same json message as its state (like zigbee2mqtt)
			if (
				(pSensor->component_type == "fan")
				&& (pSensor->percentage_state_topic == pSensor->last_topic)
				&& (!pSensor->percentage_value_template.empty())
				)
			{
				bool isNull = false;
				std::string szSpeed = GetValueFromTemplate(root, pSensor->percentage_value_template, isNull);
				if (is_number(szSpeed))
				{
					level = (int)round(atof(szSpeed.c_str()) * (100.0 / (pSensor->speed_range_max - pSensor->speed_range_min)));
					if (level > 100)
						level = 100;
					bReceivedFanSpeed = true;
				}
			}
			// The level arrives on brightness_state_topic through brightness_value_template (e.g. Z-Wave JS UI
			// dimmers, where state and brightness share one topic and the state template only says ON/OFF)
			if (
				(!bReceivedLevel)
				&& (pSensor->brightness_state_topic == pSensor->last_topic)
				&& (!pSensor->brightness_value_template.empty())
				&& (pSensor->brightness_scale > 0)
				)
			{
				bool isNull = false;
				std::string szLevel = GetValueFromTemplate(root, pSensor->brightness_value_template, isNull);
				if ((!isNull) && is_number(szLevel))
				{
					level = (int)round((100.0 / pSensor->brightness_scale) * atof(szLevel.c_str()));
					if (level > 100)
						level = 100;
					else if (level < 0)
						level = 0;
					bReceivedLevel = true;
					if (
						(szSwitchCmd != pSensor->payload_on)
						&& (szSwitchCmd != pSensor->payload_off))
					{
						if (level == 0)
							szSwitchCmd = pSensor->payload_off;
						else if (level == 100)
							szSwitchCmd = pSensor->payload_on;
						else
							szSwitchCmd = "Set Level";
					}
					else if ((szSwitchCmd == pSensor->payload_on) && (level > 0) && (level < 100))
					{
						szSwitchCmd = "Set Level";
					}
				}
			}
			if (!root["brightness"].empty())
			{
				float dLevel = (100.F / pSensor->brightness_scale) * root["brightness"].asInt();
				level = (int)round(dLevel);
				bReceivedLevel = true;
				if (
					(szSwitchCmd != pSensor->payload_on)
					&& (szSwitchCmd != pSensor->payload_off))
				{
					if (level == 0)
						szSwitchCmd = pSensor->payload_off;
					else if (level == 100)
						szSwitchCmd = pSensor->payload_on;
					else
						szSwitchCmd = "Set Level";
				}
				else if ((szSwitchCmd == pSensor->payload_on) && (level > 0) && (level < 100))
				{
					szSwitchCmd = "Set Level";
				}
			}

			if (!root["color"].empty())
			{
				Json::Value root_color;
				bool ret = ParseJSon(sColor, root_color);
				if (ret)
				{
					if (root_color.isObject())
					{
						color_old.fromJSON(root_color);
					}
				}

				bool bReceivedColor = false;
				//for some nodes "color" = {}, in this case there could be a brightness only status
				if (!root["color"]["r"].empty())
				{
					bReceivedColor = true;
					color_new.r = root["color"]["r"].asInt();
				}
				if (!root["color"]["g"].empty())
				{
					bReceivedColor = true;
					color_new.g = root["color"]["g"].asInt();
				}
				if (!root["color"]["b"].empty())
				{
					bReceivedColor = true;
					color_new.b = root["color"]["b"].asInt();
				}
				if (!root["color"]["c"].empty())
				{
					bReceivedColor = true;
					color_new.cw = root["color"]["c"].asInt();
				}
				if (!root["color"]["w"].empty())
				{
					bReceivedColor = true;
					color_new.ww = root["color"]["w"].asInt();
				}

				if ((!root["color"]["x"].empty()) && (!root["color"]["y"].empty()))
				{
					bReceivedColor = true;
					// convert xy to rgb
					_tColor::RgbFromXY(root["color"]["x"].asDouble(), root["color"]["y"].asDouble(), color_new.r, color_new.g, color_new.b);
				}
				if ((!root["color"]["h"].empty()) && (!root["color"]["s"].empty()))
				{
					bReceivedColor = true;
					// convert hue/sat to rgb
					float iHue = float(root["color"]["h"].asDouble()) * 360.0F / 65535.0F;
					float iSat = float(root["color"]["s"].asDouble()) / 254.0F;
					int r = 0;
					int g = 0;
					int b = 0;
					hsb2rgb(iHue, iSat, 1.0F, r, g, b, 255);
					color_new.r = (uint8_t)r;
					color_new.g = (uint8_t)g;
					color_new.b = (uint8_t)b;
				}

				if (!root["color_temp"].empty())
				{
					bReceivedColor = true;
					float CT = root["color_temp"].asFloat();
					float iCt = ((float(CT) - pSensor->min_mireds) / (pSensor->max_mireds - pSensor->min_mireds)) * 255.0F;
					_tColor color_CT = _tColor((uint8_t)round(iCt), ColorModeTemp);
					color_new.t = color_CT.t;
					color_new.cw = color_CT.cw;
					color_new.ww = color_CT.ww;
				}

				std::string szColorOld = color_old.toJSONString();
				std::string szColorNew = color_new.toJSONString();
				bHaveColorChange = szColorOld != szColorNew;
				if (bReceivedColor)
					bDoNotUpdateLevel = true;
			}
			else if (!root["color_temp"].empty())
			{
				float CT = root["color_temp"].asFloat();
				float iCt = ((float(CT) - pSensor->min_mireds) / (pSensor->max_mireds - pSensor->min_mireds)) * 255.0F;
				color_new = _tColor((uint8_t)round(iCt), ColorModeTemp);
				std::string szColorOld = color_old.toJSONString();
				std::string szColorNew = color_new.toJSONString();
				bHaveColorChange = szColorOld != szColorNew;
				bDoNotUpdateLevel = true;
			}

			// A light that reports color and brightness on separate state topics (e.g. Fibaro
			// FGRGBW via Z-Wave JS) sends color messages without a level. Keep the stored level
			// so such a message only changes the color and on/off state, not the brightness.
			if (bDoNotUpdateLevel && !bReceivedLevel)
				level = atoi(sValue.c_str());
		}
		else
		{
			//not json
			if (is_number(szSwitchCmd))
			{
				//must be a level
				level = atoi(szSwitchCmd.c_str());
				if (pSensor->component_type == "binary_sensor" && szSwitchCmd == pSensor->payload_off)
					szSwitchCmd = "off";
				else if (pSensor->component_type == "binary_sensor" && szSwitchCmd == pSensor->payload_on)
					szSwitchCmd = "on";
				else if (pSensor->component_type == "lock" && szSwitchCmd == pSensor->state_unlocked)
					szSwitchCmd = "off";
				else if (pSensor->component_type == "lock" && szSwitchCmd == pSensor->state_locked)
					szSwitchCmd = "on";
				else if (pSensor->component_type == "lock" && !pSensor->value_template.empty())
					// ignore states defined in the value template until value_template support is built in
					return;

				else
				{
					if (level == 0)
						szSwitchCmd = "off";
					else {
						szSwitchCmd = "Set Level";

						if (pSensor->component_type == "fan")
							level = (int)round(level * (100.0 / (pSensor->speed_range_max - pSensor->speed_range_min)));
						else if (pSensor->bHave_brightness_scale)
							level = (int)round((100.0 / pSensor->brightness_scale) * level);
						else if (!pSensor->percentage_value_template.empty())
						{
							level = (int)round((100.0 / 255) * level);
						}
					}
				}
			}
			else
			{
				if (pSensor->component_type == "binary_sensor")
				{
					if (PayloadMatches(szSwitchCmd, pSensor->payload_off))
						szSwitchCmd = "off";
					else if (PayloadMatches(szSwitchCmd, pSensor->payload_on))
						szSwitchCmd = "on";
				}
				else if (pSensor->component_type == "lock")
				{
					if (szSwitchCmd == pSensor->state_unlocked)
						szSwitchCmd = "off";
					else if (szSwitchCmd == pSensor->state_locked)
						szSwitchCmd = "on";
				}
				else if (pSensor->component_type == "fan")
				{
					if (szSwitchCmd == pSensor->payload_off)
						szSwitchCmd = "off";
					else if (szSwitchCmd == pSensor->payload_on)
						szSwitchCmd = "on";
				}
			}
		}

		if (level > 100)
			level = 100;

		int slevel = atoi(sValue.c_str());
		bHaveLevelChange = (slevel != level);


		if (PayloadMatches(szSwitchCmd, pSensor->payload_on))
			bOn = true;
		else if (PayloadMatches(szSwitchCmd, pSensor->payload_off))
			bOn = false;
		else
			bOn = (szSwitchCmd == "on") || (szSwitchCmd == "ON") || (szSwitchCmd == "true") || (szSwitchCmd == "Set Level");

		// check if we have a change, if not do not update it
		if (
			(switchType != STYPE_PushOn)
			&& (switchType != STYPE_PushOff)
			)
		{
			if ((!bOn) && (nValue == 0))
			{
				if (!bHaveLevelChange)
				{
					if (!bHaveColorChange)
						return;
				}
			}
			if ((bOn && (nValue != 0)))
			{
				// Check Level
				int slevel = atoi(sValue.c_str());
				if (slevel == level)
				{
					if (!bHaveColorChange)
						return;
				}
			}
		}
		sValue = std_format("%d", level);

		// For fans with separate state and percentage topics, only update the relevant value
		if (pSensor->component_type == "fan")
		{
			if (bReceivedFanSpeed && (pSensor->last_topic == pSensor->state_topic))
			{
				// State and speed in one message
				if (!bOn || (level == 0))
					nValue = gswitch_sOff;
				else if (level == 100)
					nValue = gswitch_sOn;
				else
					nValue = gswitch_sSetLevel;
				bHaveLevelChange = true;
			}
			else if (pSensor->last_topic == pSensor->state_topic)
			{
				// Keep existing level
				sValue = result[0][3];
				level = atoi(sValue.c_str());
				// If turning on, set nValue based on level
				if (bOn)
				{
					if (level == 100)
						nValue = gswitch_sOn;
					else
						nValue = gswitch_sSetLevel;
					// Ensure LastLevel gets updated when turning on with a level
					bHaveLevelChange = true;
				}
				else
				{
					nValue = gswitch_sOff;
				}
			}
			else if (pSensor->last_topic == pSensor->percentage_state_topic)
			{
				// Keep existing on/off state - read current nValue
				int currentNValue = atoi(result[0][2].c_str());
				// Preserve whether it's on (1) or off (0), but update level representation
				if (currentNValue == gswitch_sOff)
				{
					nValue = gswitch_sOff;
				}
				else
				{
					// It's on - set nValue based on level
					if (level == 100)
						nValue = gswitch_sOn;
					else
						nValue = gswitch_sSetLevel;
					// Ensure LastLevel gets updated when fan is on
					bHaveLevelChange = true;
				}
			}
		}
		else if (pSensor->devType != pTypeColorSwitch)
		{
			if (szSwitchCmd == "Set Level")
			{
				nValue = gswitch_sSetLevel;
			}
			else
			{
				nValue = (bOn) ? gswitch_sOn : gswitch_sOff;
			}
		}
		else
		{
			if (
				(szSwitchCmd == "Set Level")
				|| (bOn && (level > 0) && (sValue != pSensor->payload_on))
				)
			{
				nValue = Color_SetBrightnessLevel;
			}
			else
				nValue = (bOn) ? Color_LedOn : Color_LedOff;
		}
	}
	else if (switchType == STYPE_PushOn)
	{
		nValue = gswitch_sOn;
		if (bHaveActionLevel)
		{
			// "Set Level: n %" carries the value through to the UI, dzVents (level) and
			// the event system; a plain "On" would drop it.
			nValue = gswitch_sSetLevel;
			bHaveLevelChange = (atoi(sValue.c_str()) != level);
			sValue = std_format("%d", level);
		}
	}
	else if (switchType == STYPE_PushOff)
	{
		nValue = gswitch_sOff;
	}

	pSensor->nValue = nValue;
	pSensor->sValue = sValue;

	// UpdateValueInt() fires the device event synchronously, and the event reads the color
	// from the database, so store it first. Write it without UpdateDeviceValue(): that would
	// publish the new color with the previous state, and UpdateValueInt() publishes the
	// complete new state anyway.
	if (bHaveColorChange)
		m_sql.safe_query("UPDATE DeviceStatus SET Color='%q' WHERE (ID == %s)", color_new.toJSONString().c_str(), szIdx.c_str());
	UpdateValueInt(m_HwdID, pSensor->unique_id.c_str(), pSensor->devUnit, pSensor->devType, pSensor->subType, pSensor->SignalLevel, pSensor->BatteryLevel, pSensor->nValue, pSensor->sValue.c_str(),
		szDeviceName);
	if (bHaveLevelChange && !bDoNotUpdateLevel)
		m_sql.UpdateDeviceValue("LastLevel", level, szIdx);
}

bool MQTTAutoDiscover::SendSwitchCommand(const std::string& DeviceID, const std::string& DeviceName, int Unit, std::string command, int level, _tColor color, const std::string& user)
{
	if (m_discovered_sensors.find(DeviceID) == m_discovered_sensors.end())
	{
		//could be an IR device
		if (DeviceID.find("_ir:") != std::string::npos)
			return SendIRCommand(DeviceID, DeviceName, Unit, command, level, color, user);

		Log(LOG_ERROR, "Switch not found!? (%s/%s)", DeviceID.c_str(), DeviceName.c_str());
		return false;
	}
	_tMQTTASensor* pSensor = &m_discovered_sensors[DeviceID];
	if (!user.empty())
	{
		pSensor->pending_user = user;
		pSensor->pending_user_time = time(nullptr);
	}

	if (pSensor->component_type == "cover")
		return SendCoverCommand(pSensor, DeviceName, command, level, user);

	if (
		(pSensor->component_type != "switch")
		&& (pSensor->component_type != "light")
		&& (pSensor->component_type != "climate")
		&& (pSensor->component_type != "select")
		&& (pSensor->component_type != "lock")
		&& (pSensor->component_type != "button")
		&& (pSensor->component_type != "fan")
		)
	{
		Log(LOG_ERROR, "sending switch commands for switch type '%s' is not supported (yet...) (%s/%s)", pSensor->component_type.c_str(), DeviceID.c_str(), DeviceName.c_str());
		return false;
	}

	std::string szSendValue;
	std::string command_topic = pSensor->command_topic;
	SwitchCommands eCommand = SwitchCommands::COMMAND_UNKNOWN;

	bool bSendBrightnessseparately = false;

	if (
		(pSensor->component_type != "climate")
		&& (pSensor->component_type != "select")
		&& (pSensor->component_type != "lock")
		&& (pSensor->component_type != "fan")
		)
	{
		if (command == "On")
		{
			eCommand = SwitchCommands::COMMAND_ON;
			szSendValue = pSensor->payload_on;
		}
		else if (command == "Off")
		{
			eCommand = SwitchCommands::COMMAND_OFF;
			szSendValue = pSensor->payload_off;
		}
		else if (command == "Stop")
		{
			eCommand = SwitchCommands::COMMAND_STOP;
			szSendValue = pSensor->payload_stop;
		}
		else if (command == "Set Level")
		{
			eCommand = SwitchCommands::COMMAND_SET_LEVEL;
			if (level == 0)
			{
				eCommand = SwitchCommands::COMMAND_OFF;
				command = "Off";
				szSendValue = pSensor->payload_off;
			}
			else if (level > 100)
				level = 100;
		}
		else if ((command == "Set Color") && (pSensor->component_type == "light"))
		{
			if (pSensor->rgb_command_topic != pSensor->brightness_command_topic)
			{
				eCommand = SwitchCommands::COMMAND_SET_LEVEL_AND_COLOR;
				bSendBrightnessseparately = !pSensor->brightness_command_topic.empty();
			}
			else
			{
				eCommand = SwitchCommands::COMMAND_SET_COLOR;
			}
		}
		else
		{
			Log(LOG_ERROR, "Switch command not supported (%s - %s/%s)", command.c_str(), DeviceID.c_str(), DeviceName.c_str());
			return false;
		}
		if (pSensor->bIsOptimistic == true)
		{
			//No feedback expected from device, set the new state in the database
			auto result = m_sql.safe_query("SELECT ID, Name, SwitchType, Options FROM DeviceStatus WHERE (HardwareID==%d) AND (DeviceID=='%q') AND (Type=%d) AND (SubType=%d) AND (Unit==%d)", m_HwdID, pSensor->unique_id.c_str(),
				pTypeGeneralSwitch, sSwitchGeneralSwitch, Unit);
			if (result.empty())
				return false;

			std::string szIdx = result[0][0];
			uint64_t DevRowIdx = std::stoull(szIdx);
			std::string szDeviceName = result[0][1];
			_eSwitchType switchtype = static_cast<_eSwitchType>(std::stoi(result[0][2]));
			std::map<std::string, std::string> options = m_sql.BuildDeviceOptions(result[0][3]);

			uint8_t nValue = 0;
			if (GetLightCommand(pSensor->devType, pSensor->subType, switchtype, command, nValue, options))
			{
				pSensor->nValue = static_cast<int>(nValue);
				//m_sql.safe_query(
					//"UPDATE DeviceStatus SET LastLevel=%d, LastUpdate='%s' WHERE (ID = %s)", level, TimeToString(nullptr, TF_DateTime).c_str(), result[0][0].c_str());
				UpdateValueInt(m_HwdID, pSensor->unique_id.c_str(), 1, pSensor->devType, pSensor->subType, pSensor->SignalLevel, pSensor->BatteryLevel,
					pSensor->nValue, std::to_string(level).c_str(), szDeviceName, true, user);
			}
		}
	}

	if (pSensor->component_type == "button")
	{
		szSendValue = pSensor->payload_press;
	}
	else if (pSensor->component_type == "lock")
	{
		if (command == "On")
			szSendValue = pSensor->payload_lock;
		else if (command == "Off")
			szSendValue = pSensor->payload_unlock;

		if (!pSensor->value_template.empty())
		{
			FixCommandTopic(command_topic, pSensor->value_template);

			std::string szRendered;
			Json::Value root;
			if (RenderCommandTemplate(pSensor->value_template, szSendValue, szRendered))
			{
				szSendValue = szRendered;
			}
			else if (SetValueWithTemplate(root, pSensor->value_template, szSendValue))
			{
				szSendValue = JSonToRawString(root);
			}
			else if (IsJinjaTemplate(pSensor->value_template) && JinjaLite::HasStatements(GetJinjaSource(pSensor->value_template)))
			{
				Log(LOG_ERROR, "%s device unhandled value_template (%s/%s)", pSensor->component_type.c_str(), DeviceID.c_str(), DeviceName.c_str());
				return false;
			}
		}
	}
	else if (pSensor->component_type == "light")
	{
		Json::Value root;

		if (eCommand == SwitchCommands::COMMAND_ON ||
			eCommand == SwitchCommands::COMMAND_OFF)
		{
			if (
				(!pSensor->brightness_value_template.empty()) //<-- GizMoCuz: this line could/should be removed?
				|| (pSensor->schema == "basic")
				)
			{
				SendMessage(pSensor->command_topic, szSendValue);
				return true;
			}
			else
			{
				if (szSendValue == "true")
					root["state"] = true;
				else if (szSendValue == "false")
					root["state"] = false;
				else
				{
					root["state"] = szSendValue;
					if (is_number(szSendValue))
						root["value"] = szSendValue;	// Required for e.g. FGRGBW color dimmer
				}
			}
		}
		if (eCommand == SwitchCommands::COMMAND_SET_LEVEL ||
			eCommand == SwitchCommands::COMMAND_SET_LEVEL_AND_COLOR)
		{
			int slevel = ground((pSensor->brightness_scale / 100.F) * level);
/*
			if (
				(pSensor->schema == "basic")
				&& (pSensor->brightness_value_template.empty())
				)
			{
				SendMessage(pSensor->command_topic, std::to_string(slevel));
				return true;
			}
*/

			if (pSensor->brightness_value_template.empty())
			{
				root["brightness"] = slevel;

				// Only include state if the device supports ON/OFF payloads
				// (some devices handle brightness without needing explicit ON/OFF commands)
				if (!pSensor->payload_on.empty() && (slevel > 0))
				{
					root["state"] = pSensor->payload_on;
				}
				else if (!pSensor->payload_off.empty() && (slevel == 0))
				{
					root["state"] = pSensor->payload_off;
				}
			}
			else
			{
				std::string szKey = GetValueTemplateKey(pSensor->brightness_value_template);

				if (!szKey.empty() && szKey == "value")
				{
					// just send the plain percentage as HA does for value in template
					// GizMoCuz: Uhm why? Why not use { "value" : 10 } as ment to be?
					root = slevel;
				}
				else if (!szKey.empty())
				{
					// in case another key was requested
					root[szKey] = slevel;
					if (pSensor->command_topic == pSensor->brightness_command_topic)
					{
						std::string szOnPayload = pSensor->payload_on;
						if (szOnPayload.find(':') != std::string::npos)
						{
							//Assume json payload
							CleanValueTemplateLegacy(szOnPayload);
							std::vector<std::string> jsonPayloads;
							StringSplit(szOnPayload, ",", jsonPayloads);
							for (const auto& itt : jsonPayloads)
							{
								std::vector<std::string> strarray;
								StringSplit(itt, ":", strarray);
								if (strarray.size() == 2)
								{
									root[strarray[0]] = strarray[1];
								}
							}
						}
					}
				}
				else
				{
					Log(LOG_ERROR, "light device unhandled brightness_value_template (%s/%s)", DeviceID.c_str(), DeviceName.c_str());
					return false;
				}
			}

			szSendValue = JSonToRawString(root);
			std::string szTopic = pSensor->command_topic;
			if (!pSensor->brightness_command_topic.empty())
				szTopic = pSensor->brightness_command_topic;
			else if (!pSensor->set_position_topic.empty())
				szTopic = pSensor->set_position_topic;

			SendMessage(szTopic, szSendValue);
			if (eCommand == SwitchCommands::COMMAND_SET_LEVEL)
			{
				// Set only level
				return true;
			}
		}
		if (eCommand == SwitchCommands::COMMAND_SET_COLOR ||
			eCommand == SwitchCommands::COMMAND_SET_LEVEL_AND_COLOR)
		{
			if (root.type() != Json::objectValue)
			{
				// Impossible to change type of the Json::Value thus create new instead.
				Json::Value nullNewRoot;
				root = nullNewRoot;
			}

			root["state"] = pSensor->payload_on;

			bool bCouldUseBrightness = false;

			// ColorModeWhite is meaningful for lights with a white channel (subtypes with a 'W');
			// the color picker only offers White mode for those, so xy/hs conversions below
			// see it in pathological cases only (a script sending mode 1 to an xy/hs light)
			if (color.mode == ColorModeRGB ||
				color.mode == ColorModeCustom ||
				color.mode == ColorModeWhite)
			{
				if (pSensor->supported_color_modes.find("xy") != pSensor->supported_color_modes.end())
				{
					double Y, x, y;
					_tColor::XYFromRGB(color.r, color.g, color.b, x, y, Y);
					root["color"]["x"] = x;
					root["color"]["y"] = y;
					bCouldUseBrightness = true;
				}
				else if (pSensor->supported_color_modes.find("hs") != pSensor->supported_color_modes.end())
				{
					float hsb[3];
					rgb2hsb(color.r, color.g, color.b, hsb);

					if (!pSensor->hs_value_template.empty())
					{
						std::string szKey = GetValueTemplateKey(pSensor->hs_value_template);
						if (!szKey.empty())
						{
							std::string hsbColor = std_format("%.0f,%.0f,%.0f", hsb[0] * 360.0F, hsb[1] * 100.0F, hsb[2] * pSensor->brightness_scale);
							root[szKey] = hsbColor;
						}
						else
						{
							Log(LOG_ERROR, "Color device unhandled hs_value_template (%s/%s)", DeviceID.c_str(), DeviceName.c_str());
							return false;
						}
					}
					else
					{
						root["color"]["h"] = hsb[0] * 360.0F;
						root["color"]["s"] = hsb[1] * 100.0F;
						bCouldUseBrightness = true;
					}
				}
				else if (
					(pSensor->bColor_mode)
					|| (pSensor->supported_color_modes.find("rgb") != pSensor->supported_color_modes.end())
					|| (pSensor->supported_color_modes.find("rgbw") != pSensor->supported_color_modes.end())
					|| (pSensor->supported_color_modes.find("rgbww") != pSensor->supported_color_modes.end())
					|| (pSensor->supported_color_modes.find("rgbcct") != pSensor->supported_color_modes.end())
					)
				{
					if (pSensor->bBrightness)
						bCouldUseBrightness = true;
					root["color"]["r"] = color.r;
					root["color"]["g"] = color.g;
					root["color"]["b"] = color.b;
				}
				uint8_t iColdWhite = color.cw;
				uint8_t iWarmWhite = color.ww;
				if (color.mode == ColorModeWhite)
				{
					// ColorModeWhite has no valid color fields: white fully on, the dim level carries the brightness
					iColdWhite = 255;
					iWarmWhite = 255;
				}
				else if (pSensor->subType == sTypeColor_RGB_W_Z)
				{
					// single white channel: state updates store it in ww, the web UI sets both cw and ww
					iColdWhite = std::max(color.cw, color.ww);
				}
				if (
					(pSensor->subType == sTypeColor_RGB_W_Z)
					|| (pSensor->subType == sTypeColor_RGB_CW_WW_Z)
					|| (pSensor->subType == sTypeColor_RGB_CW_WW)
					)
				{
					root["color"]["c"] = iColdWhite;
				}
				if (
					(pSensor->subType == sTypeColor_RGB_CW_WW_Z)
					|| (pSensor->subType == sTypeColor_RGB_CW_WW)
					)
				{
					root["color"]["w"] = iWarmWhite;
				}

				// Check if the rgb_command_template suggests to use "red", "green"... instead of the default "r", "g"... (e.g. Fibaro FGRGBW)
				if (GetLegacyTemplate(pSensor->rgb_command_template).find("red: red") != std::string::npos)
				{
					// For the Fibaro FGRGBW dimmer:
					//  "rgb_command_template": "{{ {'red': red, 'green': green, 'blue': blue}|to_json }}",  
					//	"rgb_value_template": "{{ value_json.value.red }},{{ value_json.value.green }},{{ value_json.value.blue }}",
					//  -> variables are red, green and blue, but white is missing entirely, so the template can't be used as is.
					Json::Value colorDef;
					colorDef["red"] = root["color"]["r"];
					colorDef["green"] = root["color"]["g"];
					colorDef["blue"] = root["color"]["b"];

					if (
						(pSensor->subType == sTypeColor_RGB_CW_WW_Z)
						|| (pSensor->subType == sTypeColor_RGB_CW_WW)
						)
					{
						colorDef["coldWhite"] = root["color"]["c"];
						colorDef["warmWhite"] = root["color"]["w"];
					}
					else if (pSensor->subType == sTypeColor_RGB_W_Z)
					{
						// single white channel, sent as both warm and cold white;
						// the gateway (e.g. Z-Wave JS) strips the component the device does not support
						colorDef["coldWhite"] = root["color"]["c"];
						colorDef["warmWhite"] = root["color"]["c"];
					}

					root["value"] = colorDef;
					root.removeMember("color");
				}
			}
			else if (color.mode == ColorModeTemp)
			{
				if (pSensor->supported_color_modes.find("color_temp") != pSensor->supported_color_modes.end())
				{
					//color.cw color.ww t
					float iCt = pSensor->min_mireds + ((static_cast<float>(pSensor->max_mireds - pSensor->min_mireds) / 255.0F) * color.t);
					int iCT = (int)round(iCt);
					if (!pSensor->color_temp_value_template.empty())
					{
						std::string szKey = GetValueTemplateKey(pSensor->color_temp_value_template);
						if (!szKey.empty())
							root[szKey] = iCT;
						else
						{
							Log(LOG_ERROR, "Color device unhandled color_temp_value_template (%s/%s)", DeviceID.c_str(), DeviceName.c_str());
							return false;
						}
					}
					else
						root["color_temp"] = iCT;
				}
				else if (pSensor->supported_color_modes.find("white") != pSensor->supported_color_modes.end())
				{
					Json::Value colorDef;

					colorDef["coldWhite"] = color.cw;
					colorDef["warmWhite"] = color.ww;

					root["value"] = colorDef;

				}
				bCouldUseBrightness = true;
			}
			if (!pSensor->rgb_command_topic.empty())
				command_topic = pSensor->rgb_command_topic;

			if (bCouldUseBrightness && pSensor->bBrightness && !bSendBrightnessseparately)
			{
				int slevel = (int)round((pSensor->brightness_scale / 100.0F) * level);

				if (!pSensor->brightness_value_template.empty())
				{
					std::string szKey = GetValueTemplateKey(pSensor->brightness_value_template);
					if (!szKey.empty())
					{
						root[szKey] = slevel;
					}
					else
					{
						Log(LOG_ERROR, "Color device unhandled brightness_value_template (%s/%s)", DeviceID.c_str(), DeviceName.c_str());
						return false;
					}
				}
				else
					root["brightness"] = slevel;
			}
		}

		szSendValue = JSonToRawString(root);
	}
	else if (
		(pSensor->component_type == "climate")
		|| (pSensor->component_type == "select")
		)
	{
		std::vector<std::vector<std::string>> result;
		result = m_sql.safe_query("SELECT ID FROM DeviceStatus WHERE (HardwareID==%d) AND (DeviceID=='%q') AND (Type=%d) AND (SubType=%d) AND (Unit==%d)", m_HwdID, pSensor->unique_id.c_str(),
			pTypeGeneralSwitch, sSwitchGeneralSwitch, Unit);
		if (result.empty())
			return false;

		std::string szIdx = result[0][0];

		std::map<std::string, std::string> deviceOptions = m_sql.GetDeviceOptions(szIdx);

		int iLevel = level / 10;

		std::string newState;
		std::string state_template;
		std::string szCommandTopic;

		if (pSensor->component_type == "climate")
		{
			if ((!pSensor->climate_modes.empty()) && (Unit == CLIMATE_MODE_UNIT))
			{
				if (iLevel < (int)pSensor->climate_modes.size())
					newState = pSensor->climate_modes.at(iLevel);
				szCommandTopic = pSensor->mode_command_topic;
				if (!pSensor->mode_command_template.empty())
					state_template = pSensor->mode_command_template;
			}
			else if ((!pSensor->preset_modes.empty()) && (Unit == CLIMATE_PRESET_UNIT))
			{
				if (iLevel < (int)pSensor->preset_modes.size())
					newState = pSensor->preset_modes.at(iLevel);
				szCommandTopic = pSensor->preset_mode_command_topic;
				if (!pSensor->preset_mode_command_template.empty())
					state_template = pSensor->preset_mode_command_template;
			}
			else if ((!pSensor->fan_modes.empty()) && (Unit == CLIMATE_FAN_MODE_UNIT))
			{
				if (iLevel < (int)pSensor->fan_modes.size())
					newState = pSensor->fan_modes.at(iLevel);
				szCommandTopic = pSensor->fan_command_topic;
				if (!pSensor->fan_command_template.empty())
					state_template = pSensor->fan_command_template;
			}
			else if ((!pSensor->swing_modes.empty()) && (Unit == CLIMATE_SWING_MODE_UNIT))
			{
				if (iLevel < (int)pSensor->swing_modes.size())
					newState = pSensor->swing_modes.at(iLevel);
				szCommandTopic = pSensor->swing_command_topic;
				if (!pSensor->swing_command_template.empty())
					state_template = pSensor->swing_command_template;
			}
			else if ((!pSensor->action_modes.empty()) && (Unit == CLIMATE_ACTION_UNIT))
			{
				//cant set action modes, only read them
				Log(LOG_STATUS, "Action Mode is a read-only value!");
				return false;
			}
		}
		else if (
			(pSensor->component_type == "select")
			&& (iLevel < (int)pSensor->select_options.size())
			)
		{
			newState = pSensor->select_options.at(iLevel);
			szCommandTopic = pSensor->command_topic;

			//Some selects need the human readable option translated back to the raw value expected on the wire
			std::string szRawValue;
			if (!pSensor->command_template.empty())
			{
				std::vector<std::tuple<std::string, std::string>> commandValueMap;
				std::string szCommandKey;
				try
				{
					parseMapTemplate(pSensor->command_template, commandValueMap, szCommandKey);
				}
				catch (const std::exception& e)
				{
					Log(LOG_ERROR, "Error parsing command_template for Select device %s! (%s)", pSensor->unique_id.c_str(), e.what());
					commandValueMap.clear();
				}
				for (const auto& itt : commandValueMap)
				{
					if (std::get<0>(itt) == newState)
					{
						szRawValue = std::get<1>(itt);
						break;
					}
				}
			}
			if (szRawValue.empty() && !pSensor->select_value_map.empty())
			{
				//No usable command_template mapping, invert the value_template mapping instead
				for (const auto& itt : pSensor->select_value_map)
				{
					if (std::get<1>(itt) == newState)
					{
						szRawValue = std::get<0>(itt);
						break;
					}
				}
			}
			if (!szRawValue.empty())
				newState = szRawValue;
		}
		if (newState.empty())
		{
			Log(LOG_ERROR, "%s device invalid state requested (%s/%s)", pSensor->component_type.c_str(), DeviceID.c_str(), DeviceName.c_str());
			return false;
		}

		if (!szCommandTopic.empty())
		{
			if (!state_template.empty())
			{
				Json::Value root;
				if (RenderCommandTemplate(state_template, newState, szSendValue))
				{
					//the rendered template is the payload
				}
				else if (SetValueWithTemplate(root, state_template, newState))
				{
					szSendValue = JSonToRawString(root);
				}
				else
				{
					Log(LOG_ERROR, "%s device unhandled mode_state_template (%s/%s)", pSensor->component_type.c_str(), DeviceID.c_str(), DeviceName.c_str());
					return false;
				}
			}
			else
				szSendValue = newState;
			SendMessage(szCommandTopic, szSendValue);
			return true;
		}
		else
		{
			Log(LOG_ERROR, "%s device does not have mode_command_topic (%s/%s)", pSensor->component_type.c_str(), DeviceID.c_str(), DeviceName.c_str());
			return false;
		}
	}
	else if (pSensor->component_type == "fan")
	{
		if (Unit == 1)
		{
			if (command == "On")
				szSendValue = pSensor->payload_on;
			else if (command == "Off")
				szSendValue = pSensor->payload_off;
			else if (command == "Set Level")
			{
				if (level > 100)
					level = 100;
				double elevel = (level / 100.0) * (pSensor->speed_range_max - pSensor->speed_range_min);
				int slevel = (int)round(elevel);
				szSendValue = std::to_string(slevel);
				command_topic = pSensor->percentage_command_topic;
				// For fans with separate state and percentage topics, send ON if currently off, and OFF when it is set to 0
				if (!pSensor->command_topic.empty())
				{
					if (pSensor->nValue == gswitch_sOff && level > 0)
					{
						SendMessage(pSensor->command_topic, pSensor->payload_on);
					}
					else if (pSensor->nValue == gswitch_sOn && level < 1)
					{
						SendMessage(pSensor->command_topic, pSensor->payload_off);
					}
				}
			}
		}
		else if ((!pSensor->preset_modes.empty()) && (Unit == FAN_PRESET_UNIT))
		{
			std::vector<std::vector<std::string>> result;
			result = m_sql.safe_query("SELECT ID FROM DeviceStatus WHERE (HardwareID==%d) AND (DeviceID=='%q') AND (Type=%d) AND (SubType=%d) AND (Unit==%d)", m_HwdID, pSensor->unique_id.c_str(),
				pTypeGeneralSwitch, sSwitchGeneralSwitch, Unit);
			if (result.empty())
				return false;

			std::string szIdx = result[0][0];

			std::map<std::string, std::string> deviceOptions = m_sql.GetDeviceOptions(szIdx);

			int iLevel = level / 10;

			std::string newState;
			std::string state_template;

			if (iLevel < (int)pSensor->preset_modes.size())
				newState = pSensor->preset_modes.at(iLevel);

			bool bIsSpeedName = false;
			for (const auto& itt : pSensor->fan_speed_names)
			{
				if (itt.second == newState)
					bIsSpeedName = true;
			}
			if (bIsSpeedName && !pSensor->percentage_command_topic.empty())
			{
				//A named speed: the percentage command template maps the speed to this name, send it as is
				SendMessage(pSensor->percentage_command_topic, newState);
				return true;
			}

			command_topic = pSensor->preset_mode_command_topic;
			if (!pSensor->preset_mode_value_template.empty())
				state_template = pSensor->preset_mode_value_template;
			{
				//A command topic that ends with the key of the state template (like .../set/preset)
				//takes the plain value, not a json object
				static const std::regex keyRe(R"(value_json(?:\.(\w+)|\[\s*["']?(\w+)["']?\s*\]))");
				std::smatch m;
				std::string szTemplateSource = IsJinjaTemplate(state_template) ? GetJinjaSource(state_template) : state_template;
				if (std::regex_search(szTemplateSource, m, keyRe))
				{
					std::string szKey = m[1].matched ? m[1].str() : m[2].str();
					if ((command_topic.size() > szKey.size()) && (command_topic.compare(command_topic.size() - szKey.size() - 1, szKey.size() + 1, "/" + szKey) == 0))
						state_template.clear();
				}
			}

			if (!state_template.empty())
			{
				Json::Value root;
				if (RenderCommandTemplate(state_template, newState, szSendValue))
				{
					//the rendered template is the payload
				}
				else if (SetValueWithTemplate(root, state_template, newState))
				{
					szSendValue = JSonToRawString(root);
				}
				else
				{
					Log(LOG_ERROR, "%s device unhandled mode_state_template (%s/%s)", pSensor->component_type.c_str(), DeviceID.c_str(), DeviceName.c_str());
					return false;
				}
			}
			else
				szSendValue = newState;
		}
	}

	SendMessage(command_topic, szSendValue);
	return true;
}

void MQTTAutoDiscover::UpdateBlindPosition(_tMQTTASensor* pSensor)
{
	pSensor->devUnit = 1;
	pSensor->devType = pTypeGeneralSwitch;
	pSensor->subType = sSwitchGeneralSwitch;

	int iUsed = (m_bEnableNewDevicesByDefault && pSensor->bEnabled_by_default) ? 1 : 0;
	std::string szSwitchCmd = pSensor->last_value;
	int level = 0;
	int switchType = STYPE_Blinds;
	std::string szSensorName = pSensor->name;

	if (
		(!pSensor->position_topic.empty())
		|| (!pSensor->set_position_topic.empty())
		)
	{
		if (pSensor->payload_stop.empty())
			switchType = STYPE_BlindsPercentage;
		else
			switchType = STYPE_BlindsPercentageWithStop;
	}
	else
	{
		if (!pSensor->payload_stop.empty())
		{
			//We support stop
			switchType = STYPE_BlindsWithStop;
		}
	}

	std::vector<std::vector<std::string>> result;
	result = m_sql.safe_query("SELECT ID, Name, nValue, sValue, SubType, SwitchType FROM DeviceStatus WHERE (HardwareID==%d) AND (DeviceID=='%q') AND (Unit==%d)", m_HwdID, pSensor->unique_id.c_str(), pSensor->devUnit);
	if (result.empty())
	{
		// New switch, add it to the system
		if (!m_sql.m_bAcceptNewHardware)
		{
			Log(LOG_NORM, "Accept new hardware disabled. Ignoring new sensor %s", pSensor->name.c_str());
			return;
		}
		m_sql.safe_query("INSERT INTO DeviceStatus (HardwareID, OrgHardwareID, DeviceID, Unit, Type, SubType, switchType, SignalLevel, BatteryLevel, Name, Used, nValue, sValue) "
			"VALUES (%d, %d, '%q', %d, %d, %d, %d, %d, %d, '%q', %d, %d, '%q')",
			m_HwdID, 0, pSensor->unique_id.c_str(), pSensor->devUnit, pSensor->devType, pSensor->subType, switchType, pSensor->SignalLevel, pSensor->BatteryLevel, szSensorName.c_str(), iUsed, 0, "0");
		result = m_sql.safe_query("SELECT ID,Name,nValue,sValue,SubType, SwitchType FROM DeviceStatus WHERE (HardwareID==%d) AND (DeviceID=='%q') AND (Unit==%d)", m_HwdID, pSensor->unique_id.c_str(), pSensor->devUnit);
	}
	if (result.empty())
		return; // should not happen!

	if (pSensor->last_value.empty())
		return;

	std::string szIdx = result[0][0];
	uint64_t DevRowIdx = std::stoull(szIdx);
	std::string szDeviceName = result[0][1];
	int nValue = atoi(result[0][2].c_str());
	std::string sValue = result[0][3];
	int subType = atoi(result[0][4].c_str());
	_eSwitchType sSwitchType = (_eSwitchType)atoi(result[0][5].c_str());

	if (pSensor->subType != subType)
		m_sql.UpdateDeviceValue("SubType", subType, szIdx);
	pSensor->subType = subType;

	bool bIsJSON = false;
	Json::Value root;
	bool ret = ParseJSon(pSensor->last_value, root);
	if (ret)
	{
		bIsJSON = root.isObject();
	}

	bool bDoNotUpdateLevel = false;

	if (bIsJSON)
	{
		if (!root["position"].empty())
		{
			level = root["position"].asInt();
			szSwitchCmd = "Set Level";
		}
		else if (!root["value"].empty())
		{
			//check against a possible value template ?
			szSwitchCmd = root["value"].asString();
		}
		else if (!root["state"].empty())
		{
			szSwitchCmd = root["state"].asString();
		}
		else
		{
#ifdef _DEBUG
			_log.Debug(DEBUG_NORM, "ERROR: Cover, unknown how to interpret position/state (%s/%s)", pSensor->unique_id.c_str(), szDeviceName.c_str());
#endif
			return;
		}
		if (is_number(szSwitchCmd))
		{
			//must be a position
			level = atoi(szSwitchCmd.c_str());
			szSwitchCmd = "Set Level";
		}
	}
	else
	{
		//not json
		szSwitchCmd = pSensor->last_value;
		if (is_number(szSwitchCmd))
		{
			//must be a level
			level = atoi(szSwitchCmd.c_str());
			szSwitchCmd = "Set Level";
		}
	}

	// Map Home Assistant cover text states (received on state_topic) to a position or command.
	// Without this a text state such as "open"/"closed"/"stopped" is dropped or misread.
	if ((szSwitchCmd != "Set Level") && !is_number(szSwitchCmd))
	{
		auto lc = [](std::string s) { stdlower(s); return s; };
		std::string szState = lc(szSwitchCmd);
		if (szState == lc(pSensor->state_open))
		{
			level = pSensor->position_open;
			szSwitchCmd = "Set Level";
		}
		else if (szState == lc(pSensor->state_closed))
		{
			level = pSensor->position_closed;
			szSwitchCmd = "Set Level";
		}
		else if (szState == lc(pSensor->state_opening))
		{
			// Still moving: set the direction, but keep the last known level so that
			// a later "stopped" does not store a full-open position for a partial move.
			szSwitchCmd = "Open";
		}
		else if (szState == lc(pSensor->state_closing))
		{
			szSwitchCmd = "Close";
		}
		else if (szState == lc(pSensor->state_stopped))
		{
			szSwitchCmd = "Stop";
		}
		else
		{
			// Unknown text state, nothing we can update
			return;
		}
	}

	int lastlevel = atoi(sValue.c_str());
	bool bHaveLevelChange = false;
	std::string new_sValue = sValue;
	int new_nValue = 0;

	if ((szSwitchCmd == "Stop") || (szSwitchCmd == "Open") || (szSwitchCmd == "Close"))
	{
		// A text command without a verified position (Stop, or a transient opening/closing):
		// set the command state but keep the last stored level.
		if (szSwitchCmd == "Stop")
			new_nValue = gswitch_sStop;
		else
			new_nValue = (szSwitchCmd == "Open") ? gswitch_sOpen : gswitch_sClose;
	}
	else
	{
		if (level == pSensor->position_open)
		{
			szSwitchCmd = "Open";
		}
		else if (level == pSensor->position_closed)
		{
			szSwitchCmd = "Close";
		}

		// Always recalculate to make level relative to 100
		level = (int)round((100.0 / (pSensor->position_open - pSensor->position_closed)) * level);

		if (level > 100)
			level = 100;

		bHaveLevelChange = (lastlevel != level);
		new_sValue = std_format("%d", level);

		if (szSwitchCmd == "Set Level")
		{
			new_nValue = gswitch_sSetLevel;
		}
		else
		{
			new_nValue = (szSwitchCmd == "Open") ? gswitch_sOpen : gswitch_sClose;
		}
	}

	if (
		(nValue != new_nValue)
		|| (sValue != new_sValue)
		|| (bHaveLevelChange == true)
		)
	{
		pSensor->nValue = new_nValue;
		pSensor->sValue = new_sValue;

		UpdateValueInt(m_HwdID, pSensor->unique_id.c_str(), pSensor->devUnit, pSensor->devType, pSensor->subType, pSensor->SignalLevel, pSensor->BatteryLevel, pSensor->nValue, pSensor->sValue.c_str(),
			szDeviceName);

		if (bHaveLevelChange)
			m_sql.UpdateDeviceValue("LastLevel", level, szIdx);
	}
}

bool MQTTAutoDiscover::SendCoverCommand(_tMQTTASensor* pSensor, const std::string& DeviceName, std::string command, int level, const std::string& user)
{
	Json::Value root;
	std::string szValue;

	if (!user.empty())
	{
		pSensor->pending_user = user;
		pSensor->pending_user_time = time(nullptr);
	}

	if (command == "Open")
	{
		szValue = pSensor->payload_open;
		if (szValue.empty())
		{
			Log(LOG_ERROR, "Cover device does not support 'Open' command (%s/%s)", pSensor->unique_id.c_str(), DeviceName.c_str());
			return false;
		}
		level = 100;
		if (!pSensor->set_position_topic.empty())
			command = "Set Level";
	}
	else if (command == "Close")
	{
		szValue = pSensor->payload_close;
		if (szValue.empty())
		{
			Log(LOG_ERROR, "Cover device does not support 'Close' command (%s/%s)", pSensor->unique_id.c_str(), DeviceName.c_str());
			return false;
		}
		level = 0;
		if (!pSensor->set_position_topic.empty())
			command = "Set Level";
	}
	else if (command == "Stop")
	{
		level = -1;
		szValue = pSensor->payload_stop;
		if (szValue.empty())
		{
			Log(LOG_ERROR, "Cover device does not support 'Stop' command (%s/%s)", pSensor->unique_id.c_str(), DeviceName.c_str());
			return false;
		}
	}

	if (command == "Set Level")
	{
		szValue = std::to_string(level);
		if (!pSensor->set_position_topic.empty())
		{
			std::string szSendValue;
			int iValue = (int)round(((pSensor->position_open - pSensor->position_closed) / 100.0F) * float(level));
			if (pSensor->set_position_template.empty())
			{
				szSendValue = std::to_string(iValue);
			}
			else
			{
				if (RenderCommandTemplate(pSensor->set_position_template, std::to_string(iValue), szSendValue, "position"))
				{
					//the rendered template is the payload
				}
				else if (IsJinjaTemplate(pSensor->set_position_template) && JinjaLite::HasStatements(GetJinjaSource(pSensor->set_position_template)))
				{
					Log(LOG_ERROR, "Cover device unhandled set_position_template (%s/%s)", pSensor->unique_id.c_str(), DeviceName.c_str());
					return false;
				}
				else if (pSensor->set_position_template.find("%d") != std::string::npos)
				{
					// Some Shelly devices use commands like 'pos,64'
					// The template comes from the network, it is never used as a printf format
					szSendValue = pSensor->set_position_template;
					stdreplace(szSendValue, "%d", std::to_string(iValue));
				}
				else
				{
					std::string szKey = GetValueTemplateKey(pSensor->set_position_template);
					if (szKey.empty())
					{
						Log(LOG_ERROR, "Cover device unhandled set_position_template (%s/%s)", pSensor->unique_id.c_str(), DeviceName.c_str());
						return false;
					}
					if (is_number(szValue))
					{
						root[szKey] = (int)iValue;
					}
					else
						root[szKey] = szValue;
					szSendValue = JSonToRawString(root);
				}
			}
			SendMessage(pSensor->set_position_topic, szSendValue);
		}
		else {
			Log(LOG_ERROR, "Cover device does not have set_position_topic (%s/%s)", pSensor->unique_id.c_str(), DeviceName.c_str());
			return false;
		}
	}
	else {
		if (!pSensor->command_topic.empty())
		{
			SendMessage(pSensor->command_topic, szValue);
		}
		else {
			Log(LOG_ERROR, "Cover device does not have command_topic (%s/%s)", pSensor->unique_id.c_str(), DeviceName.c_str());
			return false;
		}
	}
	auto result = m_sql.safe_query("SELECT ID,Name,sValue FROM DeviceStatus WHERE (HardwareID==%d) AND (DeviceID=='%q')", m_HwdID, pSensor->unique_id.c_str());
	if (
		(!result.empty())
		&& (level != -1)
		)
	{
		int nValue = gswitch_sSetLevel;
		if (level == 0)
			nValue = gswitch_sClose;
		else if (level == 100)
			nValue = gswitch_sOpen;
		//nValue = gswitch_sSetLevel;
		m_sql.safe_query(
			"UPDATE DeviceStatus SET LastLevel=%d, LastUpdate='%s' WHERE (ID = %s)", level, TimeToString(nullptr, TF_DateTime).c_str(), result[0][0].c_str());
		UpdateValueInt(m_HwdID, pSensor->unique_id.c_str(), 1, pSensor->devType, pSensor->subType, pSensor->SignalLevel, pSensor->BatteryLevel,
			nValue, std::to_string(level).c_str(), result[0][1], true, user);

	}
	return true;
}

bool MQTTAutoDiscover::SetSetpoint(const std::string& DeviceID, const uint8_t Unit, float Temp, const std::string& user)
{
	if (m_discovered_sensors.find(DeviceID) == m_discovered_sensors.end())
	{
		return false;
	}
	_tMQTTASensor* pSensor = &m_discovered_sensors[DeviceID];
	if (!user.empty())
	{
		pSensor->pending_user = user;
		pSensor->pending_user_time = time(nullptr);
	}
	if (pSensor->component_type == "number")
	{
		// A primary 'number' entity is exposed as a Setpoint device; a change is published to its
		// command_topic, the same topic the Configuration page uses (see UpdateNumber).
		if (pSensor->command_topic.empty())
			return false;
		// Written as !(in range) so a NaN value (atof can yield it) is rejected instead of slipping through.
		if (!(Temp >= pSensor->number_min && Temp <= pSensor->number_max))
		{
			Log(LOG_ERROR, "number device value out of range (%s/%s)", DeviceID.c_str(), pSensor->name.c_str());
			return false;
		}
		std::string szRawValue = std_format("%g", Temp);
		std::string szSendValue = szRawValue;
		// Honor command_template when present (Zigbee2MQTT numbers usually wrap the value in a JSON /set payload).
		if (!pSensor->command_template.empty())
		{
			std::string szSendTemplate = pSensor->command_template;
			CleanValueTemplate(szSendTemplate);
			if (!RenderCommandTemplate(szSendTemplate, szRawValue, szSendValue, nullptr, true))
			{
				std::string szKey = GetValueTemplateKey(szSendTemplate);
				if (szKey == "value")
					szSendValue = szRawValue; //{{ value }}: the raw number, as Home Assistant sends it
				else if (!szKey.empty())
				{
					Json::Value root;
					root[szKey] = Temp;
					szSendValue = JSonToRawString(root);
				}
				else
				{
					Log(LOG_ERROR, "number device unhandled command_template (%s/%s)", DeviceID.c_str(), pSensor->name.c_str());
					return false;
				}
			}
		}
		SendMessage(pSensor->command_topic, szSendValue);

		// Reflect the new value right away; the device may only echo it back later, or not at all.
		std::vector<std::vector<std::string>> numresult = m_sql.safe_query(
			"SELECT Name FROM DeviceStatus WHERE (HardwareID==%d) AND (DeviceID=='%q') AND (Unit==%d) AND (Type==%d) AND (Subtype==%d)",
			m_HwdID, pSensor->unique_id.c_str(), Unit, pTypeSetpoint, sTypeSetpoint);
		if (!numresult.empty())
		{
			std::string sName = numresult[0][0];
			UpdateValueInt(m_HwdID, pSensor->unique_id.c_str(), Unit, pTypeSetpoint, sTypeSetpoint, pSensor->SignalLevel, pSensor->BatteryLevel,
				0, szRawValue.c_str(), sName, true, user);
		}
		return true;
	}
	if (pSensor->component_type != "climate")
	{
		return false;
	}

	std::vector<std::vector<std::string>> result;

	// Use the flag to determine device type; the heating/cooling setpoints on units 2/3 are always setpoint devices
	bool bIsTempHum = false;
	bool bIsThermostat6 = (!pSensor->bUseLegacyClimate) && (Unit == CLIMATE_TEMP_SETPOINT_UNIT);
	if (bIsThermostat6)
	{
		// Check for Thermostat6 device (combined temp+setpoint or temp+hum+setpoint)
		result = m_sql.safe_query("SELECT Name,sValue FROM DeviceStatus WHERE (HardwareID==%d) AND (DeviceID=='%q') AND (Unit==%d) AND (Type==%d) AND (Subtype==%d)",
			m_HwdID, pSensor->unique_id.c_str(), Unit, pTypeThermostat6, sTypeThermostat6Temp);

		if (result.empty())
		{
			result = m_sql.safe_query("SELECT Name,sValue FROM DeviceStatus WHERE (HardwareID==%d) AND (DeviceID=='%q') AND (Unit==%d) AND (Type==%d) AND (Subtype==%d)",
				m_HwdID, pSensor->unique_id.c_str(), Unit, pTypeThermostat6, sTypeThermostat6TempHum);
			bIsTempHum = !result.empty();
		}
	}
	else
	{
		// Legacy pTypeSetpoint device
		result = m_sql.safe_query("SELECT Name,sValue FROM DeviceStatus WHERE (HardwareID==%d) AND (DeviceID=='%q') AND (Unit==%d) AND (Type==%d) AND (Subtype==%d)",
			m_HwdID, pSensor->unique_id.c_str(), Unit, pTypeSetpoint, sTypeSetpoint);
	}

	if (result.empty())
		return false; //?? That's impossible

	std::string szTopic = pSensor->state_topic;
	std::string szSendTemplate;
	uint8_t SendUnit = Unit;
	if (bIsThermostat6 && pSensor->temperature_command_topic.empty())
	{
		// Combined device without a single setpoint: set the heating or cooling setpoint that belongs to the mode
		SendUnit = UseHighClimateSetpoint(pSensor) ? CLIMATE_HIGH_TEMP_SETPOINT_UNIT : CLIMATE_LOW_TEMP_SETPOINT_UNIT;
	}
	switch (SendUnit)
	{
		case CLIMATE_TEMP_SETPOINT_UNIT:
			if (!pSensor->temperature_command_topic.empty())
				szTopic = pSensor->temperature_command_topic;
			szSendTemplate = pSensor->temperature_command_template;
			break;
		case CLIMATE_HIGH_TEMP_SETPOINT_UNIT:
			szTopic = pSensor->temperature_high_command_topic;
			szSendTemplate = pSensor->temperature_high_command_template;
			break;
		case CLIMATE_LOW_TEMP_SETPOINT_UNIT:
			szTopic = pSensor->temperature_low_command_topic;
			szSendTemplate = pSensor->temperature_low_command_template;
			break;
		default:
			Log(LOG_ERROR, "Climate device invalid Unit for SetPoint (%s/%s)", DeviceID.c_str(), pSensor->name.c_str());
			return false;
	}
	Json::Value root;
	std::string szSendValue;
	const std::string szTemp = std_format("%.1f", Temp);
	if (!szSendTemplate.empty())
	{
		CleanValueTemplate(szSendTemplate);
		if (!RenderCommandTemplate(szSendTemplate, szTemp, szSendValue, nullptr, true))
		{
			std::string szKey = GetValueTemplateKey(szSendTemplate);
			if (szKey == "value")
				szSendValue = szTemp; //{{ value }}: the setpoint itself, as Home Assistant sends it
			else if (!szKey.empty())
			{
				root[szKey] = Temp;
				szSendValue = JSonToRawString(root);
			}
			else
			{
				Log(LOG_ERROR, "Climate device unhandled temperature_command_template (%s/%s)", DeviceID.c_str(), pSensor->name.c_str());
				return false;
			}
		}
	}
	else
		szSendValue = szTemp;

	SendMessage(szTopic, szSendValue);

	if (SendUnit == CLIMATE_LOW_TEMP_SETPOINT_UNIT)
	{
		pSensor->setpoint_low = Temp;
		pSensor->bHaveSetpointLow = true;
	}
	else if (SendUnit == CLIMATE_HIGH_TEMP_SETPOINT_UNIT)
	{
		pSensor->setpoint_high = Temp;
		pSensor->bHaveSetpointHigh = true;
	}

	//Because thermostats could be battery operated and not listening 24/7
	//we force a value update internally in Domoticz so the user sees the just set SetPoint

	if (bIsThermostat6)
	{
		// Update Thermostat6 device - preserve current temp and humidity, update setpoint
		std::vector<std::string> fields;
		StringSplit(result[0][1], ";", fields);
		double temp_current = (fields.size() >= 1) ? atof(fields[0].c_str()) : 20.0;
		if (bIsTempHum && fields.size() >= 4)
		{
			int humidity = atoi(fields[2].c_str());
			int humidity_status = atoi(fields[3].c_str());
			pSensor->sValue = std_format("%.1f;%.1f;%d;%d", temp_current, Temp, humidity, humidity_status);
			UpdateValueInt(m_HwdID, pSensor->unique_id.c_str(), Unit, pTypeThermostat6, sTypeThermostat6TempHum, pSensor->SignalLevel, pSensor->BatteryLevel,
				pSensor->nValue, pSensor->sValue.c_str(), result[0][0], true, user);
		}
		else
		{
			pSensor->sValue = std_format("%.1f;%.1f", temp_current, Temp);
			UpdateValueInt(m_HwdID, pSensor->unique_id.c_str(), Unit, pTypeThermostat6, sTypeThermostat6Temp, pSensor->SignalLevel, pSensor->BatteryLevel,
				pSensor->nValue, pSensor->sValue.c_str(), result[0][0], true, user);
		}
	}
	else
	{
		// Update old pTypeSetpoint device
		pSensor->sValue = std_format("%.2f", Temp);
		UpdateValueInt(m_HwdID, pSensor->unique_id.c_str(), Unit, pTypeSetpoint, sTypeSetpoint, pSensor->SignalLevel, pSensor->BatteryLevel,
			pSensor->nValue, pSensor->sValue.c_str(), result[0][0], true, user);
	}

	return true;
}

bool MQTTAutoDiscover::SetTextDevice(const std::string& DeviceID, const std::string& text)
{
	if (m_discovered_sensors.find(DeviceID) == m_discovered_sensors.end())
	{
		return false;
	}
	_tMQTTASensor* pSensor = &m_discovered_sensors[DeviceID];
	if (pSensor->component_type != "text")
	{
		return false;
	}
	if (pSensor->command_topic.empty())
		return false;

	Json::Value root;
	std::string szSendValue;
	if (!pSensor->command_template.empty())
	{
		std::string szKey = GetValueTemplateKey(pSensor->command_template);
		if (!szKey.empty())
			root[szKey] = text;
		else
		{
			Log(LOG_ERROR, "Text device unhandled command_template (%s/%s)", DeviceID.c_str(), pSensor->name.c_str());
			return false;
		}
		szSendValue = JSonToRawString(root);
	}
	else
		szSendValue = text;

	SendMessage(pSensor->command_topic, szSendValue);

	return true;
}

bool MQTTAutoDiscover::SendIRCommand(const std::string& DeviceID, const std::string& DeviceName, int Unit, std::string command, int level, _tColor color, const std::string& user)
{
	std::string sendDeviceID = DeviceID.substr(0, DeviceID.find('_'));
	if (sendDeviceID.empty())
		return false;
	sendDeviceID += "_ir_code_to_send_zigbee2mqtt";

	//Now try to find the sending sensor/topic
	if (m_discovered_sensors.find(sendDeviceID) == m_discovered_sensors.end())
	{
		Log(LOG_ERROR, "IR sender not found!? (%s/%s/%s)", DeviceID.c_str(), DeviceName.c_str(), sendDeviceID.c_str());
		return false;
	}
	_tMQTTASensor* pSensor = &m_discovered_sensors[sendDeviceID];

	if (pSensor->component_type != "text")
	{
		Log(LOG_ERROR, "IR sender wrong component_type, expecting 'text");
		return false;
	}

	if (pSensor->command_topic.empty())
	{
		Log(LOG_ERROR, "IR sender, no command topic!");
		return false;
	}

	auto result = m_sql.safe_query("SELECT ID, Name, Options FROM DeviceStatus WHERE (HardwareID==%d) AND (DeviceID=='%q') AND (Unit == %d) AND (Type==%d) AND (Subtype==%d)", m_HwdID,
		DeviceID.c_str(), 1, pTypeGeneralSwitch, sSwitchGeneralSwitch);

	if (result.empty())
	{
		Log(LOG_ERROR, "IR sender, switch not found!");
		return false;
	}
	std::string rawCode = result[0][2];

	std::string szSendValue;
	std::string command_topic = pSensor->command_topic;

	if (!pSensor->value_template.empty())
	{
		FixCommandTopic(command_topic, pSensor->value_template);

		Json::Value root;
		if (RenderCommandTemplate(pSensor->value_template, rawCode, szSendValue))
		{
			//the rendered template is the payload
		}
		else if (SetValueWithTemplate(root, pSensor->value_template, rawCode))
		{
			szSendValue = JSonToRawString(root);
		}
		else
		{
			Log(LOG_ERROR, "%s device unhandled value_template (%s/%s)", pSensor->component_type.c_str(), DeviceID.c_str(), DeviceName.c_str());
			return false;
		}
	}
	else
		szSendValue = rawCode;
	SendMessage(command_topic, szSendValue);
	return true;
}


void MQTTAutoDiscover::GetConfig(Json::Value& root)
{
	int ii = 0;
	for (auto& itt : m_discovered_sensors)
	{
		if (itt.second.component_type == "number")
		{
			root["result"][ii]["idx"] = itt.first;

			_tMQTTADevice* pDevice = &m_discovered_devices[itt.second.device_identifiers];
			root["result"][ii]["dev_name"] = itt.second.device_identifiers;
			root["result"][ii]["name"] = itt.second.name;
			root["result"][ii]["value"] = itt.second.last_value;
			root["result"][ii]["unit"] = itt.second.unit_of_measurement;
			root["result"][ii]["min"] = std_format("%g", itt.second.number_min);
			root["result"][ii]["max"] = std_format("%g", itt.second.number_max);
			root["result"][ii]["step"] = std_format("%g", itt.second.number_step);
			ii++;
		}
	}
}

bool MQTTAutoDiscover::UpdateNumber(const std::string& idx, const std::string& sValue)
{
	for (auto& itt : m_discovered_sensors)
	{
		if (itt.first == idx)
		{
			double dValue = atof(sValue.c_str());
			if (dValue < itt.second.number_min || dValue > itt.second.number_max)
				return false;
			SendMessage(itt.second.command_topic, sValue);
			/*
						std::string szSendValue = std::to_string(nValue);
						if (!itt.second.value_template.empty())
						{
							std::string szKey = GetValueTemplateKey(itt.second.value_template);
							if (!szKey.empty())
							{
								Json::Value root;
								root[szKey] = std::to_string(nValue);
								szSendValue = JSonToRawString(root);
							}
							else
							{
								Log(LOG_ERROR, "number device unhandled value_value_template (%s/%s)", itt.second.unique_id.c_str(), itt.second.name.c_str());
								return false;
							}
						}
						else
							szSendValue = std::to_string(nValue);
						SendMessage(itt.second.command_topic, szSendValue);
			*/
			return true;
		}
	}
	return false;
}

bool MQTTAutoDiscover::StartHardware()
{
	// Never overwrite a still-joinable worker thread, its destructor would call std::terminate().
	// Stop it before MQTT::StartHardware() calls RequestStart(), mirroring StopHardware().
	if (m_worker_thread)
	{
		RequestStop();
		m_inc_msg_cv.notify_all();
		m_worker_thread->join();
		m_worker_thread.reset();
	}

	if (!MQTT::StartHardware())
		return false;

	m_worker_thread =std::make_shared<std::thread>([this] { Do_Work(); });
	SetThreadNameInt(m_worker_thread->native_handle());

	return (m_worker_thread != nullptr);
}

bool MQTTAutoDiscover::StopHardware()
{
	// Request stop first so Do_Work exits its loop.
	// Any messages arriving after this point may be lost, but that is safe:
	// MQTT::StopHardware() (called below) disconnects the broker, so no new
	// retained bursts can arrive after the thread is joined.
	RequestStop();
	m_inc_msg_cv.notify_all();
	// Join the worker thread before stopping MQTT to avoid
	// on_disconnect clearing m_discovered_sensors while Do_Work
	// is still processing messages
	if (m_worker_thread)
	{
		m_worker_thread->join();
		m_worker_thread.reset();
	}
	MQTT::StopHardware();
	return true;
}

void MQTTAutoDiscover::Do_Work()
{
	while (!IsStopRequested(0))
	{
		if (m_bDisconnected)
		{
			m_bDisconnected = false;
			m_discovered_devices.clear();
			m_discovered_sensors.clear();
		}
		std::unique_lock<std::mutex> lock(m_inc_msg_mutex);
		m_inc_msg_cv.wait_for(lock, std::chrono::seconds(1), [this] { return !m_incoming_messages.empty(); });
		if (m_incoming_messages.empty())
			continue;
		std::list<_tIncommingMsg> mlist;
		std::copy(m_incoming_messages.begin(), m_incoming_messages.end(), std::back_inserter(mlist));
		m_incoming_messages.clear();
		lock.unlock(); // Release before processing so on_message() can queue new messages concurrently

		for (const auto& msg : mlist)
		{
			std::string topic = msg.topic;
			try
			{
				mosquitto_message message;
				message.topic = (char*)msg.topic.c_str();
				message.payload = (void*)msg.payload.c_str();
				message.payloadlen = (int)msg.payload.size();
				message.mid = msg.mid;
				message.qos = msg.qos;
				message.retain = msg.retain;

				Debug(DEBUG_HARDWARE, "topic: %s, message: %s", topic.c_str(), msg.payload.c_str());

				if (msg.payload.empty())
					continue;

				if (
					topic.find(m_TopicDiscoveryPrefix) == 0
					&& (topic.find("/config") != std::string::npos)
					)
				{
					on_auto_discovery_message(&message);
					continue;
				}

				std::string DiscoveryWildcard = m_TopicDiscoveryPrefix + "/#";

				for (auto& itt : m_subscribed_topics)
				{
					bool result = false;
					if (
						(itt.first != DiscoveryWildcard)
						&& (mosquitto_topic_matches_sub(itt.first.c_str(), topic.c_str(), &result) == MOSQ_ERR_SUCCESS)
						)
					{
						if (result == true)
						{
							handle_auto_discovery_sensor_message(&message, itt.first);
							break;
						}
					}
				}
			}
			catch (const std::exception& e)
			{
				Log(LOG_ERROR, "Exception (on_message): %s! (topic: %s, message: %s)", e.what(), topic.c_str(), msg.payload.c_str());
				continue;
			}
		}
	}
}

//Webserver helpers
namespace http {
	namespace server {
		void CWebServer::Cmd_MQTTAD_GetConfig(WebEmSession& /*session*/, const request& req, Json::Value& root)
		{
			std::string hwid = request::findValue(&req, "idx");
			if (hwid.empty())
				return;

			CDomoticzHardwareBase* pHardware = m_mainworker.GetHardware(std::stoi(hwid));
			if (pHardware == nullptr)
				return;
			if (pHardware->HwdType != HTYPE_MQTTAutoDiscovery)
				return;

			root["status"] = "OK";
			root["title"] = "GetMQTTConfig";

			MQTTAutoDiscover* pMQTT = reinterpret_cast<MQTTAutoDiscover*>(pHardware);
			pMQTT->GetConfig(root);
		}

		void CWebServer::Cmd_MQTTAD_UpdateNumber(WebEmSession& /*session*/, const request& req, Json::Value& root)
		{
			std::string hwid = request::findValue(&req, "idx");
			std::string devid = HTMLSanitizer::Sanitize(CURLEncode::URLDecode(request::findValue(&req, "name")));
			std::string value = request::findValue(&req, "value");
			if (
				hwid.empty()
				|| devid.empty()
				|| value.empty()
				)
				return;

			CDomoticzHardwareBase* pHardware = m_mainworker.GetHardware(std::stoi(hwid));
			if (pHardware == nullptr)
				return;
			if (pHardware->HwdType != HTYPE_MQTTAutoDiscovery)
				return;

			MQTTAutoDiscover* pMQTT = reinterpret_cast<MQTTAutoDiscover*>(pHardware);
			try
			{
				if (pMQTT->UpdateNumber(devid, value))
				{
					root["title"] = "GetMQTTUpdateNumber";
					root["status"] = "OK";
				}
			}
			catch (const std::exception&)
			{

			}
		}

		void CWebServer::Cmd_MQTTAD_PublishPayload(WebEmSession& /*session*/, const request& req, Json::Value& root)
		{
			std::string hwid = request::findValue(&req, "idx");
			std::string topic = HTMLSanitizer::Sanitize(CURLEncode::URLDecode(request::findValue(&req, "topic")));
			std::string qos = request::findValue(&req, "qos");
			std::string retain = request::findValue(&req, "retain");
			std::string payload = HTMLSanitizer::Sanitize(CURLEncode::URLDecode(request::findValue(&req, "payload")));
			if (
				hwid.empty()
				|| topic.empty()
				|| qos.empty()
				|| retain.empty()
				)
				return;

			CDomoticzHardwareBase* pHardware = m_mainworker.GetHardware(std::stoi(hwid));
			if (pHardware == nullptr)
				return;
			if (pHardware->HwdType != HTYPE_MQTTAutoDiscovery)
				return;

			MQTTAutoDiscover* pMQTT = reinterpret_cast<MQTTAutoDiscover*>(pHardware);
			try
			{
				if (pMQTT->SendMessageEx(topic, payload, std::stoi(qos), (retain=="true")))
				{
					root["title"] = "GetMQTTPublishPayload";
					root["status"] = "OK";
				}
			}
			catch (const std::exception&)
			{

			}
		}

	} // namespace server
} // namespace http
