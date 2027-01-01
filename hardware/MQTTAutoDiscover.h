#pragma once

#include "MQTT.h"
#include "CounterHelper.h"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>

class MQTTAutoDiscover : public MQTT
{
	struct _tMQTTASensor
	{
		std::string config;

		bool bEnabled_by_default = true;
		bool bForce_update = false;

		std::string component_type;
		std::string object_id;
		std::string unique_id;
		std::string device_identifiers;
		std::string name;
		std::string device_class;
		std::string entity_category;

		std::string availability_topic;

		std::string schema = "basic";
		std::string state_topic;
		std::string state_on;
		std::string state_off;

		std::string command_topic;
		std::string command_template;
		std::string position_topic;
		std::string set_position_topic;
		std::string brightness_command_topic;
		std::string brightness_state_topic;
		std::string rgb_command_topic;
		std::string rgb_state_topic;

		std::string percentage_command_topic;
		std::string percentage_command_template;
		std::string percentage_state_topic;
		std::string percentage_value_template;

		int speed_range_max = 100; //The maximum of numeric output range (representing 100 %). The percentage_step is defined by 100 / the number of speeds within the speed range.
		std::map<int, std::string> fan_speed_names; //from a percentage_command_template lookup table, like {0:'off', 1:'low'}[value]
		int speed_range_min = 1; //The minimum of numeric output range (off not included, so speed_range_min - 1 represents 0 %). The percentage_step is defined by 100 / the number of speeds within the speed range.

		std::string unit_of_measurement;

		std::string state_value_template;
		std::string value_template;
		std::string position_template;
		std::string set_position_template;
		std::string brightness_value_template;
		std::string rgb_value_template;
		std::string rgb_command_template;

		std::string icon;
		std::string state_class;

		std::string payload_on = "ON";
		std::string payload_off = "OFF";
		std::string payload_open = "OPEN";
		std::string payload_close = "CLOSE";
		std::string payload_stop = "STOP";
		std::string payload_press = "PRESS";
		int position_open = 100;
		int position_closed = 0;

		// Cover text states on state_topic (Home Assistant cover spec defaults)
		std::string state_open = "open";
		std::string state_closed = "closed";
		std::string state_opening = "opening";
		std::string state_closing = "closing";
		std::string state_stopped = "stopped";

		bool bIsOptimistic = false;

		std::string on_command_type;

		std::string payload_available;
		std::string payload_not_available;

		bool bBrightness = false;
		bool bHave_brightness_scale = false;
		float brightness_scale = 255.0F;

		bool bColor_mode = false;
		std::map<std::string, uint8_t> supported_color_modes;
		std::string color_temp_value_template;
		std::string color_temp_command_template;
		std::string hs_value_template;

		int min_mireds = 153;
		int max_mireds = 500;

		double number_min = 0;
		double number_max = 100;
		double number_step = 1;

		//Select
		std::vector<std::string> select_options;
		std::vector<std::tuple<std::string, std::string>> select_value_map;

		//Climate
		std::string mode_command_topic;
		std::string mode_command_template;
		std::string mode_state_topic;
		std::string mode_state_template;
		std::vector<std::string> climate_modes;

		std::string temperature_command_topic;
		std::string temperature_command_template;
		std::string temperature_state_topic;
		std::string temperature_state_template;
		std::string temperature_unit = "C";
		std::string current_temperature_topic;
		std::string current_temperature_template;
		std::string current_humidity_topic;
		std::string current_humidity_template;

		std::string temperature_high_command_topic;
		std::string temperature_high_command_template;
		std::string temperature_high_state_template;
		std::string temperature_high_state_topic;
		std::string temperature_low_command_topic;
		std::string temperature_low_command_template;
		std::string temperature_low_state_template;
		std::string temperature_low_state_topic;

		std::vector<std::string> preset_modes;
		std::string preset_mode_command_topic;
		std::string preset_mode_command_template;
		std::string preset_mode_state_topic;
		std::string preset_mode_value_template;

		std::string fan_command_topic;
		std::string fan_command_template;
		std::string fan_state_topic;
		std::string fan_state_template;
		std::vector<std::string> fan_modes;

		std::string swing_command_topic;
		std::string swing_command_template;
		std::string swing_state_topic;
		std::string swing_state_template;
		std::vector<std::string> swing_modes;

		std::string action_topic;
		std::string action_template;
		std::vector<std::tuple<std::string, std::string>> action_modes;

		double temp_step = 1;
		double temp_max = 35;
		double temp_min = 7;

		//Lock
		std::string payload_lock = "LOCK";
		std::string payload_unlock = "UNLOCK";
		std::string state_locked = "LOCKED";
		std::string state_unlocked = "UNLOCKED";

		//Text
		std::string mode = "text";

		int qos = 1;

		std::map<std::string, std::string> keys;

		bool bOnline = false;
		bool bUseLegacyClimate = false;
		// Climate devices with only a heating (low) and cooling (high) setpoint: the combined
		// thermostat device shows the one that belongs to the current mode
		std::string climate_mode;
		double setpoint_low = 0;
		double setpoint_high = 0;
		bool bHaveSetpointLow = false;
		bool bHaveSetpointHigh = false;
		time_t last_received = 0;
		std::string last_value;
		double prev_value = 0;
		// a kWh total(_increasing) reading goes through the counter helper once, not again when another
		// sensor of the device makes us process the same value
		uint32_t value_seq = 0;
		uint32_t counted_seq = 0;
		double counted_total = 0; // kWh
		bool bValueRetained = false;
		std::string last_topic;
		bool bIsJSON = false;
		bool bIsNull = false;
		std::string last_json_value;
		uint8_t devType = 0;
		uint8_t subType = 0;
		uint8_t devUnit = 1;
		int nValue = 0;
		std::string sValue;
		std::string pending_user;
		time_t pending_user_time = 0;
		std::string szOptions;
		int SignalLevel = 12;
		int BatteryLevel = 255;
	};

	struct _tMQTTADevice
	{
		bool bSubscribed = false;
		std::string identifiers;
		std::string name;
		std::string sw_version;
		std::string model;
		std::string manufacturer;

		std::map<std::string, std::string> keys;

		std::map<std::string, bool> sensor_ids;
	};

	struct _tIncommingMsg
	{
		int mid;
		std::string topic;
		std::string payload;
		int qos;
		bool retain;
	};

public:
	MQTTAutoDiscover(int ID, const std::string &Name, const std::string &IPAddress, unsigned short usIPPort, const std::string &Username, const std::string &Password,
		      const std::string &CAfilenameExtra, int TLS_Version);
	~MQTTAutoDiscover() override = default;

	uint64_t UpdateValueInt(int HardwareID, const char* ID, unsigned char unit, unsigned char devType, unsigned char subType, unsigned char signallevel, unsigned char batterylevel, int nValue,
		const char* sValue, std::string& devname, bool bUseOnOffAction = true, const std::string& user = "");
	bool SendSwitchCommand(const std::string& DeviceID, const std::string& DeviceName, int Unit, std::string command, int level, _tColor color, const std::string& user);
	bool SendIRCommand(const std::string& DeviceID, const std::string& DeviceName, int Unit, std::string command, int level, _tColor color, const std::string& user);
	bool SetSetpoint(const std::string& DeviceID, const uint8_t Unit, const float Temp, const std::string& user = "");
	bool SetTextDevice(const std::string& DeviceID, const std::string& text);

	void GetConfig(Json::Value& root);
	bool UpdateNumber(const std::string &sName, const std::string &sValue);
public:
	void on_message(const struct mosquitto_message *message) override;
	void on_connect(int rc) override;
	void on_disconnect(int rc) override;
	void on_going_down() override;
private:
	void InsertUpdateSwitch(_tMQTTASensor* pSensor);

	void UpdateBlindPosition(_tMQTTASensor* pSensor);
	bool SendCoverCommand(_tMQTTASensor* pSensor, const std::string& DeviceName, std::string command, int level, const std::string& user);
	void CleanValueTemplate(std::string& szValueTemplate);
	void CleanValueTemplateLegacy(std::string& szValueTemplate);
	std::string GetLegacyTemplate(const std::string& szTemplate);
	bool RenderStateTemplate(const std::string& szJinjaTemplate, const Json::Value& root, std::string& szResult);
	bool RenderCommandTemplate(const std::string& szJinjaTemplate, const std::string& szValue, std::string& szPayload, const char* szAltName = nullptr, bool bNumericValue = false);
	void LogJinjaFailureOnce(const std::string& szJinjaSource, const std::string& szError);
	void FixCommandTopic(std::string& command_topic, std::string& state_template);
	bool parseMapTemplate(const std::string& templateStr, std::vector<std::tuple<std::string, std::string>>& valuesMap, std::string& szKey);
	std::string GetValueTemplateKey(const std::string& szValueTemplate);
	std::string GetValueFromTemplate(const Json::Value& rootIn, const std::string& szTemplateIn, bool &isNull);
	bool SetValueWithTemplate(Json::Value& root, std::string szValueTemplate, std::string szValue);
	bool HaveReturnedEnergySensor(const _tMQTTASensor* pSensor);
	bool GuessSensorTypeValue(_tMQTTASensor* pSensor, uint8_t& devType, uint8_t& subType, std::string& szOptions, int& nValue, std::string& sValue);
	void ApplySignalLevelDevice(const _tMQTTASensor* pSensor);

	bool InsertUpdateSetpoint(
		_tMQTTASensor* pSensor,
		const std::string& command_topic,
		const std::string& state_topic,
		const std::string& state_template,
		const int Unit,
		const struct mosquitto_message* message
		);
	bool UseHighClimateSetpoint(const _tMQTTASensor* pSensor);
	bool GetActiveClimateSetpoint(const _tMQTTASensor* pSensor, double& setpoint);

	void on_auto_discovery_message(const struct mosquitto_message* message);
	void handle_auto_discovery_sensor_message(const struct mosquitto_message* message,const std::string &subscribed_topic);

	void handle_auto_discovery_availability(_tMQTTASensor* pSensor, const std::string& payload, const struct mosquitto_message* message);
	void handle_auto_discovery_sensor(_tMQTTASensor* pSensor, const struct mosquitto_message* message);
	void handle_auto_discovery_switch(_tMQTTASensor* pSensor, const struct mosquitto_message* message);
	void handle_auto_discovery_light(_tMQTTASensor* pSensor, const struct mosquitto_message* message);
	void handle_auto_discovery_button(_tMQTTASensor* pSensor, const struct mosquitto_message* message);
	void handle_auto_discovery_binary_sensor(_tMQTTASensor* pSensor, const struct mosquitto_message* message);
	void handle_auto_discovery_device_autiomation_sensor(_tMQTTASensor* pSensor, const struct mosquitto_message* message);
	void handle_auto_discovery_camera(_tMQTTASensor* pSensor, const struct mosquitto_message* message);
	void handle_auto_discovery_cover(_tMQTTASensor* pSensor, const struct mosquitto_message* message);
	void handle_auto_discovery_climate(_tMQTTASensor* pSensor, const struct mosquitto_message* message);
	void handle_auto_discovery_select(_tMQTTASensor* pSensor, const struct mosquitto_message* message);
	void handle_auto_discovery_scene(_tMQTTASensor* pSensor, const struct mosquitto_message* message);
	void handle_auto_discovery_lock(_tMQTTASensor* pSensor, const struct mosquitto_message* message);
	void handle_auto_discovery_battery(_tMQTTASensor* pSensor, const struct mosquitto_message* message);
	void handle_auto_discovery_number(_tMQTTASensor* pSensor, const struct mosquitto_message* message);
	void handle_auto_discovery_fan(_tMQTTASensor* pSensor, const struct mosquitto_message* message, const std::string& topic);
	void handle_auto_discovery_text(_tMQTTASensor* pSensor, const struct mosquitto_message* message);
	void handle_auto_discovery_ir_code(_tMQTTASensor* pSensor);
	_tMQTTASensor* get_auto_discovery_sensor_unit(const _tMQTTASensor* pSensor, const std::string& szMeasurementUnit);
	_tMQTTASensor* get_auto_discovery_sensor_unit(const _tMQTTASensor* pSensor, const uint8_t devType, const int subType = -1, const int devUnit = -1);
	_tMQTTASensor* get_auto_discovery_sensor_WATT_unit(const _tMQTTASensor* pSensor);
	bool HaveSingleTempHumBaro(const std::string &device_identifiers);

	void Do_Work();
protected:
	bool StartHardware() override;
	bool StopHardware() override;
private:
	std::string m_TopicDiscoveryPrefix;
	bool m_bEnableNewDevicesByDefault = true;

	std::map<std::string, _tMQTTADevice> m_discovered_devices;
	std::map<std::string, _tMQTTASensor> m_discovered_sensors;

	std::map<std::string, CounterHelper> m_kwh_counter_helper;

	std::deque<_tIncommingMsg> m_incoming_messages;
	std::mutex m_inc_msg_mutex;
	std::condition_variable m_inc_msg_cv;
	std::shared_ptr<std::thread> m_worker_thread;
	std::atomic<bool> m_bDisconnected{ false };
};
