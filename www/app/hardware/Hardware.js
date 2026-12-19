define(['app', 'hardware/setup/ShellyCoiot'], function (app, ShellyCoiot) {

	/**
	 * Table of hardware using the new structure.
	 * This should really be auto-generated.
	 */
	let extraHWTable = {
		'Daikin Airconditioning with LAN (HTTP) interface': 'DaikinParams',
		'Daikin Altherma (Modbus TCP via Homehub)': 'DaikinModbusParams',
		'MQTT Client Gateway with LAN interface': ['MQTTParams', 0],
		'OctoPrint (MQTT/Gina Haussge) with LAN interface': ['MQTTParams', 1],
		'The Things Network (MQTT/CayenneLPP) with LAN interface': ['MQTTParams', 2],
		'MQTT Auto Discovery Client Gateway with LAN interface': ['MQTTParams', 3],
		'RFLink Gateway MQTT': ['MQTTParams', 4],
		'Tado Thermostat': 'TadoParams',
	};

	app.controller('HardwareController', function ($scope, $rootScope, $timeout, $http) {

		$scope.SerialPortStr = [];
		$scope.calledFetch = 0;

		// SolarEdge: build the OAuth2 Site Access authorization URL from the entered Client ID
		// and open it in a new tab. Delegated so it keeps working across hardware panel re-renders.
		$(document).on('click', '#hardwarecontent #oauthauthorizebtn', function (e) {
			e.preventDefault();
			var clientId = $("#hardwarecontent #divsolaredgeapi #oauthclientid").val();
			if (clientId == "") {
				ShowNotify($.t('Please enter a Client ID first!'), 2500, true);
				return;
			}
			var url = "https://connect.solaredge.com/authorize" +
				"?client_id=" + encodeURIComponent(clientId) +
				"&response_type=code" +
				"&scope=" + encodeURIComponent("SITE_DATA DEVICE_DATA") +
				"&redirect_uri=" + encodeURIComponent("http://localhost") +
				"&access_duration=24";
			window.open(url, "_blank");
		});

		var validators = { Integer:function (val, minVal, maxVal, fldName) {
			//alert("val:" + val + ", minVal:" + minVal + ", maxVal:" + maxVal + ", fldName:" + fldName);
			var testno = parseInt(val);
			var msg = "";
			var betmsg = "!";
			if(typeof minVal == 'number') {
				if(typeof maxVal == 'number') {
					betmsg = " " + $.t('between') + " " + minVal + " " + $.t('and') + " " + maxVal + "!";
				}
				else {
					betmsg = " " + $.t('above') + " " + minVal + "!";
				}
			}
			else if(typeof maxVal == 'number') {
				betmsg = " below " + maxVal + "!";
			}
			var intRegex = /^\d+$/;
			if ((isNaN(testno)) || !intRegex.test(val)) {
				msg = $.t('Please enter a valid integer') + betmsg;
			}
			else if(((typeof minVal == 'number')?(testno < minVal):false) || ((typeof maxVal == 'number')?(testno > maxVal):false)) {
				msg = 'Please enter an integer' + betmsg;
			}
			if (msg != "") {
				ShowNotify($.t('Error in ' + fldName + ': ' + msg), 2500, true);
				return false;
			}
			return true;
		}, String:function (val, fldName) {
			if (
				(typeof val == 'undefined')
				|| (val=="")
			) {
				ShowNotify(fldName + ': ' + $.t('Cannot be empty!'), 2500, true);
				return false;
			}
			return true;
		}, MQTTTopic:function (val, fldName) {
			if (val.indexOf("#") >= 0) {
				ShowNotify(fldName + ': ' + $.t('Cannot contain a # symbol!'), 2500, true);
				return false;
			}
			return true;
		} };

		DeleteHardware = function (idx) {
			bootbox.confirm($.t("Are you sure to delete this Hardware?\n\nThis action can not be undone...\nAll Devices attached will be removed!"), function (result) {
				if (result == true) {
					$.ajax({
						url: "json.htm?type=command&param=deletehardware&idx=" + idx,
						async: false,
						dataType: 'json',
						success: function (data) {
							RefreshHardwareTable();
						},
						error: function () {
							HideNotify();
							ShowNotify($.t('Problem deleting hardware!'), 2500, true);
						}
					});
				}
			});
		}

		function hideAndRefreshHardwareTable() {
			HideNotify();
			RefreshHardwareTable();
		}

		function fetchExtraHTML (fileName, divName, callback, carg) {
			$scope.calledFetch = 1;
			if($('#hardwarecontent #extrahw').val() === fileName) {
				if(callback) {
					callback(carg);
				};
			} else {
				fetch('app/hardware/extra/' + fileName).then(function (response) {
					return response.text();
				}).then(function (html) {
					var phtml = $.parseHTML(html);
					var $div = $('#' + divName);
					$div.html(phtml).i18n();
					$('#hardwarecontent').append('<input type="hidden" name="extrahw" id="extrahw" value="' + fileName + '" />')
					$('#hardwarecontent #extrahw').val(fileName);
					if(callback)
						callback(carg);
				}).catch(function (err) {
					ShowNotify('Failed to load hardware', 2500, true);
				});
			}
		}

		function loadExtraHWCode (tbRow, data) {
			var baseName;
			if(typeof tbRow === 'string') {
				baseName = tbRow;
				window.__hwfnparam = "";
			}
			else {
				baseName = tbRow[0];
				window.__hwfnparam = tbRow[1];
			}
			window.__hwdata = data;
			fetchExtraHTML (baseName + '.html', 'divextrahwparams', function(data) {
				$.getScript('app/hardware/extra/' + baseName + '.js')
					.done(function(script, textStatus) {
						var data = window.__hwdata;
						if (!data)
							var data = { Mode1: "", Mode2: "", Mode3: "", Mode4: "", Mode5: "", Mode6:"" };
						extraHWInitParams (data);
						var stdFlds = { Username: '#hardwarecontent #divlogin #username',
							Password: '#hardwarecontent #divlogin #password',
							Port: '#hardwarecontent #divremote #tcpport',
						};
						for (const fName in stdFlds) {
							if (data[fName])
								$(stdFlds[fName]).val(data[fName]);
							else
								$(stdFlds[fName]).val("");
						}
						extraHWValidateParams (data, validators);
					});
			}, data);
		}

		GetUserCred = function(data) {
			if($("#hardwarecontent #divlogin").is(":visible")) {
				data["Username"] = encodeURIComponent($("#hardwarecontent #divlogin #username").val());
				data["Password"] = encodeURIComponent($("#hardwarecontent #divlogin #password").val());
			} else {
				data["Username"] = "";
				data["Password"] = "";
			}
			return true;
		}

		GetAddressPort = function(data) {
			if($("#hardwarecontent #divremote").is(":visible")) {
				data["Address"] = $("#hardwarecontent #divremote #tcpaddress").val();
				if (data["Address"] == "") {
					ShowNotify($.t('Please enter an Address!'), 2500, true);
					return false;
				}
				data["Port"] = $("#hardwarecontent #divremote #tcpport").val();
				if(!validators["Integer"](data["Port"], 1, 65535, "Port"))
					return false;
			} else {
				data["Address"] = "";
				data["Port"] = "";
			}
			return true;
		}

		// Optional Gen1 CoIoT push settings of a Shelly hardware, as the query string tail for add/updatehardware (null when invalid).
		// The reading and validation is shared with the Shelly setup page: hardware/setup/ShellyCoiot.js.
		ShellyGetCoiotQuery = ShellyCoiot.getQuery;

		GetStdFields = function(data) {
			data["Name"] = encodeURIComponent($("#hardwarecontent #hardwareparamstable #hardwarename").val());
			if (data["Name"] == "") {
				ShowNotify($.t('Please enter a Name!'), 2500, true);
				return false;
			}
			if(!GetUserCred(data))
				return false;
			if(!GetAddressPort(data))
				return false;
			return true;
		}

		ActionDomoticzHW = function(mode, hardwaretype, logLevel, timeout, enabled, idx) {
			var idxTxt = "", extraTxt = "";
			if(mode === "update")
				idxTxt = "&idx=" + idx;
			if(!(data = extraHWUpdateParams(validators)))
				return;
			if(!GetStdFields(data))
				return;
			if(data["extra"])
				extraTxt = "&extra=" + encodeURIComponent(data["extra"]);
			$.ajax({
				url: "json.htm?type=command&param=" + mode + "hardware&htype=" + hardwaretype +
				"&loglevel=" + logLevel +
				"&address=" + data["Address"] +
				"&port=" + data["Port"] +
				"&username=" + data["Username"] +
				"&password=" + data["Password"] +
				extraTxt +
				"&name=" + data["Name"] +
				"&enabled=" + enabled +
				idxTxt +
				"&datatimeout=" + timeout +
				"&Mode1=" + data["Mode1"] + "&Mode2=" + data["Mode2"] + "&Mode3=" + data["Mode3"] + "&Mode4=" + data["Mode4"] + "&Mode5=" + data["Mode5"] + "&Mode6=" + data["Mode6"],
				async: false,
				dataType: 'json',
				success: function (data) {
					RefreshHardwareTable();
				},
				error: function () {
					ShowNotify($.t('Problem updating hardware!'), 2500, true);
				}
			});
			return;
		}

		UpdateHardware = function (idx, Mode1, Mode2, Mode3, Mode4, Mode5, Mode6) {
			var hardwaretype = $("#hardwarecontent #hardwareparamstable #combotype option:selected").val();
			if (typeof hardwaretype == 'undefined') {
				ShowNotify($.t('Unknown device selected!'), 2500, true);
				return;
			}

			var bEnabled = $('#hardwarecontent #hardwareparamstable #enabled').is(":checked");
			var datatimeout = $('#hardwarecontent #hardwareparamstable #combodatatimeout').val();

			var logLevel = 0;
			if ($("#hardwarecontent #hardwareparamstable #loglevelInfo").prop("checked"))
				logLevel |= 1;
			if ($("#hardwarecontent #hardwareparamstable #loglevelStatus").prop("checked"))
				logLevel |= 2;
			if ($("#hardwarecontent #hardwareparamstable #loglevelError").prop("checked"))
				logLevel |= 4;

			var text = $("#hardwarecontent #hardwareparamstable #combotype option:selected").text();

			if($scope.calledFetch) {
				ActionDomoticzHW("update", hardwaretype, logLevel, datatimeout, bEnabled, idx);
				return;
			}

			var name = $("#hardwarecontent #hardwareparamstable #hardwarename").val();
			if (name == "") {
				ShowNotify($.t('Please enter a Name!'), 2500, true);
				return;
			}

			// Handle plugins 1st because all the text indexof logic below will have unpredictable impacts for plugins
			if (!$.isNumeric(hardwaretype)) {
				var selector = "#hardwarecontent #divpythonplugin #" + hardwaretype;
				var bIsOK = true;
				// Make sure that all required fields have values
				$(selector + " .text").each(function () {
					if ((typeof (this.attributes.required) != "undefined") && (this.value == "") && (typeof (this.attributes["data-haspwd"]) == "undefined")) {
						$(selector + " #" + this.id).focus();
						ShowNotify($.t('Please enter value for required field'), 2500, true);
						bIsOK = false;
					}
					return bIsOK;
				});
				if (bIsOK) {
					var pluginSettings = CollectPluginSettings(selector);
					$.ajax({
						url: "json.htm?type=command&param=updatehardware&htype=94" +
						"&loglevel=" + logLevel +
						"&idx=" + idx +
						"&name=" + encodeURIComponent(name) +
						"&username=" + encodeURIComponent(($(selector + " #Username").length == 0) ? "" : $(selector + " #Username").val()) +
						"&password=" + encodeURIComponent(($(selector + " #Password").length == 0) ? "" : $(selector + " #Password").val()) +
						"&address=" + encodeURIComponent(($(selector + " #Address").length == 0) ? "" : $(selector + " #Address").val()) +
						"&port=" + encodeURIComponent(($(selector + " #Port").length == 0) ? "" : $(selector + " #Port").val()) +
						"&serialport=" + encodeURIComponent(($(selector + " #SerialPort").length == 0) ? "" : $(selector + " #SerialPort").val()) +
						"&Mode1=" + encodeURIComponent(($(selector + " #Mode1").length == 0) ? "" : $(selector + " #Mode1").val()) +
						"&Mode2=" + encodeURIComponent(($(selector + " #Mode2").length == 0) ? "" : $(selector + " #Mode2").val()) +
						"&Mode3=" + encodeURIComponent(($(selector + " #Mode3").length == 0) ? "" : $(selector + " #Mode3").val()) +
						"&Mode4=" + encodeURIComponent(($(selector + " #Mode4").length == 0) ? "" : $(selector + " #Mode4").val()) +
						"&Mode5=" + encodeURIComponent(($(selector + " #Mode5").length == 0) ? "" : $(selector + " #Mode5").val()) +
						"&Mode6=" + encodeURIComponent(($(selector + " #Mode6").length == 0) ? "" : $(selector + " #Mode6").val()) +
						"&extra=" + encodeURIComponent(hardwaretype) +
						"&enabled=" + bEnabled +
						"&datatimeout=" + datatimeout +
						"&settings=" + encodeURIComponent(JSON.stringify(pluginSettings || {})),
						async: false,
						dataType: 'json',
						success: function (data) {
							RefreshHardwareTable();
						},
						error: function () {
							ShowNotify($.t('Problem updating hardware!'), 2500, true);
						}
					});
				}
				return;
			}
			if (text.indexOf("1-Wire") >= 0) {
				var extra = $("#hardwarecontent #div1wire #owfspath").val();
				var Mode1 = $("#hardwarecontent #div1wire #OneWireSensorPollPeriod").val();
				var Mode2 = $("#hardwarecontent #div1wire #OneWireSwitchPollPeriod").val();
				$.ajax({
					url: "json.htm?type=command&param=updatehardware&htype=" + hardwaretype +
					"&loglevel=" + logLevel +
					"&extra=" + encodeURIComponent(extra) +
					"&name=" + encodeURIComponent(name) +
					"&enabled=" + bEnabled +
					"&idx=" + idx +
					"&datatimeout=" + datatimeout +
					"&Mode1=" + Mode1 + "&Mode2=" + Mode2 + "&Mode3=" + Mode3 + "&Mode4=" + Mode4 + "&Mode5=" + Mode5 + "&Mode6=" + Mode6,
					async: false,
					dataType: 'json',
					success: function (data) {
						RefreshHardwareTable();
					},
					error: function () {
						ShowNotify($.t('Problem updating hardware!'), 2500, true);
					}
				});
			}
			else if (
				(text.indexOf("Panasonic") >= 0) ||
				(text.indexOf("BleBox") >= 0) ||
				(text.indexOf("TE923") >= 0) ||
				(text.indexOf("Volcraft") >= 0) ||
				(text.indexOf("GPIO") >= 0) ||
				(text.indexOf("Dummy") >= 0) ||
				(text.indexOf("System Alive") >= 0) ||
				(text.indexOf("PiFace") >= 0) ||
				(text.indexOf("I2C ") >= 0) ||
				(text.indexOf("Kodi Media") >= 0) ||
				(text.indexOf("Evohome") >= 0 && text.indexOf("script") >= 0) ||
				(text.indexOf("YeeLight") >= 0) ||
				(text.indexOf("Arilux AL-LC0x") >= 0) ||
				(text.indexOf("sysfs GPIO") >= 0) ||
				(text.indexOf("Open-Meteo") >= 0)
				)
			 {
				// if hardwaretype == 1000 => I2C sensors grouping
				if (hardwaretype == 1000) {
					hardwaretype = $("#hardwareparamsi2clocal #comboi2clocal").find('option:selected').val();
				}
				var text1 = $("#hardwareparamsi2clocal #comboi2clocal").find('option:selected').text();
				if (text1.indexOf("I2C sensor") >= 0) {
					var i2cpath = $("#hardwareparamsi2clocal #i2cpath").val();
					var i2caddress = "";
					var i2cinvert = "";
					Mode1 = "";
				}
				if (text1.indexOf("I2C sensor PIO 8bit expander PCF8574") >= 0) {
					i2caddress = $("#hardwareparami2caddress #i2caddress").val();
					i2cinvert = $("#hardwareparami2cinvert #i2cinvert").prop("checked") ? 1 : 0;
					Mode1 = encodeURIComponent(i2cinvert);
				}
				else if (text1.indexOf("I2C sensor GPIO 16bit expander MCP23017") >= 0) {
					i2caddress = $("#hardwareparami2caddress #i2caddress").val();
					i2cinvert = $("#hardwareparami2cinvert #i2cinvert").prop("checked") ? 1 : 0;
					Mode1 = encodeURIComponent(i2cinvert);
				}
				if ((text.indexOf("GPIO") >= 0) && (text.indexOf("sysfs GPIO") == -1)) {
					var gpiodebounce = $("#hardwareparamsgpio #gpiodebounce").val();
					var gpioperiod = $("#hardwareparamsgpio #gpioperiod").val();
					var gpiopollinterval = $("#hardwareparamsgpio #gpiopollinterval").val();
					if (gpiodebounce == "") {
						gpiodebounce = "50";
					}
					if (gpioperiod == "") {
						gpioperiod = "50";
					}
					if (gpiopollinterval == "") {
						gpiopollinterval = "0";
					}
					Mode1 = gpiodebounce;
					Mode2 = gpioperiod;
					Mode3 = gpiopollinterval;
				}
				if (text.indexOf("sysfs GPIO") >= 0) {
					Mode1 = $('#hardwarecontent #hardwareparamssysfsgpio #sysfsautoconfigure').prop("checked") ? 1 : 0;
					Mode2 = $('#hardwarecontent #hardwareparamssysfsgpio #sysfsdebounce').val();
				}
				$.ajax({
					url: "json.htm?type=command&param=updatehardware&htype=" + hardwaretype +
					"&loglevel=" + logLevel +
					"&address=" + encodeURIComponent(i2caddress) +
					"&name=" + encodeURIComponent(name) +
					"&enabled=" + bEnabled +
					"&idx=" + idx +
					"&datatimeout=" + datatimeout +
					"&Mode1=" + Mode1 + "&Mode2=" + Mode2 + "&Mode3=" + Mode3 + "&Mode4=" + Mode4 + "&Mode5=" + Mode5 + "&Mode6=" + Mode6 +
					"&port=" + encodeURIComponent(i2cpath),
					async: false,
					dataType: 'json',
					success: function (data) {
						RefreshHardwareTable();
					},
					error: function () {
						ShowNotify($.t('Problem updating hardware!'), 2500, true);
					}
				});
			}
			else if (text.indexOf("USB") >= 0 || text == "Teleinfo EDF") {
				var Mode1 = "0";
				var password = "";
				var serialport = $("#hardwarecontent #divserial #comboserialport option:selected").text();
				if (typeof serialport == 'undefined') {
					if (bEnabled == true) {
						ShowNotify($.t('No serial port selected!'), 2500, true);
						return;
					}
					else {
						serialport = "";
					}
				}

				var extra = "";
				if (text.indexOf("Evohome") >= 0) {
					var baudrate = $("#hardwarecontent #divevohome #combobaudrateevohome option:selected").val();
					extra = $("#hardwarecontent #divevohome #controllerid").val();

					if (typeof baudrate == 'undefined') {
						ShowNotify($.t('No baud rate selected!'), 2500, true);
						return;
					}

					Mode1 = baudrate;
				}

				if (text.indexOf("MySensors") >= 0) {
					var baudrate = $("#hardwarecontent #divbaudratemysensors #combobaudrate option:selected").val();

					if (typeof baudrate == 'undefined') {
						ShowNotify($.t('No baud rate selected!'), 2500, true);
						return;
					}

					Mode1 = baudrate;
				}

				if (text.indexOf("P1 Smart Meter") >= 0) {
					var baudrate = $("#hardwarecontent #divbaudratep1 #combobaudratep1 option:selected").val();

					if (typeof baudrate == 'undefined') {
						ShowNotify($.t('No baud rate selected!'), 2500, true);
						return;
					}

					Mode1 = baudrate;
					Mode2 = $("#hardwarecontent #divcrcp1 #disablecrcp1").prop("checked") ? 0 : 1;
					var ratelimitp1 = $("#hardwarecontent #hardwareparamsratelimitp1 #ratelimitp1").val();
					if (ratelimitp1 == "") {
						ratelimitp1 = "0";
					}
					Mode3 = ratelimitp1;
					var decryptionkey = $("#hardwarecontent #divkeyp1p1 #decryptionkey").val();
					if (decryptionkey.length % 2 != 0 ) {
						ShowNotify($.t("Invallid Descryption Key Length!"), 2500, true);
						return;
					}
					password = decryptionkey;
				}
				if (text.indexOf("Teleinfo EDF") >= 0) {
					var baudrate = $("#hardwarecontent #divbaudrateteleinfo #combobaudrateteleinfo option:selected").val();

					if (typeof baudrate == 'undefined') {
						ShowNotify($.t('No baud rate selected!'), 2500, true);
						return;
					}

					Mode1 = baudrate;
					Mode2 = $("#hardwarecontent #divcrcp1 #disablecrcp1").prop("checked") ? 0 : 1;
					var ratelimitp1 = $("#hardwarecontent #hardwareparamsratelimitp1 #ratelimitp1").val();
					if (ratelimitp1 == "") {
						ratelimitp1 = "60";
					}
					Mode3 = ratelimitp1;
				}

				if (text.indexOf("S0 Meter") >= 0) {
					extra = $.devExtra;
				}

				if (text.indexOf("Denkovi") >= 0) {
					Mode1 = $("#hardwarecontent #divmodeldenkoviusbdevices #combomodeldenkoviusbdevices option:selected").val();
				}

				if (text.indexOf("EnOcean") >= 0 && text.indexOf("(ESP3)") >= 0) {
					Mode1 = $("#hardwarecontent #divenocean #usebaseid").prop("checked") ? 1 : 0;
				}

				if (text.indexOf("USBtin") >= 0) {
					//var Typecan = $("#hardwarecontent #divusbtin #combotypecanusbtin option:selected").val();
					var ActivateMultiblocV8 = $("#hardwarecontent #divusbtin #activateMultiblocV8").prop("checked") ? 1 : 0;
					var ActivateCanFree = $("#hardwarecontent #divusbtin #activateCanFree").prop("checked") ? 1 : 0;
					var DebugActiv = $("#hardwarecontent #divusbtin #combodebugusbtin option:selected").val();
					Mode1 = (ActivateCanFree&0x01);
					Mode1 <<= 1;
					Mode1 += (ActivateMultiblocV8&0x01);
					Mode2 = DebugActiv;
				}

				$.ajax({
					url: "json.htm?type=command&param=updatehardware&htype=" + hardwaretype +
					"&loglevel=" + logLevel +
					"&port=" + encodeURIComponent(serialport) +
					"&extra=" + extra +
					"&name=" + encodeURIComponent(name) +
					"&enabled=" + bEnabled +
					"&idx=" + idx +
					"&datatimeout=" + datatimeout +
					"&password=" + encodeURIComponent(password) +
					"&Mode1=" + Mode1 + "&Mode2=" + Mode2 + "&Mode3=" + Mode3 + "&Mode4=" + Mode4 + "&Mode5=" + Mode5 + "&Mode6=" + Mode6,
					async: false,
					dataType: 'json',
					success: function (data) {
						if ((bEnabled)&&(text.indexOf("RFXCOM") >= 0)) {
							ShowNotify($.t('Please wait. Updating ....!'), 2500);
							setTimeout(hideAndRefreshHardwareTable, 3000)
						} else {
							RefreshHardwareTable();
						}
					},
					error: function () {
						ShowNotify($.t('Problem updating hardware!'), 2500, true);
					}
				});
			}
			else if (text.indexOf("Motherboard") >= 0) {
				var mbMode = $("#hardwarecontent #divmotherboardmode #combomotherboardmode").val();
				var mbExtended = $("#hardwarecontent #divlhmextendedsensors #combolhmextendedsensors").val();
				var address = "";
				var port = "";
				var username = "";
				var password = "";
				if (mbMode == "1") {
					address = $("#hardwarecontent #divremote #tcpaddress").val();
					if (address == "") {
						ShowNotify($.t('Please enter an Address!'), 2500, true);
						return;
					}
					port = $("#hardwarecontent #divremote #tcpport").val();
					if (port == "") {
						ShowNotify($.t('Please enter a Port!'), 2500, true);
						return;
					}
					username = $("#hardwarecontent #divlogin #username").val();
					password = $("#hardwarecontent #divlogin #password").val();
				}
				$.ajax({
					url: "json.htm?type=command&param=updatehardware&htype=" + hardwaretype +
					"&loglevel=" + logLevel +
					"&address=" + encodeURIComponent(address) +
					"&port=" + encodeURIComponent(port) +
					"&username=" + encodeURIComponent(username) +
					"&password=" + encodeURIComponent(password) +
					"&name=" + encodeURIComponent(name) +
					"&enabled=" + bEnabled +
					"&idx=" + idx +
					"&datatimeout=" + datatimeout +
					"&Mode1=" + mbMode + "&Mode2=" + mbExtended + "&Mode3=0&Mode4=0&Mode5=0&Mode6=0",
					async: false,
					dataType: 'json',
					success: function (data) {
						RefreshHardwareTable();
					},
					error: function () {
						ShowNotify($.t('Problem updating hardware!'), 2500, true);
					}
				});
			}
			else if (
				(text.indexOf("LAN") >= 0 &&
					text.indexOf("YouLess") == -1 &&
					text.indexOf("Denkovi") == -1 &&
					text.indexOf("Relay-Net") == -1 &&
					text.indexOf("Satel Integra") == -1 &&
					text.indexOf("eHouse") == -1 &&
					text.indexOf("ETH8020") == -1 &&
					text.indexOf("Sterbox") == -1 &&
					text.indexOf("Anna") == -1 &&
					text.indexOf("KMTronic") == -1 &&
					text.indexOf("MQTT") == -1 &&
					text.indexOf("Razberry") == -1 &&
					text.indexOf("MyHome OpenWebNet with LAN interface") == -1 &&
					text.indexOf("EnphaseAPI") == -1
				)
			) {
				var password = "";
				var username = "";
				var address = $("#hardwarecontent #divremote #tcpaddress").val();
				if (address == "") {
					ShowNotify($.t('Please enter an Address!'), 2500, true);
					return;
				}
				var port = $("#hardwarecontent #divremote #tcpport").val();
				if (port == "") {
					ShowNotify($.t('Please enter an Port!'), 2500, true);
					return;
				}
				var intRegex = /^\d+$/;
				if (!intRegex.test(port)) {
					ShowNotify($.t('Please enter an Valid Port!'), 2500, true);
					return;
				}
				var extra = "";

				if (text.indexOf("Evohome") >= 0) {
					extra = $("#hardwarecontent #divevohometcp #controlleridevohometcp").val();
				}
				else if (text.indexOf("S0 Meter") >= 0) {
					extra = $.devExtra;
				}
				else if (text.indexOf("P1 Smart Meter") >= 0) {
					Mode2 = $("#hardwarecontent #divcrcp1 #disablecrcp1").prop("checked") ? 0 : 1;
					var ratelimitp1 = $("#hardwarecontent #hardwareparamsratelimitp1 #ratelimitp1").val();
					if (ratelimitp1 == "") {
						ratelimitp1 = "5";
					}
					Mode3 = ratelimitp1;
					var decryptionkey = $("#hardwarecontent #divkeyp1p1 #decryptionkey").val();
					if (decryptionkey.length % 2 != 0 ) {
						ShowNotify($.t("Invallid Descryption Key Length!"), 2500, true);
						return;
					}
					password = decryptionkey;
				}
				else if (text.indexOf("Teleinfo EDF") >= 0) {
					Mode2 = $("#hardwarecontent #divcrcp1 #disablecrcp1").prop("checked") ? 0 : 1;
					var ratelimitp1 = $("#hardwarecontent #hardwareparamsratelimitp1 #ratelimitp1").val();
					if (ratelimitp1 == "") {
						ratelimitp1 = "60";
					}
					Mode3 = ratelimitp1;
				}
				else if (text.indexOf("Intergas InComfort") >= 0) {
					username = $("#hardwarecontent #divlogin #username").val();
					password = $("#hardwarecontent #divlogin #password").val();
				}
				else if (text.indexOf("Enphase") >= 0) {
					Mode1 = $("#hardwarecontent #divenphase #pollinterval").val();
					Mode2 = 0;
					if ($("#hardwarecontent #divenphase #readinverters").prop("checked"))
						Mode2 = 1;
					Mode3 = 0;
					Mode4 = $("#hardwarecontent #divenphase #inverterdetails").val();

					if ($("#hardwarecontent #divenphase #dontreadmeteredvalues").prop("checked"))
						Mode3 = 1;
					username = $("#hardwarecontent #divlogin #username").val();
					password = $("#hardwarecontent #divlogin #password").val();
					extra = $("#hardwarecontent #divenphase #siteid").val();
				}
				else if (text.indexOf("Alfen") >= 0) {
					username = $("#hardwarecontent #divlogin #username").val();
					password = $("#hardwarecontent #divlogin #password").val();

					if (username == '') {
						username = 'admin';
					}
					if (password == '') {
						ShowNotify($.t('Please enter a Password!'), 2500, true);
						return;
					}
				}

				$.ajax({
					url: "json.htm?type=command&param=updatehardware&htype=" + hardwaretype +
					"&loglevel=" + logLevel +
					"&address=" + address +
					"&port=" + port +
					"&extra=" + extra +
					"&name=" + encodeURIComponent(name) +
					"&enabled=" + bEnabled +
					"&idx=" + idx +
					"&datatimeout=" + datatimeout +
					"&username=" + encodeURIComponent(username) +
					"&password=" + encodeURIComponent(password) +
					"&Mode1=" + Mode1 + "&Mode2=" + Mode2 + "&Mode3=" + Mode3 + "&Mode4=" + Mode4 + "&Mode5=" + Mode5 + "&Mode6=" + Mode6,
					async: false,
					dataType: 'json',
					success: function (data) {
						if ((bEnabled)&&(text.indexOf("RFXCOM") >= 0)) {
							ShowNotify($.t('Please wait. Updating ....!'), 2500);
							setTimeout(hideAndRefreshHardwareTable, 3000)
						} else {
							RefreshHardwareTable();
						}
					},
					error: function () {
						ShowNotify($.t('Problem updating hardware!'), 2500, true);
					}
				});
			}
			else if (
				(text.indexOf("LAN") >= 0 && ((text.indexOf("YouLess") >= 0) || (text.indexOf("Denkovi") >= 0)))
				|| (text.indexOf("Relay-Net") >= 0)
				|| (text.indexOf("Satel Integra") >= 0)
				|| (text.indexOf("eHouse") >= 0)
				|| (text.indexOf("Harmony") >= 0)
				|| (text.indexOf("Xiaomi Gateway") >= 0)
				|| (text.indexOf("MyHome OpenWebNet with LAN interface") >= 0)
			) {
				var address = $("#hardwarecontent #divremote #tcpaddress").val();
				if (text.indexOf("eHouse") >= 0) {
						if (address == "") address="192.168.0.200";
						}
				if (address == "") {
					ShowNotify($.t('Please enter an Address!'), 2500, true);
					return;
				}
				var port = $("#hardwarecontent #divremote #tcpport").val();
				if (text.indexOf("eHouse") >= 0) {
						if (port == "") port="9876";
						}

				if (port == "") {
					ShowNotify($.t('Please enter an Port!'), 2500, true);
					return;
				}
				var intRegex = /^\d+$/;
				if (!intRegex.test(port)) {
					ShowNotify($.t('Please enter an Valid Port!'), 2500, true);
					return;
				}

				if (text.indexOf("Satel Integra") >= 0) {
					var pollinterval = $("#hardwarecontent #hardwareparamspollinterval #pollinterval").val();
					if (pollinterval == "") {
						ShowNotify($.t('Please enter poll interval!'), 2500, true);
						return;
					}
					Mode1 = pollinterval;
				}
				else if (text.indexOf("eHouse") >= 0) {
					var pollinterval = $("#hardwarecontent #hardwareparamspollinterval #pollinterval").val();
					if (pollinterval == "") {
						ShowNotify($.t('Please enter poll interval!'), 2500, true);
						return;
						}
					Mode1 = pollinterval;
					Mode2 = $('#hardwarecontent #hardwareparamsehouse #ehouseautodiscovery').prop("checked") ? 1 : 0;
					Mode3 = $("#hardwarecontent #hardwareparamsehouse #ehouseaddalarmin").prop("checked") ? 1 : 0;
					Mode4 = $("#hardwarecontent #hardwareparamsehouse #ehouseprodiscovery").prop("checked") ? 1 : 0;
					Mode5 = $("#hardwarecontent #hardwareparamsehouse #ehouseopts").val();
					Mode6 = $("#hardwarecontent #hardwareparamsehouse #ehouseopts2").val();
				}
				if (text.indexOf("Denkovi") >= 0) {
					var pollinterval = $("#hardwarecontent #hardwareparamspollinterval #pollinterval").val();
					if (pollinterval == "") {
						ShowNotify($.t('Please enter poll interval!'), 2500, true);
						return;
					}
					Mode1 = pollinterval;
					if (text.indexOf("Modules with LAN (HTTP)") >= 0)
						Mode2 = $("#hardwarecontent #divmodeldenkovidevices #combomodeldenkovidevices option:selected").val();
					//else if (text.indexOf("Modules with LAN (TCP)") >= 0)
					//	Mode2 = $("#hardwarecontent #divmodeldenkovitcpdevices #combomodeldenkovitcpdevices option:selected").val();
					else if (text.indexOf("Modules with LAN (TCP)") >= 0) {
						Mode2 = $("#hardwarecontent #divmodeldenkovitcpdevices #combomodeldenkovitcpdevices option:selected").val();
						Mode3 = $("#hardwarecontent #divmodeldenkovitcpdevices #denkovislaveid").val();
						if(Mode2 == "1"){
							var intRegex = /^\d+$/;
							if (isNaN(Mode3) || Number(Mode3) < 1 || Number(Mode3) > 247) {
								ShowNotify($.t('Invalid Slave ID! Enter value from 1 to 247!'), 2500, true);
								return;
							}
						} else
							Mode3 = "0";
					}
					Mode4 = "0";
					Mode5 = "0";
					Mode6 = "0";
				}
				else if (text.indexOf("Relay-Net") >= 0) {
					Mode1 = $('#hardwarecontent #hardwareparamsrelaynet #relaynetpollinputs').prop("checked") ? 1 : 0;
					Mode2 = $('#hardwarecontent #hardwareparamsrelaynet #relaynetpollrelays').prop("checked") ? 1 : 0;
					var pollinterval = $("#hardwarecontent #hardwareparamsrelaynet #relaynetpollinterval").val();
					var inputcount = $("#hardwarecontent #hardwareparamsrelaynet #relaynetinputcount").val();
					var relaycount = $("#hardwarecontent #hardwareparamsrelaynet #relaynetrelaycount").val();

					if (pollinterval == "") {
						ShowNotify($.t('Please enter poll interval!'), 2500, true);
						return;
					}

					if (inputcount == "") {
						ShowNotify($.t('Please enter input count!'), 2500, true);
						return;
					}

					if (relaycount == "") {
						ShowNotify($.t('Please enter relay count!'), 2500, true);
						return;
					}

					Mode3 = pollinterval;
					Mode4 = inputcount;
					Mode5 = relaycount;
				}
				var password = $("#hardwarecontent #divlogin #password").val();
				if (text.indexOf("eHouse") >= 0) {
					if (password == "") {
						ShowNotify($.t('Please enter ASCII password - 6 characters'), 2500, true);
					}
				}
				if (text.indexOf("MyHome OpenWebNet with LAN interface") >= 0) {
					if (password != "") {
						if ((password.length < 5) || (password.length > 16)) {
							ShowNotify($.t('Please enter a password between 5 and 16 characters!'), 2500, true);
							return;
						}
					}

					var ratelimitp1 = $("#hardwarecontent #hardwareparamsratelimitp1 #ratelimitp1").val();
					if ((ratelimitp1 == "") || (isNaN(ratelimitp1))) {
						ShowNotify($.t('Please enter rate limit!'), 2500, true);
						return;
					}
					Mode1 = ratelimitp1;

					var ensynchro = $("#hardwarecontent #hardwareparamsensynchro #ensynchro").val();
					if ((ensynchro == "") || (isNaN(ensynchro))) {
						ShowNotify($.t('Please enter time sinchronization!'), 2500, true);
						return;
					}
					Mode2 = ensynchro;
					Mode3 = $("#hardwarecontent #ownsetpointmethod").val();
				}
				$.ajax({
					url: "json.htm?type=command&param=updatehardware&htype=" + hardwaretype +
					"&loglevel=" + logLevel +
					"&address=" + address +
					"&port=" + port +
					"&name=" + encodeURIComponent(name) +
					"&password=" + encodeURIComponent(password) +
					"&enabled=" + bEnabled +
					"&idx=" + idx +
					"&datatimeout=" + datatimeout +
					"&Mode1=" + Mode1 + "&Mode2=" + Mode2 + "&Mode3=" + Mode3 + "&Mode4=" + Mode4 + "&Mode5=" + Mode5 + "&Mode6=" + Mode6,
					async: false,
					dataType: 'json',
					success: function (data) {
						RefreshHardwareTable();
					},
					error: function () {
						ShowNotify($.t('Problem updating hardware!'), 2500, true);
					}
				});
			}
			else if (
				(text.indexOf("Domoticz") >= 0) ||
				(text.indexOf("Eco Devices") >= 0) ||
				(text.indexOf("ETH8020") >= 0) ||
				(text.indexOf("Sterbox") >= 0) ||
				(text.indexOf("Anna") >= 0) ||
				(text.indexOf("KMTronic") >= 0) ||
				(text.indexOf("MySensors Gateway with MQTT") >= 0) ||
				(text.indexOf("Razberry") >= 0)
			) {
				var address = $("#hardwarecontent #divremote #tcpaddress").val();
				if (address == "") {
					ShowNotify($.t('Please enter an Address!'), 2500, true);
					return;
				}
				var port = $("#hardwarecontent #divremote #tcpport").val();
				if (port == "") {
					ShowNotify($.t('Please enter an Port!'), 2500, true);
					return;
				}
				var intRegex = /^\d+$/;
				if (!intRegex.test(port)) {
					ShowNotify($.t('Please enter an Valid Port!'), 2500, true);
					return;
				}
				var username = $("#hardwarecontent #divlogin #username").val();
				var password = $("#hardwarecontent #divlogin #password").val();
				var extra = "";
				var Mode1 = "";
				if (text.indexOf("MySensors Gateway with MQTT") >= 0) {
					extra = $("#hardwarecontent #divmysensorsmqtt #filename").val();
					Mode1 = $("#hardwarecontent #divmysensorsmqtt #combotopicselect").val();
					Mode2 = $("#hardwarecontent #divmysensorsmqtt #combotlsversion").val();
					Mode3 = $("#hardwarecontent #divmysensorsmqtt #combopreventloop").val();

					if ($("#hardwarecontent #divmysensorsmqtt #filename").val().indexOf("#") >= 0) {
						ShowNotify($.t('CA Filename cannot contain a "#" symbol!'), 2500, true);
						return;
					}
					if ($("#hardwarecontent #divmysensorsmqtt #mqtttopicin").val().indexOf("#") >= 0) {
						ShowNotify($.t('Publish Prefix cannot contain a "#" symbol!'), 2500, true);
						return;
					}
					if ($("#hardwarecontent #divmysensorsmqtt #mqtttopicout").val().indexOf("#") >= 0) {
						ShowNotify($.t('Subscribe Prefix cannot contain a "#" symbol!'), 2500, true);
						return;
					}
					if ((Mode1 == 2) && (($("#hardwarecontent #divmysensorsmqtt #mqtttopicin").val() == "") || ($("#hardwarecontent #divmysensorsmqtt #mqtttopicout").val() == ""))) {
						ShowNotify($.t('Please enter Topic Prefixes!'), 2500, true);
						return;
					}
					if (Mode1 == 2) {
						if (($("#hardwarecontent #divmysensorsmqtt #mqtttopicin").val() == "") ||
						    ($("#hardwarecontent #divmysensorsmqtt #mqtttopicout").val() == "")
						) {
							ShowNotify($.t('Please enter Topic Prefixes!'), 2500, true);
							return;
						}
						extra += "#";
					 	extra += $("#hardwarecontent #divmysensorsmqtt #mqtttopicin").val();
						extra += "#";
						extra += $("#hardwarecontent #divmysensorsmqtt #mqtttopicout").val();
					}
					extra = encodeURIComponent(extra);
				}
				if (text.indexOf("Eco Devices") >= 0) {
					Mode1 = $("#hardwarecontent #divmodelecodevices #combomodelecodevices option:selected").val();
					var ratelimitp1 = $("#hardwarecontent #hardwareparamsratelimitp1 #ratelimitp1").val();
					if (ratelimitp1 == "") {
						ratelimitp1 = "60";
					}
					Mode2 = ratelimitp1;
				}

				$.ajax({
					url: "json.htm?type=command&param=updatehardware&htype=" + hardwaretype +
					"&loglevel=" + logLevel +
					"&address=" + address +
					"&port=" + port +
					"&username=" + encodeURIComponent(username) +
					"&password=" + encodeURIComponent(password) +
					"&extra=" + encodeURIComponent(extra) +
					"&name=" + encodeURIComponent(name) +
					"&enabled=" + bEnabled +
					"&idx=" + idx +
					"&datatimeout=" + datatimeout +
					"&Mode1=" + Mode1 + "&Mode2=" + Mode2 + "&Mode3=" + Mode3 + "&Mode4=" + Mode4 + "&Mode5=" + Mode5 + "&Mode6=" + Mode6,
					async: false,
					dataType: 'json',
					success: function (data) {
						RefreshHardwareTable();
					},
					error: function () {
						ShowNotify($.t('Problem updating hardware!'), 2500, true);
					}
				});
			}
			else if (text.indexOf("Philips Hue") >= 0) {
				var address = $("#hardwarecontent #divremote #tcpaddress").val();
				if (address == "") {
					ShowNotify($.t('Please enter an Address!'), 2500, true);
					return;
				}
				var port = 443;
				var username = $("#hardwarecontent #hardwareparamsphilipshue #username").val();
				if (username == "") {
					ShowNotify($.t('Please enter a username!'), 2500, true);
					return;
				}
				var pollinterval = $("#hardwarecontent #hardwareparamsphilipshue #pollinterval").val();
				if (pollinterval == "") {
					ShowNotify($.t('Please enter poll interval!'), 2500, true);
					return;
				}
				Mode1 = pollinterval;
				Mode2 = 0;
				if($("#hardwarecontent #hardwareparamsphilipshue #addgroups").prop('checked')) {
					Mode2 |= 1;
				}
				if($("#hardwarecontent #hardwareparamsphilipshue #addscenes").prop('checked')) {
					Mode2 |= 2;
				}
				$.ajax({
					url: "json.htm?type=command&param=updatehardware&htype=" + hardwaretype +
					"&loglevel=" + logLevel +
					"&address=" + address +
					"&port=" + port +
					"&username=" + encodeURIComponent(username) +
					"&name=" + encodeURIComponent(name) +
					"&enabled=" + bEnabled +
					"&idx=" + idx +
					"&datatimeout=" + datatimeout +
					"&Mode1=" + Mode1 + "&Mode2=" + Mode2 + "&Mode3=" + Mode3 + "&Mode4=" + Mode4 + "&Mode5=" + Mode5 + "&Mode6=" + Mode6,
					async: false,
					dataType: 'json',
					success: function (data) {
						RefreshHardwareTable();
					},
					error: function () {
						ShowNotify($.t('Problem updating hardware!'), 2500, true);
					}
				});
			}
			else if ((text.indexOf("HTTP/HTTPS") >= 0)) {
				var url = $("#hardwarecontent #divhttppoller #url").val();
				if (url == "") {
					ShowNotify($.t('Please enter an url!'), 2500, true);
					return;
				}
				var script = $("#hardwarecontent #divhttppoller #script").val();
				if (script == "") {
					ShowNotify($.t('Please enter a script!'), 2500, true);
					return;
				}
				var refresh = $("#hardwarecontent #divhttppoller #refresh").val();
				if (refresh == "") {
					ShowNotify($.t('Please enter a refresh rate!'), 2500, true);
					return;
				}
				var username = $("#hardwarecontent #divlogin #username").val();
				var password = $("#hardwarecontent #divlogin #password").val();
				var method = $("#hardwarecontent #divhttppoller #combomethod option:selected").val();
				if (typeof method == 'undefined') {
					ShowNotify($.t('No HTTP method selected!'), 2500, true);
					return;
				}
				var contenttype = $("#hardwarecontent #divhttppoller #contenttype").val();
				var headers = $("#hardwarecontent #divhttppoller #headers").val();
				var postdata = $("#hardwarecontent #divhttppoller #postdata").val();
				var extra = btoa(script) + "|" + btoa(method) + "|" + btoa(contenttype) + "|" + btoa(headers);
				if (method == "1") {
					extra = extra + "|" + btoa(postdata);
				}

				$.ajax({
					url: "json.htm?type=command&param=updatehardware&htype=" + hardwaretype +
					"&loglevel=" + logLevel +
					"&port=" + refresh +
					"&username=" + encodeURIComponent(username) +
					"&password=" + encodeURIComponent(password) +
					"&name=" + encodeURIComponent(name) +
					"&enabled=" + bEnabled +
					"&idx=" + idx +
					"&datatimeout=" + datatimeout +
					"&address=" + encodeURIComponent(url) +
					"&extra=" + extra,
					async: false,
					dataType: 'json',
					success: function (data) {
						RefreshHardwareTable();
					},
					error: function () {
						ShowNotify($.t('Problem updating hardware!'), 2500, true);
					}
				});
			}
			else if ((text.indexOf("Underground") >= 0) || (text.indexOf("DarkSky") >= 0) || (text.indexOf("Visual Crossing") >= 0) || (text.indexOf("AccuWeather") >= 0)) {
				var apikey = $("#hardwarecontent #divunderground #apikey").val();
				if (apikey == "") {
					ShowNotify($.t('Please enter an API Key!'), 2500, true);
					return;
				}
				var location = $("#hardwarecontent #divunderground #location").val();
				if (location == "") {
					ShowNotify($.t('Please enter an Location!'), 2500, true);
					return;
				}
				$.ajax({
					url: "json.htm?type=command&param=updatehardware&htype=" + hardwaretype +
					"&loglevel=" + logLevel +
					"&username=" + encodeURIComponent(apikey) +
					"&password=" + encodeURIComponent(location) +
					"&name=" + encodeURIComponent(name) +
					"&enabled=" + bEnabled +
					"&idx=" + idx +
					"&datatimeout=" + datatimeout +
					"&Mode1=" + Mode1 + "&Mode2=" + Mode2 + "&Mode3=" + Mode3 + "&Mode4=" + Mode4 + "&Mode5=" + Mode5 + "&Mode6=" + Mode6,
					async: false,
					dataType: 'json',
					success: function (data) {
						RefreshHardwareTable();
					},
					error: function () {
						ShowNotify($.t('Problem updating hardware!'), 2500, true);
					}
				});
			}
			else if(text.indexOf("Meteorologisk") >= 0){
				var location = $("#hardwarecontent #divmeteorologisk #location").val();
				if (location == "") {
					ShowNotify($.t('Please enter an Location specifying Latitude, Longitude (or 0 to use Domoticz home location)!'), 2500, true);
					return;
				}
				$.ajax({
					url: "json.htm?type=command&param=updatehardware&htype=" + hardwaretype +
					"&loglevel=" + logLevel +
					"&password=" + encodeURIComponent(location) +
					"&name=" + encodeURIComponent(name) +
					"&enabled=" + bEnabled +
					"&idx=" + idx +
					"&datatimeout=" + datatimeout +
					"&Mode1=" + Mode1 + "&Mode2=" + Mode2 + "&Mode3=" + Mode3 + "&Mode4=" + Mode4 + "&Mode5=" + Mode5 + "&Mode6=" + Mode6,
					async: false,
					dataType: 'json',
					success: function (data) {
						RefreshHardwareTable();
					},
					error: function () {
						ShowNotify($.t('Problem updating hardware!'), 2500, true);
					}
				});
			}
			else if(text.indexOf("Open Weather Map") >= 0){
				var apikey = $("#hardwarecontent #divopenweathermap #apikey").val();
				if (apikey == "") {
					ShowNotify($.t('Please enter an API Key!'), 2500, true);
					return;
				}
				var location = $("#hardwarecontent #divopenweathermap #location").val();
				if (location == "") {
					ShowNotify($.t('Please enter an Location (or 0 to use Domoticz home location)!'), 2500, true);
					return;
				}
				var adddayforecast = $("#hardwarecontent #divopenweathermap #adddayforecast").prop("checked") ? 1 : 0;
				var addhourforecast = $("#hardwarecontent #divopenweathermap #addhourforecast").prop("checked") ? 1 : 0;
				var adddescdev = $("#hardwarecontent #divopenweathermap #adddescdev").prop("checked") ? 1 : 0;
				var useowmforecast = $("#hardwarecontent #divopenweathermap #useowmforecast").prop("checked") ? 1 : 0;
				var apiversion = $("#hardwarecontent #divopenweathermap #comboapiversion").val();

				$.ajax({
					url: "json.htm?type=command&param=updatehardware&htype=" + hardwaretype +
					"&loglevel=" + logLevel +
					"&username=" + encodeURIComponent(apikey) +
					"&password=" + encodeURIComponent(location) +
					"&name=" + encodeURIComponent(name) +
					"&enabled=" + bEnabled +
					"&idx=" + idx +
					"&datatimeout=" + datatimeout +
					"&Mode1=" + adddayforecast + "&Mode2=" + addhourforecast + "&Mode3=" + adddescdev + "&Mode4=" + useowmforecast + "&Mode5=" + apiversion + "&Mode6=" + Mode6,
					async: false,
					dataType: 'json',
					success: function (data) {
						RefreshHardwareTable();
					},
					error: function () {
						ShowNotify($.t('Problem updating hardware!'), 2500, true);
					}
				});
			}
			else if (text.indexOf("Buienradar") >= 0) {
				var timeframe = $("#hardwarecontent #divbuienradar #timeframe").val();
				if (timeframe == 0) {
					timeframe = 30;
				}
				var threshold = $("#hardwarecontent #divbuienradar #threshold").val();
				if (threshold == 0) {
					threshold = 25;
				}
				var location = $("#hardwarecontent #divbuienradar #location").val();
				$.ajax({
					url: "json.htm?type=command&param=updatehardware&htype=" + hardwaretype +
					"&loglevel=" + logLevel +
					"&password=" + location +
					"&name=" + encodeURIComponent(name) +
					"&enabled=" + bEnabled +
					"&idx=" + idx +
					"&datatimeout=" + datatimeout +
					"&Mode1=" + timeframe + "&Mode2=" + threshold + "&Mode3=" + Mode3 + "&Mode4=" + Mode4 + "&Mode5=" + Mode5 + "&Mode6=" + Mode6,
					async: false,
					dataType: 'json',
					success: function (data) {
						RefreshHardwareTable();
					},
					error: function () {
						ShowNotify($.t('Problem updating hardware!'), 2500, true);
					}
				});
			} else if (text.indexOf("SolarEdge via Web") >= 0) {
				var apikey = $("#hardwarecontent #divsolaredgeapi #apikey").val();
				var oauthclientid = $("#hardwarecontent #divsolaredgeapi #oauthclientid").val();
				var oauthclientsecret = $("#hardwarecontent #divsolaredgeapi #oauthclientsecret").val();
				var oauthcode = $("#hardwarecontent #divsolaredgeapi #oauthcode").val();
				if (apikey == "" && (oauthclientid == "" || oauthclientsecret == "")) {
					ShowNotify($.t('Please enter a Fleet API Key, or an OAuth2 Client ID and Client Secret!'), 2500, true);
					return;
				}
				var webusername = $("#hardwarecontent #divsolaredgeapi #webusername").val();
				var webpassword = $("#hardwarecontent #divsolaredgeapi #webpassword").val();
				var siteid = $("#hardwarecontent #divsolaredgeapi #siteid").val();
				var polloptimizers = $("#hardwarecontent #divsolaredgeapi #polloptimizers").prop("checked") ? 1 : 0;
				var pollinterval = Math.min(360, Math.max(15, parseInt($("#hardwarecontent #divsolaredgeapi #solaredgepollinterval").val()) || 15));
				var extra = encodeURIComponent(webusername + "|" + siteid + "|" + btoa(oauthclientid) + "|" + btoa(oauthclientsecret) + "|" + btoa(oauthcode));

				$.ajax({
					url: "json.htm?type=command&param=updatehardware&htype=" + hardwaretype +
					"&loglevel=" + logLevel +
					"&username=" + encodeURIComponent(apikey) +
					"&password=" + encodeURIComponent(webpassword) +
					"&extra=" + extra +
					"&Mode1=" + polloptimizers +
					"&Mode2=" + pollinterval +
					"&name=" + encodeURIComponent(name) +
					"&enabled=" + bEnabled +
					"&idx=" + idx +
					"&datatimeout=" + datatimeout,
					async: false,
					dataType: 'json',
					success: function (data) {
						RefreshHardwareTable();
					},
					error: function () {
						ShowNotify($.t('Problem updating hardware!'), 2500, true);
					}
				});
			}
			else if (text.indexOf("Nest Th") >= 0 && text.indexOf("OAuth") >= 0) {
				var apikey = $("#hardwarecontent #divnestoauthapi #apikey").val();
				var productid = $("#hardwarecontent #divnestoauthapi #productid").val();
				var productsecret = $("#hardwarecontent #divnestoauthapi #productsecret").val();
				var productpin = $("#hardwarecontent #divnestoauthapi #productpin").val();

				if (apikey == "" && (productid == "" || productsecret == "" || productpin == "")) {
					ShowNotify($.t('Please enter an API Key or a combination of Product Id, Product Secret and PIN!'), 2500, true);
					return;
				}

				var extra = btoa(productid) + "|" + btoa(productsecret) + "|" + btoa(productpin);
				console.log("Updating extra1: " + extra);

				$.ajax({
					url: "json.htm?type=command&param=updatehardware&htype=" + hardwaretype +
						"&loglevel=" + logLevel +
						"&username=" + encodeURIComponent(apikey) +
						"&name=" + encodeURIComponent(name) +
						"&enabled=" + bEnabled +
						"&idx=" + idx +
						"&extra=" + extra +
						"&datatimeout=" + datatimeout,
					async: false,
					dataType: 'json',
					success: function (data) {
						RefreshHardwareTable();
					},
					error: function () {
						ShowNotify($.t('Problem updating hardware!'), 2500, true);
					}
				});
			}
			else if (text.indexOf("SBFSpot") >= 0) {
				var configlocation = $("#hardwarecontent #divlocation #location").val();
				if (configlocation == "") {
					ShowNotify($.t('Please enter an Location!'), 2500, true);
					return;
				}
				$.ajax({
					url: "json.htm?type=command&param=updatehardware&htype=" + hardwaretype +
					"&loglevel=" + logLevel +
					"&username=" + encodeURIComponent(configlocation) +
					"&name=" + encodeURIComponent(name) +
					"&enabled=" + bEnabled +
					"&idx=" + idx +
					"&datatimeout=" + datatimeout +
					"&Mode1=" + Mode1 + "&Mode2=" + Mode2 + "&Mode3=" + Mode3 + "&Mode4=" + Mode4 + "&Mode5=" + Mode5 + "&Mode6=" + Mode6,
					async: false,
					dataType: 'json',
					success: function (data) {
						RefreshHardwareTable();
					},
					error: function () {
						ShowNotify($.t('Problem updating hardware!'), 2500, true);
					}
				});
			}
			else if (text.indexOf("Toon") >= 0) {
				var username = $("#hardwarecontent #divlogin #username").val();
				var password = $("#hardwarecontent #divlogin #password").val();
				var agreement = $("#hardwarecontent #divenecotoon #agreement").val();
				$.ajax({
					url: "json.htm?type=command&param=updatehardware&htype=" + hardwaretype +
					"&loglevel=" + logLevel +
					"&username=" + encodeURIComponent(username) +
					"&password=" + encodeURIComponent(password) +
					"&name=" + encodeURIComponent(name) +
					"&enabled=" + bEnabled +
					"&idx=" + idx +
					"&datatimeout=" + datatimeout +
					"&Mode1=" + agreement,
					async: false,
					dataType: 'json',
					success: function (data) {
						RefreshHardwareTable();
					},
					error: function () {
						ShowNotify($.t('Problem updating hardware!'), 2500, true);
					}
				});
			}
			else if (text.indexOf("Tesla") >= 0) {
				var username = $("#hardwarecontent #divlogin #username").val();
				var password = $("#hardwarecontent #divlogin #password").val();
				var vinnr = $("#hardwarecontent #divtesla #vinnr").val();
				var apikey = $("#hardwarecontent #divtesla #apikey").val();
				var activeinterval = parseInt($("#hardwarecontent #divtesla #activeinterval").val());
				if (activeinterval < 1) {
					activeinterval = 1;
				}
				var defaultinterval = parseInt($("#hardwarecontent #divtesla #defaultinterval").val());
				if (defaultinterval < 1) {
					defaultinterval = 20;
				}
				var allowwakeup = $("#hardwarecontent #divtesla #comboallowwakeup").val();
				var extra = vinnr;
				if (apikey != "") {
					extra = extra + "|" + btoa(apikey);
				}
				$.ajax({
					url: "json.htm?type=command&param=updatehardware&htype=" + hardwaretype +
					"&loglevel=" + logLevel +
					"&username=" + encodeURIComponent(username) +
					"&password=" + encodeURIComponent(password) +
					"&name=" + encodeURIComponent(name) +
					"&enabled=" + bEnabled +
					"&idx=" + idx +
					"&datatimeout=" + datatimeout +
					"&extra=" + extra +
					"&Mode1=" + defaultinterval +
					"&Mode2=" + activeinterval +
					"&Mode3=" + allowwakeup,
					async: false,
					dataType: 'json',
					success: function (data) {
						RefreshHardwareTable();
					},
					error: function () {
						ShowNotify($.t('Problem updating hardware!'), 2500, true);
					}
				});
			}
			else if (text.indexOf("Mercedes") >= 0) {
				var username = $("#hardwarecontent #divlogin #username").val();
				var password = $("#hardwarecontent #divlogin #password").val();
				var vinnr = $("#hardwarecontent #divmercedes #vinnr").val();
				var activeinterval = parseInt($("#hardwarecontent #divmercedes #activeinterval").val());
				if (activeinterval < 1) {
					activeinterval = 1;
				}
				var defaultinterval = parseInt($("#hardwarecontent #divmercedes #defaultinterval").val());
				if (defaultinterval < 1) {
					defaultinterval = 20;
				}
				var allowwakeup = $("#hardwarecontent #divmercedes #comboallowwakeup").val();
				$.ajax({
					url: "json.htm?type=command&param=updatehardware&htype=" + hardwaretype +
					"&loglevel=" + logLevel +
					"&username=" + encodeURIComponent(username) +
					"&password=" + encodeURIComponent(password) +
					"&name=" + encodeURIComponent(name) +
					"&enabled=" + bEnabled +
					"&idx=" + idx +
					"&datatimeout=" + datatimeout +
					"&extra=" + vinnr +
					"&Mode1=" + defaultinterval +
					"&Mode2=" + activeinterval +
					"&Mode3=" + allowwakeup,
					async: false,
					dataType: 'json',
					success: function (data) {
						RefreshHardwareTable();
					},
					error: function () {
						ShowNotify($.t('Problem updating hardware!'), 2500, true);
					}
				});
			}
			else if (
				(text.indexOf("ICY") >= 0) ||
				(text.indexOf("Atag") >= 0) ||
				(text.indexOf("Nest Th") >= 0 && text.indexOf("OAuth") === -1) ||
				(text.indexOf("PVOutput") >= 0)
			) {
				var username = $("#hardwarecontent #divlogin #username").val();
				var password = $("#hardwarecontent #divlogin #password").val();
				$.ajax({
					url: "json.htm?type=command&param=updatehardware&htype=" + hardwaretype +
					"&loglevel=" + logLevel +
					"&username=" + encodeURIComponent(username) +
					"&password=" + encodeURIComponent(password) +
					"&name=" + encodeURIComponent(name) +
					"&enabled=" + bEnabled +
					"&idx=" + idx +
					"&datatimeout=" + datatimeout +
					"&Mode1=" + Mode1 + "&Mode2=" + Mode2 + "&Mode3=" + Mode3 + "&Mode4=" + Mode4 + "&Mode5=" + Mode5 + "&Mode6=" + Mode6,
					async: false,
					dataType: 'json',
					success: function (data) {
						RefreshHardwareTable();
					},
					error: function () {
						ShowNotify($.t('Problem updating hardware!'), 2500, true);
					}
				});
			}
			else if (text.indexOf("Winddelen") >= 0) {
				var mill_id = $("#hardwarecontent #divwinddelen #combomillselect").val();
				var mill_name = $("#hardwarecontent #divwinddelen #combomillselect").find("option:selected").text()
				var nrofwinddelen = $("#hardwarecontent #divwinddelen #nrofwinddelen").val();
				var intRegex = /^\d+$/;
				if (!intRegex.test(nrofwinddelen)) {
					ShowNotify($.t('Please enter an Valid Number!'), 2500, true);
					return;
				}
				$.ajax({
					url: "json.htm?type=command&param=updatehardware&htype=" + hardwaretype +
					"&loglevel=" + logLevel +
					"&name=" + encodeURIComponent(name) +
					"&address=" + encodeURIComponent(mill_name) +
					"&port=" + encodeURIComponent(nrofwinddelen) +
					"&Mode1=" + encodeURIComponent(mill_id) +
					"&enabled=" + bEnabled +
					"&idx=" + idx +
					"&datatimeout=" + datatimeout +
					"&Mode2=" + Mode2 + "&Mode3=" + Mode3 + "&Mode4=" + Mode4 + "&Mode5=" + Mode5 + "&Mode6=" + Mode6,
					async: false,
					dataType: 'json',
					success: function (data) {
						RefreshHardwareTable();
					},
					error: function () {
						ShowNotify($.t('Problem updating hardware!'), 2500, true);
					}
				});
			}
			else if (text.indexOf("Enever") >= 0) {
				var access_token = $("#hardwarecontent #divenever #AccessToken").val();
				if (access_token == "") {
					ShowNotify($.t('Please enter an Access Token!'), 2500, true);
					return;
				}
				var providerAC = $("#hardwarecontent #divenever #providerAC").find("option:selected").val()
				if (providerAC == "") {
					ShowNotify($.t('Please enter a Electricity Provider!'), 2500, true);
					return;
				}
				var providerGas = $("#hardwarecontent #divenever #providerGas").find("option:selected").val()
				if (providerGas == "") {
					ShowNotify($.t('Please enter a Gas Provider!'), 2500, true);
					return;
				}
				var provider = providerAC + ";" + providerGas;
				$.ajax({
					url: "json.htm?type=command&param=updatehardware&htype=" + hardwaretype +
					"&loglevel=" + logLevel +
					"&name=" + encodeURIComponent(name) +
					"&username=" + encodeURIComponent(access_token) +
					"&extra=" + encodeURIComponent(provider) +
					"&enabled=" + bEnabled +
					"&idx=" + idx +
					"&datatimeout=" + datatimeout +
					"&Mode2=" + Mode2 + "&Mode3=" + Mode3 + "&Mode4=" + Mode4 + "&Mode5=" + Mode5 + "&Mode6=" + Mode6,
					async: false,
					dataType: 'json',
					success: function (data) {
						RefreshHardwareTable();
					},
					error: function () {
						ShowNotify($.t('Problem updating hardware!'), 2500, true);
					}
				});
			}
			else if (text.indexOf("Honeywell") >= 0) {
				var apiKey = $("#hardwarecontent #divhoneywell #hwApiKey").val();
				var apiSecret = $("#hardwarecontent #divhoneywell #hwApiSecret").val();
				var accessToken = $("#hardwarecontent #divhoneywell #hwAccessToken").val();
				var refreshToken = $("#hardwarecontent #divhoneywell #hwRefreshToken").val();
				var extra = btoa(apiKey) + "|" + btoa(apiSecret);

				$.ajax({
					url: "json.htm?type=command&param=updatehardware&htype=" + hardwaretype +
					"&loglevel=" + logLevel +
					"&name=" + encodeURIComponent(name) +
					"&username=" + encodeURIComponent(accessToken) +
					"&password=" + encodeURIComponent(refreshToken) +
					"&Mode1=" + Mode1 +
					"&enabled=" + bEnabled +
					"&idx=" + idx +
					"&extra=" + extra +
					"&datatimeout=" + datatimeout +
					"&Mode2=" + Mode2 + "&Mode3=" + Mode3 + "&Mode4=" + Mode4 + "&Mode5=" + Mode5 + "&Mode6=" + Mode6,
					async: false,
					dataType: 'json',
					success: function (data) {
						RefreshHardwareTable();
					},
					error: function () {
						ShowNotify($.t('Problem updating hardware!'), 2500, true);
					}
				});
			}
			else if (text.indexOf("Netatmo") >= 0) {
				var clientid = $("#hardwarecontent #divnetatmo #clientid").val();
				var clientsecret = $("#hardwarecontent #divnetatmo #clientsecret").val();
				var scope = $("#hardwarecontent #divnetatmo #scope").val();
				var refreshtoken = (typeof $scope.refreshToken == 'undefined' ? "" : $scope.refreshToken);
				var accesstoken = (typeof $scope.refreshToken == 'undefined' ? "" : $scope.refreshToken);

				if (clientid == "" || clientsecret == "") {
					alert("Please enter a valid client ID and secret for your app from the Netatmo website!");
					return;
				}
				if (scope  == "") {
					alert("Please enter one or more scopes, appropriate for the devices you own!");
					return;
				}

				$.ajax({
					url: "json.htm?type=command&param=updatehardware&htype=" + hardwaretype +
					"&loglevel=" + logLevel +
					"&name=" + encodeURIComponent(name) +
					"&username=" + encodeURIComponent(clientid) + ":" +  encodeURIComponent(clientsecret) +
					"&password=" + encodeURIComponent(scope) +
					"&enabled=" + bEnabled +
					"&idx=" + idx +
					"&extra=" + encodeURIComponent(refreshtoken) +
					"&datatimeout=" + datatimeout +
					"&Mode1=" + $scope.loginRequired + "&Mode2=" + Mode2 + "&Mode3=" + Mode3 + "&Mode4=" + Mode4 + "&Mode5=" + Mode5 + "&Mode6=" + Mode6,
					async: false,
					dataType: 'json',
					success: function (data) {
						$scope.refreshToken = "";
						EnableNetatmoLoginButton(Mode1);
						RefreshHardwareTable();
					},
					error: function () {
						$scope.refreshToken = "";	// Don't leave this lying around
						ShowNotify($.t('Problem updating hardware!'), 2500, true);
					}
				});

			}
			else if (text.indexOf("Logitech Media Server") >= 0) {
				var address = $("#hardwarecontent #divremote #tcpaddress").val();
				if (address == "") {
					ShowNotify($.t('Please enter an Address!'), 2500, true);
					return;
				}
				var port = $("#hardwarecontent #divremote #tcpport").val();
				if (port == "") {
					ShowNotify($.t('Please enter an Port!'), 2500, true);
					return;
				}
				var intRegex = /^\d+$/;
				if (!intRegex.test(port)) {
					ShowNotify($.t('Please enter an Valid Port!'), 2500, true);
					return;
				}
				var username = $("#hardwarecontent #divlogin #username").val();
				var password = $("#hardwarecontent #divlogin #password").val();

				$.ajax({
					url: "json.htm?type=command&param=updatehardware&htype=" + hardwaretype +
					"&loglevel=" + logLevel +
					"&address=" + address +
					"&port=" + port +
					"&username=" + encodeURIComponent(username) +
					"&password=" + encodeURIComponent(password) +
					"&name=" + encodeURIComponent(name) +
					"&enabled=" + bEnabled +
					"&idx=" + idx +
					"&datatimeout=" + datatimeout +
					"&Mode1=" + Mode1 + "&Mode2=" + Mode2 + "&Mode3=" + Mode3 + "&Mode4=" + Mode4 + "&Mode5=" + Mode5 + "&Mode6=" + Mode6,
					async: false,
					dataType: 'json',
					success: function (data) {
						RefreshHardwareTable();
					},
					error: function () {
						ShowNotify($.t('Problem updating hardware!'), 2500, true);
					}
				});
			}
			else if (text.indexOf("HEOS by DENON") >= 0) {
				var address = $("#hardwarecontent #divremote #tcpaddress").val();
				if (address == "") {
					ShowNotify($.t('Please enter an Address!'), 2500, true);
					return;
				}
				var port = $("#hardwarecontent #divremote #tcpport").val();
				if (port == "") {
					ShowNotify($.t('Please enter an Port!'), 2500, true);
					return;
				}
				var intRegex = /^\d+$/;
				if (!intRegex.test(port)) {
					ShowNotify($.t('Please enter an Valid Port!'), 2500, true);
					return;
				}
				var username = $("#hardwarecontent #divlogin #username").val();
				var password = $("#hardwarecontent #divlogin #password").val();

				$.ajax({
					url: "json.htm?type=command&param=updatehardware&htype=" + hardwaretype +
					"&loglevel=" + logLevel +
					"&address=" + address +
					"&port=" + port +
					"&username=" + encodeURIComponent(username) +
					"&password=" + encodeURIComponent(password) +
					"&name=" + encodeURIComponent(name) +
					"&enabled=" + bEnabled +
					"&idx=" + idx +
					"&datatimeout=" + datatimeout +
					"&Mode1=" + Mode1 + "&Mode2=" + Mode2 + "&Mode3=" + Mode3 + "&Mode4=" + Mode4 + "&Mode5=" + Mode5 + "&Mode6=" + Mode6,
					async: false,
					dataType: 'json',
					success: function (data) {
						RefreshHardwareTable();
					},
					error: function () {
						ShowNotify($.t('Problem updating hardware!'), 2500, true);
					}
				});
			}
			else if (text.indexOf("Evohome via Web") >= 0) {
				var username = $("#hardwarecontent #divlogin #username").val();
				var password = $("#hardwarecontent #divlogin #password").val();

				var Pollseconds = parseInt($("#hardwarecontent #divevohomeweb #updatefrequencyevohomeweb").val());
				if ( Pollseconds < 10 ) {
					Pollseconds = 60;
				}

				var UseFlags = 0;
				if ($("#hardwarecontent #divevohomeweb #showlocationevohomeweb").prop("checked"))
				{
					$("#hardwarecontent #divevohomeweb #disableautoevohomeweb").prop("checked", 1);
					UseFlags = UseFlags | 4;
				}

				if (!$("#hardwarecontent #divevohomeweb #disableautoevohomeweb").prop("checked")) // reverted value - default 0 is true
				{
					UseFlags = UseFlags | 1;
				}

				if ($("#hardwarecontent #divevohomeweb #showscheduleevohomeweb").prop("checked"))
				{
					UseFlags = UseFlags | 2;
				}

				var Precision = parseInt($("#hardwarecontent #divevohomeweb #comboevoprecision").val());
				UseFlags += Precision;

				var evo_installation = $("#hardwarecontent #divevohomeweb #comboevolocation").val()*4096;
				evo_installation = evo_installation + $("#hardwarecontent #divevohomeweb #comboevogateway").val()*256;
				evo_installation = evo_installation + $("#hardwarecontent #divevohomeweb #comboevotcs").val()*16;

				$.ajax({
					url: "json.htm?type=command&param=updatehardware&htype=" + hardwaretype +
					"&loglevel=" + logLevel +
					"&username=" + encodeURIComponent(username) +
					"&password=" + encodeURIComponent(password) +
					"&name=" + encodeURIComponent(name) +
					"&enabled=" + bEnabled +
					"&idx=" + idx +
					"&datatimeout=" + datatimeout +
					"&Mode1=" + Pollseconds +
					"&Mode2=" + UseFlags +
					"&Mode3=" + evo_installation,
					async: false,
					dataType: 'json',
					success: function (data) {
						RefreshHardwareTable();
					},
					error: function () {
						ShowNotify($.t('Problem updating hardware!'), 2500, true);
					}
				});
			} else if (text.indexOf("Rtl433 RTL-SDR receiver") >= 0) {
				$.ajax({
					url: "json.htm?type=command&param=updatehardware&htype=" + hardwaretype + "&name=" + encodeURIComponent(name) +
					"&loglevel=" + logLevel +
					"&enabled=" + bEnabled + "&datatimeout=" + datatimeout	+
					"&idx=" + idx +
					"&extra=" + encodeURIComponent($("#hardwarecontent #hardwareparamsrtl433 #rtl433cmdline").val()),
					async: false,
					dataType: 'json',
					success: function (data) {
						RefreshHardwareTable();
					},
					error: function () {
						ShowNotify($.t('Problem updating hardware!'), 2500, true);
					}
				});
			}
			else if (text.indexOf("AirconWithMe") >= 0)
			{
				var address = $("#hardwarecontent #divremote #tcpaddress").val();
				if (address == "") {
					ShowNotify($.t('Please enter an Address!'), 2500, true);
					return;
				}

				var username = $("#hardwarecontent #divlogin #username").val();
				var password = $("#hardwarecontent #divlogin #password").val();
				$.ajax({
					url: "json.htm?type=command&param=updatehardware&htype=" + hardwaretype +
					"&loglevel=" + logLevel +
					"&address=" + address +
					"&username=" + encodeURIComponent(username) +
					"&password=" + encodeURIComponent(password) +
					"&name=" + encodeURIComponent(name) +
					"&enabled=" + bEnabled +
					"&idx=" + idx +
					"&datatimeout=" + datatimeout,
					async: false,
					dataType: 'json',
					success: function (data) {
						RefreshHardwareTable();
					},
					error: function () {
						ShowNotify($.t('Problem updating hardware!'), 2500, true);
					}
				});
			}
			else if (text.indexOf("Shelly devices") >= 0) {
				var username = $("#hardwarecontent #divlogin #username").val();
				var password = $("#hardwarecontent #divlogin #password").val();
				var shellyClearPassword = $("#hardwarecontent #hardwareparamsshelly #shellyclearpassword").is(":checked");
				var Mode1 = parseInt($("#hardwarecontent #hardwareparamsshelly #shellypollinterval").val());
				if (!Mode1 || Mode1 < 1) Mode1 = 30;
				var coiotQuery = ShellyGetCoiotQuery(
					$("#hardwarecontent #hardwareparamsshelly #shellycoiotport").val(),
					$("#hardwarecontent #hardwareparamsshelly #shellycoiotaddress").val(),
					$("#hardwarecontent #hardwareparamsshelly #shellycoiotperiod").val(),
					$("#hardwarecontent #hardwareparamsshelly #shellycoiotpeerport").val());
				if (coiotQuery === null)
					return;
				$.ajax({
					url: "json.htm?type=command&param=updatehardware&htype=" + hardwaretype +
					"&loglevel=" + logLevel +
					"&name=" + encodeURIComponent(name) +
					"&username=" + encodeURIComponent(username) +
					"&password=" + encodeURIComponent(shellyClearPassword ? "" : password) +
					(shellyClearPassword ? "&clearpassword=true" : "") +
					"&enabled=" + bEnabled +
					"&idx=" + idx +
					"&datatimeout=" + datatimeout +
					"&Mode1=" + Mode1 + coiotQuery,
					async: false,
					dataType: 'json',
					success: function (data) {
						if (data.status == "ERR") {
							ShowNotify(($.t('Problem updating hardware!')) + (data.message ? " " + $("<span>").text(data.message).html() : ""), 2500, true);
							return;
						}
							RefreshHardwareTable();
					},
					error: function () {
						ShowNotify($.t('Problem updating hardware!'), 2500, true);
					}
				});
			}
			else if (text.indexOf("Matter") >= 0) {
				var address = $("#hardwarecontent #divremote #tcpaddress").val();
				if (address == "") {
					ShowNotify($.t('Please enter an Address!'), 2500, true);
					return;
				}
				var port = $("#hardwarecontent #divremote #tcpport").val();
				$.ajax({
					url: "json.htm?type=command&param=updatehardware&htype=" + hardwaretype +
					"&loglevel=" + logLevel +
					"&address=" + encodeURIComponent(address) +
					"&port=" + encodeURIComponent(port) +
					"&name=" + encodeURIComponent(name) +
					"&enabled=" + bEnabled +
					"&idx=" + idx +
					"&datatimeout=" + datatimeout,
					async: false,
					dataType: 'json',
					success: function (data) {
						RefreshHardwareTable();
					},
					error: function () {
						ShowNotify($.t('Problem updating hardware!'), 2500, true);
					}
				});
			}
		}

		AddHardware = function () {
			var hardwaretype = $("#hardwarecontent #hardwareparamstable #combotype option:selected").val();
			if (typeof hardwaretype == 'undefined') {
				ShowNotify($.t('Unknown device selected!'), 2500, true);
				return;
			}

			var bEnabled = $('#hardwarecontent #hardwareparamstable #enabled').is(":checked");
			var datatimeout = $('#hardwarecontent #hardwareparamstable #combodatatimeout').val();

			var logLevel = 0;
			if ($("#hardwarecontent #hardwareparamstable #loglevelInfo").prop("checked"))
				logLevel |= 1;
			if ($("#hardwarecontent #hardwareparamstable #loglevelStatus").prop("checked"))
				logLevel |= 2;
			if ($("#hardwarecontent #hardwareparamstable #loglevelError").prop("checked"))
				logLevel |= 4;

			var text = $("#hardwarecontent #hardwareparamstable #combotype option:selected").text();

			if($scope.calledFetch) {
				ActionDomoticzHW("add", hardwaretype, logLevel, datatimeout, bEnabled);
				return;
			}

			var name = $("#hardwarecontent #hardwareparamstable #hardwarename").val();
			if (name == "") {
				ShowNotify($.t('Please enter a Name!'), 2500, true);
				return false;
			}

			// Handle plugins 1st because all the text indexof logic below will have unpredictable impacts for plugins
			if (!$.isNumeric(hardwaretype)) {
				var selector = "#hardwarecontent #divpythonplugin #" + hardwaretype;
				var bIsOK = true;
				// Make sure that all required fields have values
				$(selector + " .text").each(function () {
					// Add always creates a new device, so a required field must be filled; there is no
					// stored value to "keep" (the data-haspwd exemption applies only on Update/edit).
					if ((typeof (this.attributes.required) != "undefined") && (this.value == "")) {
						$(selector + " #" + this.id).focus();
						ShowNotify($.t('Please enter value for required field'), 2500, true);
						bIsOK = false;
					}
					return bIsOK;
				});
				if (bIsOK) {
					var pluginSettings = CollectPluginSettings(selector);
					$.ajax({
						url: "json.htm?type=command&param=addhardware&htype=94" +
						"&loglevel=" + logLevel +
						"&name=" + encodeURIComponent(name) +
						"&username=" + encodeURIComponent(($(selector + " #Username").length == 0) ? "" : $(selector + " #Username").val()) +
						"&password=" + encodeURIComponent(($(selector + " #Password").length == 0) ? "" : $(selector + " #Password").val()) +
						"&address=" + encodeURIComponent(($(selector + " #Address").length == 0) ? "" : $(selector + " #Address").val()) +
						"&port=" + encodeURIComponent(($(selector + " #Port").length == 0) ? "" : $(selector + " #Port").val()) +
						"&serialport=" + encodeURIComponent(($(selector + " #SerialPort").length == 0) ? "" : $(selector + " #SerialPort").val()) +
						"&Mode1=" + encodeURIComponent(($(selector + " #Mode1").length == 0) ? "" : $(selector + " #Mode1").val()) +
						"&Mode2=" + encodeURIComponent(($(selector + " #Mode2").length == 0) ? "" : $(selector + " #Mode2").val()) +
						"&Mode3=" + encodeURIComponent(($(selector + " #Mode3").length == 0) ? "" : $(selector + " #Mode3").val()) +
						"&Mode4=" + encodeURIComponent(($(selector + " #Mode4").length == 0) ? "" : $(selector + " #Mode4").val()) +
						"&Mode5=" + encodeURIComponent(($(selector + " #Mode5").length == 0) ? "" : $(selector + " #Mode5").val()) +
						"&Mode6=" + encodeURIComponent(($(selector + " #Mode6").length == 0) ? "" : $(selector + " #Mode6").val()) +
						"&extra=" + encodeURIComponent(hardwaretype) +
						"&enabled=" + bEnabled +
						"&datatimeout=" + datatimeout +
						"&settings=" + encodeURIComponent(JSON.stringify(pluginSettings || {})),
						async: false,
						dataType: 'json',
						success: function (data) {
							ShowNotify($.t('Hardware created, devices can be found in the devices tab!'), 2500);
							RefreshHardwareTable();
						},
						error: function () {
							ShowNotify($.t('Problem adding hardware!'), 2500, true);
						}
					});
				}
				return;
			}
			if (text.indexOf("1-Wire") >= 0) {
				var owfspath = $("#hardwarecontent #div1wire #owfspath").val();
				var oneWireSensorPollPeriod = $("#hardwarecontent #div1wire #OneWireSensorPollPeriod").val();
				if (oneWireSensorPollPeriod == "") {
					ShowNotify($.t('Please enter a poll period for the sensors'), 2500, true);
					return;
				}
				var oneWireSwitchPollPeriod = $("#hardwarecontent #div1wire #OneWireSwitchPollPeriod").val();
				if (oneWireSwitchPollPeriod == "") {
					ShowNotify($.t('Please enter a poll period for the switches'), 2500, true);
					return;
				}
				var intRegex = /^\d+$/;
				if (!intRegex.test(oneWireSensorPollPeriod)) {
					ShowNotify($.t('Please enter a valid poll period for the sensors'), 2500, true);
					return;
				}

				if (!intRegex.test(oneWireSwitchPollPeriod)) {
					ShowNotify($.t('Please enter a valid poll period for the switches'), 2500, true);
					return;
				}

				$.ajax({
					url: "json.htm?type=command&param=addhardware&htype=" + hardwaretype + "&extra=" + encodeURIComponent(owfspath) +
					"&loglevel=" + logLevel +
					"&Mode1=" + oneWireSensorPollPeriod + "&Mode2=" + oneWireSwitchPollPeriod + "&name=" + encodeURIComponent(name) +
					"&enabled=" + bEnabled + "&datatimeout=" + datatimeout,
					async: false,
					dataType: 'json',
					success: function (data) {
						RefreshHardwareTable();
					},
					error: function () {
						ShowNotify($.t('Problem adding hardware!'), 2500, true);
					}
				});
			} else if (text.indexOf("Rtl433 RTL-SDR receiver") >= 0) {
				$.ajax({
					url: "json.htm?type=command&param=addhardware&htype=" + hardwaretype + "&name=" + encodeURIComponent(name) +
					"&loglevel=" + logLevel +
					"&enabled=" + bEnabled + "&datatimeout=" + datatimeout	+
					"&extra=" + encodeURIComponent($("#hardwarecontent #hardwareparamsrtl433 #rtl433cmdline").val()),
					async: false,
					dataType: 'json',
					success: function (data) {
						RefreshHardwareTable();
					},
					error: function () {
						ShowNotify($.t('Problem adding hardware!'), 2500, true);
					}
				});
			}
			else if (
				(text.indexOf("LAN") >= 0 &&
					text.indexOf("YouLess") == -1 &&
					text.indexOf("Denkovi") == -1 &&
					text.indexOf("ETH8020") == -1 &&
					text.indexOf("Sterbox") == -1 &&
					text.indexOf("Anna") == -1 &&
					text.indexOf("KMTronic") == -1 &&
					text.indexOf("MQTT") == -1 &&
					text.indexOf("Relay-Net") == -1 &&
					text.indexOf("Satel Integra") == -1 &&
					text.indexOf("eHouse") == -1 &&
					text.indexOf("Razberry") == -1 &&
					text.indexOf("MyHome OpenWebNet with LAN interface") == -1
				)
			) {
				var username = "";
				var password = "";
				var Mode1 = "";
				var Mode2 = "";
				var Mode3 = "";
				var address = $("#hardwarecontent #divremote #tcpaddress").val();
				if (address == "") {
					ShowNotify($.t('Please enter an Address!'), 2500, true);
					return;
				}
				var port = $("#hardwarecontent #divremote #tcpport").val();
				if (port == "") {
					ShowNotify($.t('Please enter an Port!'), 2500, true);
					return;
				}
				var intRegex = /^\d+$/;
				if (!intRegex.test(port)) {
					ShowNotify($.t('Please enter an Valid Port!'), 2500, true);
					return;
				}

				var extra = "";
				if (text.indexOf("Evohome") >= 0) {
					extra = $("#hardwarecontent #divevohometcp #controlleridevohometcp").val();
				}
				else if (text.indexOf("P1 Smart Meter") >= 0) {
					Mode2 = $("#hardwarecontent #divcrcp1 #disablecrcp1").prop("checked") ? 0 : 1;
					var ratelimitp1 = $("#hardwarecontent #hardwareparamsratelimitp1 #ratelimitp1").val();
					if (ratelimitp1 == "") {
						ratelimitp1 = "5";
					}
					Mode3 = ratelimitp1;
					var decryptionkey = $("#hardwarecontent #divkeyp1p1 #decryptionkey").val();
					if (decryptionkey.length % 2 != 0 ) {
						ShowNotify($.t("Invallid Descryption Key Length!"), 2500, true);
						return;
					}
					password = decryptionkey;
				}
				else if (text.indexOf("Teleinfo EDF") >= 0) {
					Mode2 = $("#hardwarecontent #divcrcp1 #disablecrcp1").prop("checked") ? 0 : 1;
					var ratelimitp1 = $("#hardwarecontent #hardwareparamsratelimitp1 #ratelimitp1").val();
					if (ratelimitp1 == "") {
						ratelimitp1 = "60";
					}
					Mode3 = ratelimitp1;
				}
				else if (text.indexOf("Intergas InComfort") >= 0) {
					username = $("#hardwarecontent #divlogin #username").val();
					password = $("#hardwarecontent #divlogin #password").val();
				}
				else if (text.indexOf("Enphase") >= 0) {
					Mode1 = $("#hardwarecontent #divenphase #pollinterval").val();
					Mode2 = 0;
					if ($("#hardwarecontent #divenphase #readinverters").prop("checked"))
						Mode2 = 1;
					Mode3 = 0;
					if ($("#hardwarecontent #divenphase #dontreadmeteredvalues").prop("checked"))
						Mode3 = 1;
					Mode4 = $("#hardwarecontent #divenphase #inverterdetails").val();
					username = $("#hardwarecontent #divlogin #username").val();
					password = $("#hardwarecontent #divlogin #password").val();
					extra = $("#hardwarecontent #divenphase #siteid").val();
				}
				else if (text.indexOf("Alfen") >= 0) {
					username = $("#hardwarecontent #divlogin #username").val();
					if (username == '') {
						username = 'admin';
					}
					password = $("#hardwarecontent #divlogin #password").val();
					if (password == '') {
						ShowNotify($.t('Please enter a Password!'), 2500, true);
						return;
					}
				}

				$.ajax({
					url: "json.htm?type=command&param=addhardware&htype=" + hardwaretype +
					"&loglevel=" + logLevel +
					"&address=" + address +
					"&port=" + port +
					"&name=" + encodeURIComponent(name) +
					"&enabled=" + bEnabled +
					"&username=" + encodeURIComponent(username) +
					"&password=" + encodeURIComponent(password) +
					"&datatimeout=" + datatimeout +
					"&Mode1=" + Mode1 +
					"&Mode2=" + Mode2 +
					"&Mode3=" + Mode3 +
					"&extra=" + extra,
					async: false,
					dataType: 'json',
					success: function (data) {
						if ((bEnabled)&&(text.indexOf("RFXCOM") >= 0)) {
							ShowNotify($.t('Please wait. Updating ....!'), 2500);
							setTimeout(hideAndRefreshHardwareTable, 3000)
						} else {
							RefreshHardwareTable();
						}
					},
					error: function () {
						ShowNotify($.t('Problem adding hardware!'), 2500, true);
					}
				});
			}
			else if (text.indexOf("Motherboard") >= 0) {
				var mbMode = $("#hardwarecontent #divmotherboardmode #combomotherboardmode").val();
				var mbExtended = $("#hardwarecontent #divlhmextendedsensors #combolhmextendedsensors").val();
				var address = "";
				var port = "";
				var username = "";
				var password = "";
				if (mbMode == "1") {
					address = $("#hardwarecontent #divremote #tcpaddress").val();
					if (address == "") {
						ShowNotify($.t('Please enter an Address!'), 2500, true);
						return;
					}
					port = $("#hardwarecontent #divremote #tcpport").val();
					if (port == "") {
						ShowNotify($.t('Please enter a Port!'), 2500, true);
						return;
					}
					username = $("#hardwarecontent #divlogin #username").val();
					password = $("#hardwarecontent #divlogin #password").val();
				}
				$.ajax({
					url: "json.htm?type=command&param=addhardware&htype=" + hardwaretype +
					"&loglevel=" + logLevel +
					"&address=" + encodeURIComponent(address) +
					"&port=" + encodeURIComponent(port) +
					"&username=" + encodeURIComponent(username) +
					"&password=" + encodeURIComponent(password) +
					"&name=" + encodeURIComponent(name) +
					"&enabled=" + bEnabled +
					"&datatimeout=" + datatimeout +
					"&Mode1=" + mbMode + "&Mode2=" + mbExtended,
					async: false,
					dataType: 'json',
					success: function (data) {
						RefreshHardwareTable();
					},
					error: function () {
						ShowNotify($.t('Problem adding hardware!'), 2500, true);
					}
				});
			}
			else if (
				(text.indexOf("Panasonic") >= 0) ||
				(text.indexOf("BleBox") >= 0) ||
				(text.indexOf("TE923") >= 0) ||
				(text.indexOf("Volcraft") >= 0) ||
				(text.indexOf("Dummy") >= 0) ||
				(text.indexOf("System Alive") >= 0) ||
				(text.indexOf("Kodi Media") >= 0) ||
				(text.indexOf("PiFace") >= 0) ||
				(text.indexOf("Evohome") >= 0 && text.indexOf("script") >= 0) ||
				(text.indexOf("Tellstick") >= 0) ||
				(text.indexOf("YeeLight") >= 0) ||
				(text.indexOf("Arilux AL-LC0x") >= 0) ||
				(text.indexOf("Open-Meteo") >= 0)
			) {
				$.ajax({
					url: "json.htm?type=command&param=addhardware&htype=" + hardwaretype +
					"&loglevel=" + logLevel +
					"&name=" + encodeURIComponent(name) + "&enabled=" + bEnabled + "&datatimeout=" + datatimeout,
					async: false,
					dataType: 'json',
					success: function (data) {
						RefreshHardwareTable();
					},
					error: function () {
						ShowNotify($.t('Problem adding hardware!'), 2500, true);
					}
				});
			}
			else if ((text.indexOf("GPIO") >= 0) && (text.indexOf("sysfs GPIO") == -1)) {
				var gpiodebounce = $("#hardwarecontent #hardwareparamsgpio #gpiodebounce").val();
				var gpioperiod = $("#hardwarecontent #hardwareparamsgpio #gpioperiod").val();
				var gpiopollinterval = $("#hardwarecontent #hardwareparamsgpio #gpiopollinterval").val();
				if (gpiodebounce == "") {
					gpiodebounce = "50";
				}
				if (gpioperiod == "") {
					gpioperiod = "50";
				}
				if (gpiopollinterval == "") {
					gpiopollinterval = "0";
				}
				Mode1 = gpiodebounce;
				Mode2 = gpioperiod;
				Mode3 = gpiopollinterval;
				$.ajax({
					url: "json.htm?type=command&param=addhardware&htype=" + hardwaretype +
					"&loglevel=" + logLevel +
					"&name=" + encodeURIComponent(name) +
					"&enabled=" + bEnabled +
					"&datatimeout=" + datatimeout +
					"&Mode1=" + Mode1 + "&Mode2=" + Mode2 + "&Mode3=" + Mode3,
					async: false,
					dataType: 'json',
					success: function (data) {
						RefreshHardwareTable();
					},
					error: function () {
						ShowNotify($.t('Problem adding hardware!'), 2500, true);
					}
				});
			}
			else if (text.indexOf("sysfs GPIO") >= 0) {
				Mode1 = $('#hardwarecontent #hardwareparamssysfsgpio #sysfsautoconfigure').prop("checked") ? 1 : 0;
				Mode2 = $('#hardwarecontent #hardwareparamssysfsgpio #sysfsdebounce').val();
				$.ajax({
					url: "json.htm?type=command&param=addhardware&htype=" + hardwaretype +
					"&loglevel=" + logLevel +
					"&name=" + encodeURIComponent(name) +
					"&enabled=" + bEnabled +
					"&datatimeout=" + datatimeout +
					"&Mode1=" + Mode1 +
					"&Mode2=" + Mode2,
					async: false,
					dataType: 'json',
					success: function (data) {
					RefreshHardwareTable();
					},
					error: function () {
						ShowNotify($.t('Problem adding hardware!'), 2500, true);
					}
				});
			}
			else if (text.indexOf("I2C ") >= 0 ) {
				hardwaretype = $("#hardwareparamsi2clocal #comboi2clocal").find('option:selected').val();
				var i2cpath = $("#hardwareparamsi2clocal #i2cpath").val();
				var i2caddress = "";

				var text1 = $("#hardwareparamsi2clocal #comboi2clocal").find('option:selected').text();
				if (text1.indexOf("I2C sensor PIO 8bit expander PCF8574") >= 0) {
					var i2caddress = $("#hardwareparami2caddress #i2caddress").val();
					var i2cinvert = $("#hardwareparami2cinvert #i2cinvert").prop("checked") ? 1 : 0;

				}
				else if (text1.indexOf("I2C sensor GPIO 16bit expander MCP23017") >= 0) {
					var i2caddress = $("#hardwareparami2caddress #i2caddress").val();
					var i2cinvert = $("#hardwareparami2cinvert #i2cinvert").prop("checked") ? 1 : 0;
				}

				$.ajax({
					url: "json.htm?type=command&param=addhardware&htype=" + hardwaretype + "&name=" + encodeURIComponent(name) + "&enabled=" + bEnabled + "&datatimeout=" + datatimeout +
					"&loglevel=" + logLevel +
					"&address=" + encodeURIComponent(i2caddress) +
					"&port=" + encodeURIComponent(i2cpath) +
					"&Mode1=" + encodeURIComponent(i2cinvert),
					async: false,
					dataType: 'json',
					success: function (data) {
						RefreshHardwareTable();
					},
					error: function () {
						ShowNotify($.t('Problem adding I2C hardware!'), 2500, true);
					}
				});
			}
			else if (text.indexOf("USB") >= 0 || text == "Teleinfo EDF") {
				var Mode1 = "0";
				var extra = "";
				var password = "";
				var serialport = $("#hardwarecontent #divserial #comboserialport option:selected").text();
				if (typeof serialport == 'undefined') {
					ShowNotify($.t('No serial port selected!'), 2500, true);
					return;
				}

				if (text.indexOf("Evohome") >= 0) {
					var baudrate = $("#hardwarecontent #divevohome #combobaudrateevohome option:selected").val();
					extra = $("#hardwarecontent #divevohome #controllerid").val();

					if (typeof baudrate == 'undefined') {
						ShowNotify($.t('No baud rate selected!'), 2500, true);
						return;
					}

					Mode1 = baudrate;
				}

				if (text.indexOf("MySensors") >= 0) {
					var baudrate = $("#hardwarecontent #divbaudratemysensors #combobaudrate option:selected").val();

					if (typeof baudrate == 'undefined') {
						ShowNotify($.t('No baud rate selected!'), 2500, true);
						return;
					}

					Mode1 = baudrate;
				}

				if (text.indexOf("P1 Smart Meter") >= 0) {
					var baudrate = $("#hardwarecontent #divbaudratep1 #combobaudratep1 option:selected").val();

					if (typeof baudrate == 'undefined') {
						ShowNotify($.t('No baud rate selected!'), 2500, true);
						return;
					}

					Mode1 = baudrate;
					Mode2 = $("#hardwarecontent #divcrcp1 #disablecrcp1").prop("checked") ? 0 : 1;
					var ratelimitp1 = $("#hardwarecontent #hardwareparamsratelimitp1 #ratelimitp1").val();
					if (ratelimitp1 == "") {
						ratelimitp1 = "5";
					}
					Mode3 = ratelimitp1;
					var decryptionkey = $("#hardwarecontent #divkeyp1p1 #decryptionkey").val();
					if (decryptionkey.length % 2 != 0 ) {
						ShowNotify($.t("Invallid Descryption Key Length!"), 2500, true);
						return;
					}
					password = decryptionkey;
				}
				if (text.indexOf("Teleinfo EDF") >= 0) {
					var baudrate = $("#hardwarecontent #divbaudrateteleinfo #combobaudrateteleinfo option:selected").val();

					if (typeof baudrate == 'undefined') {
						ShowNotify($.t('No baud rate selected!'), 2500, true);
						return;
					}

					Mode1 = baudrate;
					Mode2 = $("#hardwarecontent #divcrcp1 #disablecrcp1").prop("checked") ? 0 : 1;
					var ratelimitp1 = $("#hardwarecontent #hardwareparamsratelimitp1 #ratelimitp1").val();
					if (ratelimitp1 == "") {
						ratelimitp1 = "60";
					}
					Mode3 = ratelimitp1;
				}

				if (text.indexOf("USBtin") >= 0) {
					//Mode1 = $("#hardwarecontent #divusbtin #combotypecanusbtin option:selected").val();
					var ActivateMultiblocV8 = $("#hardwarecontent #divusbtin #activateMultiblocV8").prop("checked") ? 1 : 0;
					var ActivateCanFree = $("#hardwarecontent #divusbtin #activateCanFree").prop("checked") ? 1 : 0;
					var DebugActiv = $("#hardwarecontent #divusbtin #combodebugusbtin option:selected").val();
					Mode1 = (ActivateCanFree&0x01);
					Mode1 <<= 1;
					Mode1 += (ActivateMultiblocV8&0x01);
					Mode2 = DebugActiv;
				}

				if (text.indexOf("Denkovi") >= 0) {
					Mode1 = $("#hardwarecontent #divmodeldenkoviusbdevices #combomodeldenkoviusbdevices option:selected").val();
				}

				if (text.indexOf("EnOcean") >= 0 && text.indexOf("(ESP3)") >= 0) {
					Mode1 = $("#hardwarecontent #divenocean #usebaseid").prop("checked") ? 1 : 0;
				}

				$.ajax({
					url: "json.htm?type=command&param=addhardware&htype=" + hardwaretype +
					"&loglevel=" + logLevel +
					"&port=" + encodeURIComponent(serialport) +
					"&extra=" + extra +
					"&name=" + encodeURIComponent(name) +
					"&enabled=" + bEnabled +
					"&datatimeout=" + datatimeout +
					"&password=" + encodeURIComponent(password) +
					"&Mode1=" + Mode1,
					async: false,
					dataType: 'json',
					success: function (data) {
						if ((bEnabled)&&(text.indexOf("RFXCOM") >= 0)) {
							ShowNotify($.t('Please wait. Updating ....!'), 2500);
							setTimeout(hideAndRefreshHardwareTable, 3000)
						} else {
							RefreshHardwareTable();
						}
					},
					error: function () {
						ShowNotify($.t('Problem adding hardware!'), 2500, true);
					}
				});
			}
			else if (
				(text.indexOf("LAN") >= 0 &&
					text.indexOf("YouLess") == -1 &&
					text.indexOf("Denkovi") == -1 &&
					text.indexOf("ETH8020") == -1 &&
					text.indexOf("Sterbox") == -1 &&
					text.indexOf("Anna") == -1 &&
					text.indexOf("KMTronic") == -1 &&
					text.indexOf("MQTT") == -1 &&
					text.indexOf("Relay-Net") == -1 &&
					text.indexOf("Satel Integra") == -1 &&
					text.indexOf("eHouse") == -1 &&
					text.indexOf("Razberry") == -1 &&
					text.indexOf("MyHome OpenWebNet with LAN interface") == -1
				)
			) {
				var address = $("#hardwarecontent #divremote #tcpaddress").val();
				if (address == "") {
					ShowNotify($.t('Please enter an Address!'), 2500, true);
					return;
				}
				var port = $("#hardwarecontent #divremote #tcpport").val();
				if (port == "") {
					ShowNotify($.t('Please enter an Port!'), 2500, true);
					return;
				}
				var intRegex = /^\d+$/;
				if (!intRegex.test(port)) {
					ShowNotify($.t('Please enter an Valid Port!'), 2500, true);
					return;
				}
				var extra = "";
				if (text.indexOf("Evohome") >= 0) {
					extra = $("#hardwarecontent #divevohometcp #controlleridevohometcp").val();
				}
				$.ajax({
					url: "json.htm?type=command&param=addhardware&htype=" + hardwaretype +
					"&loglevel=" + logLevel +
					"&address=" + address +
					"&port=" + port +
					"&name=" + encodeURIComponent(name) +
					"&enabled=" + bEnabled + "&datatimeout=" + datatimeout + "&extra=" + extra,
					async: false,
					dataType: 'json',
					success: function (data) {
						RefreshHardwareTable();
					},
					error: function () {
						ShowNotify($.t('Problem adding hardware!'), 2500, true);
					}
				});
			}
			else if (
				(text.indexOf("LAN") >= 0 && ((text.indexOf("YouLess") >= 0) || (text.indexOf("Denkovi") >= 0)))
				|| (text.indexOf("Relay-Net") >= 0)
				|| (text.indexOf("Satel Integra") >= 0)
				|| (text.indexOf("eHouse") >= 0)
				|| (text.indexOf("Harmony") >= 0)
				|| (text.indexOf("Xiaomi Gateway") >= 0)
				|| (text.indexOf("MyHome OpenWebNet with LAN interface") >= 0)
			) {
				Mode1 = 0;
				Mode2 = 0;
				Mode3 = 0;
				Mode4 = 0;
				Mode5 = 0;

				var address = $("#hardwarecontent #divremote #tcpaddress").val();
				if (address == "") {
					ShowNotify($.t('Please enter an Address!'), 2500, true);
					return;
				}
				var port = $("#hardwarecontent #divremote #tcpport").val();
				if (port == "") {
					ShowNotify($.t('Please enter an Port!'), 2500, true);
					return;
				}
				var intRegex = /^\d+$/;
				if (!intRegex.test(port)) {
					ShowNotify($.t('Please enter an Valid Port!'), 2500, true);
					return;
				}
				if (text.indexOf("Satel Integra") >= 0) {
					var pollinterval = $("#hardwarecontent #hardwareparamspollinterval #pollinterval").val();
					if (pollinterval == "") {
						ShowNotify($.t('Please enter poll interval!'), 2500, true);
						return;
					}
					Mode1 = pollinterval;
				}
				else if (text.indexOf("Denkovi") >= 0) {
					var pollinterval = $("#hardwarecontent #hardwareparamspollinterval #pollinterval").val();
					if (pollinterval == "") {
						ShowNotify($.t('Please enter poll interval!'), 2500, true);
						return;
					}
					Mode1 = pollinterval;
					if (text.indexOf("Modules with LAN (HTTP)") >= 0)
						Mode2 = $("#hardwarecontent #divmodeldenkovidevices #combomodeldenkovidevices option:selected").val();
					else if (text.indexOf("Modules with LAN (TCP)") >= 0) {
						Mode2 = $("#hardwarecontent #divmodeldenkovitcpdevices #combomodeldenkovitcpdevices option:selected").val();
						Mode3 = $("#hardwarecontent #divmodeldenkovitcpdevices #denkovislaveid").val();
						if(Mode2 == "1"){
							var intRegex = /^\d+$/;
							if (isNaN(Mode3) || Number(Mode3) < 1 || Number(Mode3) > 247) {
								ShowNotify($.t('Invalid Slave ID! Enter value from 1 to 247!'), 2500, true);
								return;
							}
						} else
							Mode3 = "0";
					}
				}
				else if (text.indexOf("eHouse") >= 0) {
					var pollinterval = $("#hardwarecontent #hardwareparamspollinterval #pollinterval").val();
					Mode2 = $('#hardwarecontent #hardwareparamsehouse #ehouseautodiscovery').prop("checked") ? 1 : 0;
					Mode3 = $('#hardwarecontent #hardwareparamsehouse #ehouseaddalarmin').prop("checked") ? 1 : 0;
					Mode4 = $('#hardwarecontent #hardwareparamsehouse #ehouseprodiscovery').prop("checked") ? 1 : 0;
					Mode5 = $('#hardwarecontent #hardwareparamsehouse #ehouseopts').val();
					Mode6 = $('#hardwarecontent #hardwareparamsehouse #ehouseopts2').val();
					if (pollinterval == "") {
						ShowNotify($.t('Please enter poll interval!'), 2500, true);
						return;
						}
					Mode1 = pollinterval;
				}
				else if (text.indexOf("Relay-Net") >= 0) {
					Mode1 = $('#hardwarecontent #hardwareparamsrelaynet #relaynetpollinputs').prop("checked") ? 1 : 0;
					Mode2 = $('#hardwarecontent #hardwareparamsrelaynet #relaynetpollrelays').prop("checked") ? 1 : 0;
					var pollinterval = $("#hardwarecontent #hardwareparamsrelaynet #relaynetpollinterval").val();
					var inputcount = $("#hardwarecontent #hardwareparamsrelaynet #relaynetinputcount").val();
					var relaycount = $("#hardwarecontent #hardwareparamsrelaynet #relaynetrelaycount").val();

					if (pollinterval == "") {
						ShowNotify($.t('Please enter poll interval!'), 2500, true);
						return;
					}

					if (inputcount == "") {
						ShowNotify($.t('Please enter input count!'), 2500, true);
						return;
					}

					if (relaycount == "") {
						ShowNotify($.t('Please enter relay count!'), 2500, true);
						return;
					}

					Mode3 = pollinterval;
					Mode4 = inputcount;
					Mode5 = relaycount;
				}
				var password = $("#hardwarecontent #divlogin #password").val();
				if (text.indexOf("eHouse") >= 0) {
					if (password == "") {
						ShowNotify($.t('Please enter ASCII password - 6 characters'), 2500, true);
					}
				}
				else if (text.indexOf("MyHome OpenWebNet with LAN interface") >= 0) {
					if (password != "") {
						if ((password.length < 5) || (password.length > 16)) {
							ShowNotify($.t('Please enter a password between 5 and 16 characters!'), 2500, true);
							return;
						}
					}
					var ratelimitp1 = $("#hardwarecontent #hardwareparamsratelimitp1 #ratelimitp1").val();
					if ((ratelimitp1 == "") || (isNaN(ratelimitp1))) {
						ShowNotify($.t('Please enter rate limit!'), 2500, true);
						return;
					}
					Mode1 = ratelimitp1;

					var ensynchro = $("#hardwarecontent #hardwareparamsensynchro #ensynchro").val();
					if ((ensynchro == "") || (isNaN(ensynchro))) {
						ShowNotify($.t('Please enter time sinchronization!'), 2500, true);
						return;
					}
					Mode2 = ensynchro;
					Mode3 = $("#hardwarecontent #ownsetpointmethod").val();
				}
				$.ajax({
					url: "json.htm?type=command&param=addhardware&htype=" + hardwaretype +
					"&loglevel=" + logLevel +
					"&address=" + address +
					"&port=" + port +
					"&name=" + encodeURIComponent(name) +
					"&password=" + encodeURIComponent(password) +
					"&enabled=" + bEnabled + "&datatimeout=" +
					datatimeout +
					"&Mode1=" + Mode1 + "&Mode2=" + Mode2 + "&Mode3=" + Mode3 + "&Mode4=" + Mode4 + "&Mode5=" + Mode5,
					async: false,
					dataType: 'json',
					success: function (data) {
						RefreshHardwareTable();
					},
					error: function () {
						ShowNotify($.t('Problem adding hardware!'), 2500, true);
					}
				});
			}
			else if (text.indexOf("Philips Hue") >= 0) {
				var address = $("#hardwarecontent #divremote #tcpaddress").val();
				if (address == "") {
					ShowNotify($.t('Please enter an Address!'), 2500, true);
					return;
				}
				var port = 443;
				var username = $("#hardwarecontent #hardwareparamsphilipshue #username").val();

				if (username == "") {
					ShowNotify($.t('Please enter a username!'), 2500, true);
					return;
				}
				var pollinterval = $("#hardwarecontent #hardwareparamsphilipshue #pollinterval").val();
				if (pollinterval == "") {
					ShowNotify($.t('Please enter poll interval!'), 2500, true);
					return;
				}
				Mode1 = pollinterval;
				$.ajax({
					url: "json.htm?type=command&param=addhardware&htype=" + hardwaretype +
					"&loglevel=" + logLevel +
					"&address=" + address +
					"&port=" + port +
					"&username=" + encodeURIComponent(username) +
					"&name=" + encodeURIComponent(name) + "&enabled=" + bEnabled + "&datatimeout=" + datatimeout +
					"&Mode1=" + Mode1,
					async: false,
					dataType: 'json',
					success: function (data) {
						RefreshHardwareTable();
					},
					error: function () {
						ShowNotify($.t('Problem adding hardware!'), 2500, true);
					}
				});
			}
			else if (
				(text.indexOf("Domoticz") >= 0) ||
				(text.indexOf("Eco Devices") >= 0) ||
				(text.indexOf("ETH8020") >= 0) ||
				(text.indexOf("Sterbox") >= 0) ||
				(text.indexOf("Anna") >= 0) ||
				(text.indexOf("KMTronic") >= 0) ||
				(text.indexOf("MySensors Gateway with MQTT") >= 0) ||
				(text.indexOf("Logitech Media Server") >= 0) ||
				(text.indexOf("HEOS by DENON") >= 0) ||
				(text.indexOf("Razberry") >= 0)
			) {
				var address = $("#hardwarecontent #divremote #tcpaddress").val();
				if (address == "") {
					ShowNotify($.t('Please enter an Address!'), 2500, true);
					return;
				}
				var port = $("#hardwarecontent #divremote #tcpport").val();
				if (port == "") {
					ShowNotify($.t('Please enter an Port!'), 2500, true);
					return;
				}
				var intRegex = /^\d+$/;
				if (!intRegex.test(port)) {
					ShowNotify($.t('Please enter an Valid Port!'), 2500, true);
					return;
				}
				var username = $("#hardwarecontent #divlogin #username").val();
				var password = $("#hardwarecontent #divlogin #password").val();
				var extra = "";
				var Mode1 = "";
				var Mode2 = "";
				var Mode3 = "";
				if (text.indexOf("MySensors Gateway with MQTT") >= 0) {
					extra = $("#hardwarecontent #divmysensorsmqtt #filename").val();
					Mode1 = $("#hardwarecontent #divmysensorsmqtt #combotopicselect").val();
					Mode2 = $("#hardwarecontent #divmysensorsmqtt #combotlsversion").val();
					Mode3 = $("#hardwarecontent #divmysensorsmqtt #combopreventloop").val();
					if ($("#hardwarecontent #divmysensorsmqtt #filename").val().indexOf("#") >= 0) {
						ShowNotify($.t('CA Filename cannot contain a "#" symbol!'), 2500, true);
						return;
					}
					if ($("#hardwarecontent #divmysensorsmqtt #mqtttopicin").val().indexOf("#") >= 0) {
						ShowNotify($.t('Publish Prefix cannot contain a "#" symbol!'), 2500, true);
						return;
					}
					if ($("#hardwarecontent #divmysensorsmqtt #mqtttopicout").val().indexOf("#") >= 0) {
						ShowNotify($.t('Subscribe Prefix cannot contain a "#" symbol!'), 2500, true);
						return;
					}
					if ((Mode1 == 2) && (($("#hardwarecontent #divmysensorsmqtt #mqtttopicin").val() == "") || ($("#hardwarecontent #divmysensorsmqtt #mqtttopicout").val() == ""))) {
						ShowNotify($.t('Please enter Topic Prefixes!'), 2500, true);
						return;
					}
					if (Mode1 == 2) {
						if (($("#hardwarecontent #divmysensorsmqtt #mqtttopicin").val() == "") ||
						    ($("#hardwarecontent #divmysensorsmqtt #mqtttopicout").val() == "")
						) {
							ShowNotify($.t('Please enter Topic Prefixes!'), 2500, true);
							return;
						}
						extra += "#";
						extra += $("#hardwarecontent #divmysensorsmqtt #mqtttopicin").val();
						extra += "#";
						extra += $("#hardwarecontent #divmysensorsmqtt #mqtttopicout").val();
					}
					extra = encodeURIComponent(extra);
				}
				else if (text.indexOf("Eco Devices") >= 0) {
					Mode1 = $("#hardwarecontent #divmodelecodevices #combomodelecodevices option:selected").val();
					var ratelimitp1 = $("#hardwarecontent #hardwareparamsratelimitp1 #ratelimitp1").val();
					if (ratelimitp1 == "") {
						ratelimitp1 = "60";
					}
					Mode2 = ratelimitp1;
				}
				$.ajax({
					url: "json.htm?type=command&param=addhardware&htype=" + hardwaretype +
						"&loglevel=" + logLevel +
						"&address=" + address + "&port=" + port +
						"&username=" + encodeURIComponent(username) + "&password=" + encodeURIComponent(password) +
						"&name=" + encodeURIComponent(name) +
						"&enabled=" + bEnabled +
						"&datatimeout=" + datatimeout +
						"&extra=" + encodeURIComponent(extra) +
						"&Mode1=" + Mode1 + "&Mode2=" + Mode2 + "&Mode3=" + Mode3,
					async: false,
					dataType: 'json',
					success: function (data) {
						RefreshHardwareTable();
					},
					error: function () {
						ShowNotify($.t('Problem adding hardware!'), 2500, true);
					}
				});
			}
			else if (
					(text.indexOf("Underground") >= 0) ||
					(text.indexOf("DarkSky") >= 0) ||
					(text.indexOf("AccuWeather") >= 0) ||
					(text.indexOf("Visual Crossing") >= 0)
					) {
				var apikey = $("#hardwarecontent #divunderground #apikey").val();
				if (apikey == "") {
					ShowNotify($.t('Please enter an API Key!'), 2500, true);
					return;
				}
				var location = $("#hardwarecontent #divunderground #location").val();
				if (location == "") {
					ShowNotify($.t('Please enter an Location!'), 2500, true);
					return;
				}
				$.ajax({
					url: "json.htm?type=command&param=addhardware&htype=" + hardwaretype +
					"&loglevel=" + logLevel +
					"&username=" + encodeURIComponent(apikey) + "&password=" + encodeURIComponent(location) +
					"&name=" + encodeURIComponent(name) + "&enabled=" + bEnabled + "&datatimeout=" + datatimeout,
					async: false,
					dataType: 'json',
					success: function (data) {
						RefreshHardwareTable();
					},
					error: function () {
						ShowNotify($.t('Problem adding hardware!'), 2500, true);
					}
				});
			}
			else if(text.indexOf("Meteorologisk") >= 0){
				var location = $("#hardwarecontent #divmeteorologisk #location").val();
				if (location == "") {
					ShowNotify($.t('Please enter an Location specifying Latitude, Longitude (or 0 to use Domoticz home location)!'), 2500, true);
					return;
				}
				$.ajax({
					url: "json.htm?type=command&param=addhardware&htype=" + hardwaretype +
					"&loglevel=" + logLevel +
					"&password=" + encodeURIComponent(location) +
					"&name=" + encodeURIComponent(name) + "&enabled=" + bEnabled + "&datatimeout=" + datatimeout,
					async: false,
					dataType: 'json',
					success: function (data) {
						RefreshHardwareTable();
					},
					error: function () {
						ShowNotify($.t('Problem adding hardware!'), 2500, true);
					}
				});
			}
			else if (text.indexOf("Open Weather Map") >= 0) {
				var apikey = $("#hardwarecontent #divopenweathermap #apikey").val();
				if (apikey == "") {
					ShowNotify($.t('Please enter an API Key!'), 2500, true);
					return;
				}
				var location = $("#hardwarecontent #divopenweathermap #location").val();
				if (location == "") {
					ShowNotify($.t('Please enter an Location (or 0 to use Domoticz own location)!'), 2500, true);
					return;
				}
				var adddayforecast = $("#hardwarecontent #divopenweathermap #adddayforecast").prop("checked") ? 1 : 0;
				var addhourforecast = $("#hardwarecontent #divopenweathermap #addhourforecast").prop("checked") ? 1 : 0;
				var adddescdev = $("#hardwarecontent #divopenweathermap #adddescdev").prop("checked") ? 1 : 0;
				var useowmforecast = $("#hardwarecontent #divopenweathermap #useowmforecast").prop("checked") ? 1 : 0;
				var apiversion = $("#hardwarecontent #divopenweathermap #comboapiversion").val();
				$.ajax({
					url: "json.htm?type=command&param=addhardware&htype=" + hardwaretype +
					"&loglevel=" + logLevel +
					"&username=" + encodeURIComponent(apikey) + "&password=" + encodeURIComponent(location) +
					"&name=" + encodeURIComponent(name) + "&enabled=" + bEnabled + "&datatimeout=" + datatimeout +
					"&Mode1=" + adddayforecast + "&Mode2=" + addhourforecast +
					"&Mode3=" + adddescdev + "&Mode4=" + useowmforecast +
					"&Mode5=" + apiversion,
					async: false,
					dataType: 'json',
					success: function (data) {
						RefreshHardwareTable();
					},
					error: function () {
						ShowNotify($.t('Problem adding hardware!'), 2500, true);
					}
				});
			}
			else if (text.indexOf("Buienradar") >= 0) {
				var timeframe = $("#hardwarecontent #divbuienradar #timeframe").val();
				if (timeframe == 0) {
					timeframe = 30;
				}
				var threshold = $("#hardwarecontent #divbuienradar #threshold").val();
				if (threshold == 0) {
					threshold = 25;
				}
				var location = $("#hardwarecontent #divbuienradar #location").val();
				$.ajax({
					url: "json.htm?type=command&param=addhardware&htype=" + hardwaretype +
					"&loglevel=" + logLevel +
					"&username=" + encodeURIComponent(apikey) + "&password=" + encodeURIComponent(location) +
					"&name=" + encodeURIComponent(name) + "&enabled=" + bEnabled + "&datatimeout=" + datatimeout +
					"&Mode1=" + timeframe + "&Mode2=" + threshold,
					async: false,
					dataType: 'json',
					success: function (data) {
						RefreshHardwareTable();
					},
					error: function () {
						ShowNotify($.t('Problem adding hardware!'), 2500, true);
					}
				});
			}
			else if ((text.indexOf("HTTP/HTTPS") >= 0)) {
				var url = $("#hardwarecontent #divhttppoller #url").val();
				if (url == "") {
					ShowNotify($.t('Please enter an url!'), 2500, true);
					return;
				}
				var script = $("#hardwarecontent #divhttppoller #script").val();
				if (script == "") {
					ShowNotify($.t('Please enter a script!'), 2500, true);
					return;
				}
				var refresh = $("#hardwarecontent #divhttppoller #refresh").val();
				if (refresh == "") {
					ShowNotify($.t('Please enter a refresh rate!'), 2500, true);
					return;
				}
				var username = $("#hardwarecontent #divlogin #username").val();
				var password = $("#hardwarecontent #divlogin #password").val();
				var method = $("#hardwarecontent #divhttppoller #combomethod option:selected").val();
				if (typeof method == 'undefined') {
					ShowNotify($.t('No HTTP method selected!'), 2500, true);
					return;
				}
				var contenttype = $("#hardwarecontent #divhttppoller #contenttype").val();
				var headers = $("#hardwarecontent #divhttppoller #headers").val();
				var postdata = $("#hardwarecontent #divhttppoller #postdata").val();

				var extra = btoa(script) + "|" + btoa(method) + "|" + btoa(contenttype) + "|" + btoa(headers);
				if (method == "1") {
					extra = extra + "|" + btoa(postdata);
				}
				$.ajax({
					url: "json.htm?type=command&param=addhardware&htype=" + hardwaretype +
					"&loglevel=" + logLevel +
					"&port=" + refresh +
					"&username=" + encodeURIComponent(username) + "&password=" + encodeURIComponent(password) +
					"&name=" + encodeURIComponent(name) + "&address=" + encodeURIComponent(url) + "&extra=" + extra + "&enabled=" + bEnabled + "&datatimeout=" + datatimeout,
					async: false,
					dataType: 'json',
					success: function (data) {
						RefreshHardwareTable();
					},
					error: function () {
						ShowNotify($.t('Problem adding hardware!'), 2500, true);
					}
				});
			}
			else if (text.indexOf("SBFSpot") >= 0) {
				var configlocation = $("#hardwarecontent #divlocation #location").val();
				if (configlocation == "") {
					ShowNotify($.t('Please enter an Location!'), 2500, true);
					return;
				}
				$.ajax({
					url: "json.htm?type=command&param=addhardware&htype=" + hardwaretype +
					"&loglevel=" + logLevel +
					"&username=" + encodeURIComponent(configlocation) +
					"&name=" + encodeURIComponent(name) +
					"&enabled=" + bEnabled +
					"&datatimeout=" + datatimeout,
					async: false,
					dataType: 'json',
					success: function (data) {
						RefreshHardwareTable();
					},
					error: function () {
						ShowNotify($.t('Problem updating hardware!'), 2500, true);
					}
				});
			}
			else if (text.indexOf("Winddelen") >= 0) {
				var mill_id = $("#hardwarecontent #divwinddelen #combomillselect").val();
				var mill_name = $("#hardwarecontent #divwinddelen #combomillselect").find("option:selected").text()
				var nrofwinddelen = $("#hardwarecontent #divwinddelen #nrofwinddelen").val();
				var intRegex = /^\d+$/;
				if (!intRegex.test(nrofwinddelen)) {
					ShowNotify($.t('Please enter an Valid Number!'), 2500, true);
					return;
				}
				$.ajax({
					url: "json.htm?type=command&param=addhardware&htype=" + hardwaretype +
					"&loglevel=" + logLevel +
					"&name=" + encodeURIComponent(name) +
					"&address=" + encodeURIComponent(mill_name) +
					"&port=" + encodeURIComponent(nrofwinddelen) +
					"&Mode1=" + encodeURIComponent(mill_id) +
					"&enabled=" + bEnabled +
					"&datatimeout=" + datatimeout,
					async: false,
					dataType: 'json',
					success: function (data) {
						RefreshHardwareTable();
					},
					error: function () {
						ShowNotify($.t('Problem adding hardware!'), 2500, true);
					}
				});
			}
			else if (text.indexOf("Enever") >= 0) {
				var access_token = $("#hardwarecontent #divenever #AccessToken").val();
				if (access_token == "") {
					ShowNotify($.t('Please enter an Access Token!'), 2500, true);
					return;
				}
				var providerAC = $("#hardwarecontent #divenever #providerAC").find("option:selected").val()
				if (providerAC == "") {
					ShowNotify($.t('Please enter a Electricity Provider!'), 2500, true);
					return;
				}
				var providerGas = $("#hardwarecontent #divenever #providerGas").find("option:selected").val()
				if (providerGas == "") {
					ShowNotify($.t('Please enter a Gas Provider!'), 2500, true);
					return;
				}
				var provider = providerAC + ";" + providerGas;
				$.ajax({
					url: "json.htm?type=command&param=addhardware&htype=" + hardwaretype +
					"&loglevel=" + logLevel +
					"&name=" + encodeURIComponent(name) +
					"&username=" + encodeURIComponent(access_token) +
					"&extra=" + encodeURIComponent(provider) +
					"&enabled=" + bEnabled +
					"&datatimeout=" + datatimeout,
					async: false,
					dataType: 'json',
					success: function (data) {
						RefreshHardwareTable();
					},
					error: function () {
						ShowNotify($.t('Problem adding hardware!'), 2500, true);
					}
				});
			}
			else if (text.indexOf("Honeywell") >= 0) {
				var apiKey = $("#hardwarecontent #divhoneywell #hwApiKey").val();
				var apiSecret = $("#hardwarecontent #divhoneywell #hwApiSecret").val();
				var accessToken = $("#hardwarecontent #divhoneywell #hwAccessToken").val();
				var refreshToken = $("#hardwarecontent #divhoneywell #hwRefreshToken").val();
				var extra = btoa(apiKey) + "|" + btoa(apiSecret);

				$.ajax({
					url: "json.htm?type=command&param=addhardware&htype=" + hardwaretype +
					"&loglevel=" + logLevel +
					"&name=" + encodeURIComponent(name) +
					"&username=" + encodeURIComponent(accessToken) +
					"&password=" + encodeURIComponent(refreshToken) +
					"&enabled=" + bEnabled +
					"&extra=" + extra +
					"&datatimeout=" + datatimeout,
					async: false,
					dataType: 'json',
					success: function (data) {
						RefreshHardwareTable();
					},
					error: function () {
						ShowNotify($.t('Problem adding hardware!'), 2500, true);
					}
				});
			}
			else if (text.indexOf("Netatmo") >= 0) {
				var clientid = $("#hardwarecontent #divnetatmo #clientid").val();
				var clientsecret = $("#hardwarecontent #divnetatmo #clientsecret").val();
				var scope = $("#hardwarecontent #divnetatmo #scope").val();
				var refreshtoken = (typeof $scope.refreshToken == 'undefined' ? "" : $scope.refreshToken);

				if (clientid == "" || clientsecret == "") {
					alert("Please enter a valid client ID and secret for your app from the Netatmo website!");
					return;
				}
				if (scope  == "") {
					alert("Please enter one or more scopes, appropriate for the devices you own!");
					return;
				}

				if (refreshtoken == "") {
					alert("Please login before adding a new Netatmo device");
					return;
				}

				$.ajax({
					url: "json.htm?type=command&param=addhardware&htype=" + hardwaretype +
					"&loglevel=" + logLevel +
					"&name=" + encodeURIComponent(name) +
					"&username=" + encodeURIComponent(clientid) + ":" +  encodeURIComponent(clientsecret) +
					"&password=" + encodeURIComponent(scope) +
					"&enabled=" + bEnabled +
					"&extra=" + encodeURIComponent($scope.refreshToken) +
					"&datatimeout=" + datatimeout +
					"&Mode1=" + $scope.loginRequired,
					async: false,
					dataType: 'json',
					success: function (data) {
						$scope.refreshToken = "";
						EnableNetatmoLoginButton(false);
						RefreshHardwareTable();
					},
					error: function () {
						$scope.refreshToken = "";	// Don't leave this lying around
						ShowNotify($.t('Problem adding hardware!'), 2500, true);
					}
				});
			}
			else if (text.indexOf("SolarEdge via Web") >= 0) {
				var apikey = $("#hardwarecontent #divsolaredgeapi #apikey").val();
				var oauthclientid = $("#hardwarecontent #divsolaredgeapi #oauthclientid").val();
				var oauthclientsecret = $("#hardwarecontent #divsolaredgeapi #oauthclientsecret").val();
				var oauthcode = $("#hardwarecontent #divsolaredgeapi #oauthcode").val();
				if (apikey == "" && (oauthclientid == "" || oauthclientsecret == "")) {
					ShowNotify($.t('Please enter a Fleet API Key, or an OAuth2 Client ID and Client Secret!'), 2500, true);
					return;
				}
				var webusername = $("#hardwarecontent #divsolaredgeapi #webusername").val();
				var webpassword = $("#hardwarecontent #divsolaredgeapi #webpassword").val();
				var siteid = $("#hardwarecontent #divsolaredgeapi #siteid").val();
				var polloptimizers = $("#hardwarecontent #divsolaredgeapi #polloptimizers").prop("checked") ? 1 : 0;
				var pollinterval = Math.min(360, Math.max(15, parseInt($("#hardwarecontent #divsolaredgeapi #solaredgepollinterval").val()) || 15));
				var extra = encodeURIComponent(webusername + "|" + siteid + "|" + btoa(oauthclientid) + "|" + btoa(oauthclientsecret) + "|" + btoa(oauthcode));

				$.ajax({
					url: "json.htm?type=command&param=addhardware&htype=" + hardwaretype +
					"&loglevel=" + logLevel +
					"&name=" + encodeURIComponent(name) +
					"&username=" + encodeURIComponent(apikey) +
					"&password=" + encodeURIComponent(webpassword) +
					"&extra=" + extra +
					"&Mode1=" + polloptimizers +
					"&Mode2=" + pollinterval +
					"&enabled=" + bEnabled +
					"&idx=" + idx +
					"&datatimeout=" + datatimeout,
					async: false,
					dataType: 'json',
					success: function (data) {
						RefreshHardwareTable();
					},
					error: function () {
						ShowNotify($.t('Problem adding hardware!'), 2500, true);
					}
				});
			}
			else if (text.indexOf("Nest Th") >= 0 && text.indexOf("OAuth") >= 0) {
				var apikey = $("#hardwarecontent #divnestoauthapi #apikey").val();
				var productid = $("#hardwarecontent #divnestoauthapi #productid").val();
				var productsecret = $("#hardwarecontent #divnestoauthapi #productsecret").val();
				var productpin = $("#hardwarecontent #divnestoauthapi #productpin").val();

				if (apikey == "" && (productid == "" || productsecret == "" || productpin == "")) {
					ShowNotify($.t('Please enter an API Key or a combination of Product Id, Product Secret and PIN!'), 2500, true);
					return;
				}

				var extra = btoa(productid) + "|" + btoa(productsecret) + "|" + btoa(productpin);
				console.log("Updating extra2: " + extra);

				$.ajax({
					url: "json.htm?type=command&param=addhardware&htype=" + hardwaretype +
						"&loglevel=" + logLevel +
						"&name=" + encodeURIComponent(name) +
						"&username=" + encodeURIComponent(apikey) +
						"&enabled=" + bEnabled +
						"&extra=" + extra +
						"&datatimeout=" + datatimeout,
					async: false,
					dataType: 'json',
					success: function (data) {
						RefreshHardwareTable();
					},
					error: function () {
						ShowNotify($.t('Problem adding hardware!'), 2500, true);
					}
				});
			}
			else if (text.indexOf("Toon") >= 0) {
				var username = $("#hardwarecontent #divlogin #username").val();
				var password = $("#hardwarecontent #divlogin #password").val();
				var agreement = encodeURIComponent($("#hardwarecontent #divenecotoon #agreement").val());
				$.ajax({
					url: "json.htm?type=command&param=addhardware&htype=" + hardwaretype +
					"&loglevel=" + logLevel +
					"&username=" + encodeURIComponent(username) +
					"&password=" + encodeURIComponent(password) +
					"&name=" + encodeURIComponent(name) +
					"&enabled=" + bEnabled +
					"&datatimeout=" + datatimeout +
					"&Mode1=" + agreement,
					async: false,
					dataType: 'json',
					success: function (data) {
						RefreshHardwareTable();
					},
					error: function () {
						ShowNotify($.t('Problem adding hardware!'), 2500, true);
					}
				});
			}
			else if (text.indexOf("Tesla") >= 0) {
				var username = $("#hardwarecontent #divlogin #username").val();
				var password = $("#hardwarecontent #divlogin #password").val();
				var vinnr = encodeURIComponent($("#hardwarecontent #divtesla #vinnr").val());
				var apikey = $("#hardwarecontent #divtesla #apikey").val();
				var activeinterval = parseInt($("#hardwarecontent #divtesla #activeinterval").val());
				if (activeinterval < 1) {
					activeinterval = 1;
				}
				var defaultinterval = parseInt($("#hardwarecontent #divtesla #defaultinterval").val());
				if (defaultinterval < 1) {
					defaultinterval = 20;
				}
				var allowwakeup = $("#hardwarecontent #divtesla #comboallowwakeup").val();
				var extra = vinnr;
				if (apikey != "") {
					extra = extra + "|" + btoa(apikey);
				}
				$.ajax({
					url: "json.htm?type=command&param=addhardware&htype=" + hardwaretype +
					"&loglevel=" + logLevel +
					"&username=" + encodeURIComponent(username) +
					"&password=" + encodeURIComponent(password) +
					"&name=" + encodeURIComponent(name) +
					"&enabled=" + bEnabled +
					"&datatimeout=" + datatimeout +
					"&extra=" + extra +
					"&Mode1=" + defaultinterval +
					"&Mode2=" + activeinterval +
					"&Mode3=" + allowwakeup,
					async: false,
					dataType: 'json',
					success: function (data) {
						RefreshHardwareTable();
					},
					error: function () {
						ShowNotify($.t('Problem adding hardware!'), 2500, true);
					}
				});
			}
			else if (text.indexOf("Mercedes") >= 0) {
				var username = $("#hardwarecontent #divlogin #username").val();
				var password = $("#hardwarecontent #divlogin #password").val();
				var vinnr = encodeURIComponent($("#hardwarecontent #divmercedes #vinnr").val());
				var activeinterval = parseInt($("#hardwarecontent #divmercedes #activeinterval").val());
				if (activeinterval < 1) {
					activeinterval = 1;
				}
				var defaultinterval = parseInt($("#hardwarecontent #divmercedes #defaultinterval").val());
				if (defaultinterval < 1) {
					defaultinterval = 20;
				}
				var allowwakeup = $("#hardwarecontent #divmercedes #comboallowwakeup").val();
				$.ajax({
					url: "json.htm?type=command&param=addhardware&htype=" + hardwaretype +
					"&loglevel=" + logLevel +
					"&username=" + encodeURIComponent(username) +
					"&password=" + encodeURIComponent(password) +
					"&name=" + encodeURIComponent(name) +
					"&enabled=" + bEnabled +
					"&datatimeout=" + datatimeout +
					"&extra=" + vinnr +
					"&Mode1=" + defaultinterval +
					"&Mode2=" + activeinterval +
					"&Mode3=" + allowwakeup,
					async: false,
					dataType: 'json',
					success: function (data) {
						RefreshHardwareTable();
					},
					error: function () {
						ShowNotify($.t('Problem adding hardware!'), 2500, true);
					}
				});
			}
			else if (
				(text.indexOf("ICY") >= 0) ||
				(text.indexOf("Atag") >= 0) ||
				(text.indexOf("Nest Th") >= 0 && text.indexOf("OAuth") === -1) ||
				(text.indexOf("PVOutput") >= 0) ||
				(text.indexOf("HTTP") >= 0)
			) {
				var username = $("#hardwarecontent #divlogin #username").val();
				var password = $("#hardwarecontent #divlogin #password").val();
				$.ajax({
					url: "json.htm?type=command&param=addhardware&htype=" + hardwaretype +
					"&loglevel=" + logLevel +
					"&username=" + encodeURIComponent(username) +
					"&password=" + encodeURIComponent(password) +
					"&name=" + encodeURIComponent(name) +
					"&enabled=" + bEnabled +
					"&datatimeout=" + datatimeout,
					async: false,
					dataType: 'json',
					success: function (data) {
						RefreshHardwareTable();
					},
					error: function () {
						ShowNotify($.t('Problem adding hardware!'), 2500, true);
					}
				});
			}
			else if (text.indexOf("Evohome via Web") >= 0) {
				var username = $("#hardwarecontent #divlogin #username").val();
				var password = $("#hardwarecontent #divlogin #password").val();
				var Pollseconds = parseInt($("#hardwarecontent #divevohomeweb #updatefrequencyevohomeweb").val());
				if ( Pollseconds < 10 ) {
					Pollseconds = 60;
				}

				var UseFlags = 0;
				if ($("#hardwarecontent #divevohomeweb #showlocationevohomeweb").prop("checked"))
				{
					$("#hardwarecontent #divevohomeweb #disableautoevohomeweb").prop("checked", 1);
					UseFlags = UseFlags | 4;
				}

				if (!$("#hardwarecontent #divevohomeweb #disableautoevohomeweb").prop("checked")) // reverted value - default 0 is true
				{
					UseFlags = UseFlags | 1;
				}

				if ($("#hardwarecontent #divevohomeweb #showscheduleevohomeweb").prop("checked"))
				{
					UseFlags = UseFlags | 2;
				}

				var Precision = parseInt($("#hardwarecontent #divevohomeweb #comboevoprecision").val());
				UseFlags += Precision;

				var evo_installation = $("#hardwarecontent #divevohomeweb #comboevolocation").val()*4096;
				evo_installation = evo_installation + $("#hardwarecontent #divevohomeweb #comboevogateway").val()*256;
				evo_installation = evo_installation + $("#hardwarecontent #divevohomeweb #comboevotcs").val()*16;

				$.ajax({
					url: "json.htm?type=command&param=addhardware&htype=" + hardwaretype +
					"&loglevel=" + logLevel +
					"&username=" + encodeURIComponent(username) +
					"&password=" + encodeURIComponent(password) +
					"&name=" + encodeURIComponent(name) +
					"&enabled=" + bEnabled +
					"&idx=" + idx +
					"&datatimeout=" + datatimeout +
					"&Mode1=" + Pollseconds +
					"&Mode2=" + UseFlags +
					"&Mode3=" + evo_installation,
					async: false,
					dataType: 'json',
					success: function (data) {
						RefreshHardwareTable();
					},
					error: function () {
						ShowNotify($.t('Problem adding hardware!'), 2500, true);
					}
				});
			}
			else if (text.indexOf("AirconWithMe") >= 0) {
				var address = $("#hardwarecontent #divremote #tcpaddress").val();
				if (address == "")
				{
					ShowNotify($.t('Please enter an Address!'), 2500, true);
					return;
				}

				var username = $("#hardwarecontent #divlogin #username").val();
				var password = $("#hardwarecontent #divlogin #password").val();

				$.ajax({
					url: "json.htm?type=command&param=addhardware&htype=" + hardwaretype +
					"&loglevel=" + logLevel +
					"&address=" + address +
					"&username=" + encodeURIComponent(username) +
					"&password=" + encodeURIComponent(password) +
					"&name=" + encodeURIComponent(name) +
					"&enabled=" + bEnabled +
					"&idx=" + idx +
					"&datatimeout=" + datatimeout,
					async: false,
					dataType: 'json',
					success: function (data) {
						RefreshHardwareTable();
					},
					error: function () {
						ShowNotify($.t('Problem updating hardware!'), 2500, true);
					}
				});
			}
			else if (text.indexOf("Shelly devices") >= 0) {
				var username = $("#hardwarecontent #divlogin #username").val();
				var password = $("#hardwarecontent #divlogin #password").val();
				var Mode1 = parseInt($("#hardwarecontent #hardwareparamsshelly #shellypollinterval").val());
				if (!Mode1 || Mode1 < 1) Mode1 = 30;
				var coiotQuery = ShellyGetCoiotQuery(
					$("#hardwarecontent #hardwareparamsshelly #shellycoiotport").val(),
					$("#hardwarecontent #hardwareparamsshelly #shellycoiotaddress").val(),
					$("#hardwarecontent #hardwareparamsshelly #shellycoiotperiod").val(),
					$("#hardwarecontent #hardwareparamsshelly #shellycoiotpeerport").val());
				if (coiotQuery === null)
					return;
				$.ajax({
					url: "json.htm?type=command&param=addhardware&htype=" + hardwaretype +
					"&loglevel=" + logLevel +
					"&name=" + encodeURIComponent(name) +
					"&username=" + encodeURIComponent(username) +
					"&password=" + encodeURIComponent(password) +
					"&enabled=" + bEnabled +
					"&datatimeout=" + datatimeout +
					"&Mode1=" + Mode1 + coiotQuery,
					async: false,
					dataType: 'json',
					success: function (data) {
						if (data.status == "ERR") {
							ShowNotify(($.t('Problem adding hardware!')) + (data.message ? " " + $("<span>").text(data.message).html() : ""), 2500, true);
							return;
						}
							RefreshHardwareTable();
					},
					error: function () {
						ShowNotify($.t('Problem adding hardware!'), 2500, true);
					}
				});
			}
			else if (text.indexOf("Matter") >= 0) {
				var address = $("#hardwarecontent #divremote #tcpaddress").val();
				if (address == "") {
					ShowNotify($.t('Please enter an Address!'), 2500, true);
					return;
				}
				var port = $("#hardwarecontent #divremote #tcpport").val();
				$.ajax({
					url: "json.htm?type=command&param=addhardware&htype=" + hardwaretype +
					"&loglevel=" + logLevel +
					"&address=" + encodeURIComponent(address) +
					"&port=" + encodeURIComponent(port) +
					"&name=" + encodeURIComponent(name) +
					"&enabled=" + bEnabled +
					"&datatimeout=" + datatimeout,
					async: false,
					dataType: 'json',
					success: function (data) {
						RefreshHardwareTable();
					},
					error: function () {
						ShowNotify($.t('Problem adding hardware!'), 2500, true);
					}
				});
			}
		}

		EditRFXCOMMode = function (idx, name, Mode1, Mode2, Mode3, Mode4, Mode5, Mode6, Extra, version) {
			cursordefault();
			var htmlcontent = '';
			htmlcontent = '<p><center><h2><span data-i18n="Device"></span>: ' + name + '</h2></center></p>\n';
			htmlcontent += $('#rfxhardwaremode').html();
			$('#hardwarecontent').html(GetBackbuttonHTMLTable('ShowHardware') + htmlcontent);
			$('#hardwarecontent').i18n();

			$('#hardwarecontent #submitbutton').click(function (e) {
				e.preventDefault();
				SetRFXCOMMode();
			});

			$('#hardwarecontent #idx').val(idx);
			$('#hardwarecontent #Keeloq').prop('checked', ((Mode6 & 0x01) != 0));
			$('#hardwarecontent #HC').prop('checked', ((Mode6 & 0x02) != 0));
			$('#hardwarecontent #undecon').prop('checked', ((Mode3 & 0x80) != 0));
			$('#hardwarecontent #X10').prop('checked', ((Mode5 & 0x01) != 0));
			$('#hardwarecontent #ARC').prop('checked', ((Mode5 & 0x02) != 0));
			$('#hardwarecontent #AC').prop('checked', ((Mode5 & 0x04) != 0));
			$('#hardwarecontent #HomeEasyEU').prop('checked', ((Mode5 & 0x08) != 0));
			$('#hardwarecontent #Meiantech').prop('checked', ((Mode5 & 0x10) != 0));
			$('#hardwarecontent #OregonScientific').prop('checked', ((Mode5 & 0x20) != 0));
			$('#hardwarecontent #ATIremote').prop('checked', ((Mode5 & 0x40) != 0));
			$('#hardwarecontent #Visonic').prop('checked', ((Mode5 & 0x80) != 0));
			$('#hardwarecontent #Mertik').prop('checked', ((Mode4 & 0x01) != 0));
			$('#hardwarecontent #ADLightwaveRF').prop('checked', ((Mode4 & 0x02) != 0));
			$('#hardwarecontent #HidekiUPM').prop('checked', ((Mode4 & 0x04) != 0));
			$('#hardwarecontent #LaCrosse').prop('checked', ((Mode4 & 0x08) != 0));
			$('#hardwarecontent #Legrand').prop('checked', ((Mode4 & 0x10) != 0));
			$('#hardwarecontent #ProGuard').prop('checked', ((Mode4 & 0x20) != 0));
			$('#hardwarecontent #BlindT0').prop('checked', ((Mode4 & 0x40) != 0));
			$('#hardwarecontent #BlindT1T2T3T4').prop('checked', ((Mode4 & 0x80) != 0));
			$('#hardwarecontent #AEBlyss').prop('checked', ((Mode3 & 0x01) != 0));
			$('#hardwarecontent #Rubicson').prop('checked', ((Mode3 & 0x02) != 0));
			$('#hardwarecontent #FineOffsetViking').prop('checked', ((Mode3 & 0x04) != 0));
			$('#hardwarecontent #Lighting4').prop('checked', ((Mode3 & 0x08) != 0));
			$('#hardwarecontent #RSL').prop('checked', ((Mode3 & 0x10) != 0));
			$('#hardwarecontent #ByronSX').prop('checked', ((Mode3 & 0x20) != 0));
			$('#hardwarecontent #ImaginTronix').prop('checked', ((Mode3 & 0x40) != 0));

			$('#hardwarecontent #comborego6xxtype').val(Mode1);

			var ASyncType = 0;
			if (version.indexOf("Pro XL")==0) {
				var ASyncType = (Extra=="")?0:parseInt(Extra);
				$('#hardwarecontent #rfx_xl_settings').show();
			} else {
				$('#hardwarecontent #rfx_xl_settings').hide();
			}
			$('#hardwarecontent #combo_rfx_xl_async_type').val(ASyncType);

			$('#hardwarecontent #defaultbutton').click(function (e) {
				e.preventDefault();
				$('#hardwarecontent #combo_rfx_xl_async_type').val(0);
				$('#hardwarecontent #Keeloq').prop('checked', false);
				$('#hardwarecontent #HC').prop('checked', false);
				$('#hardwarecontent #undecon').prop('checked', false);
				$('#hardwarecontent #X10').prop('checked', true);
				$('#hardwarecontent #ARC').prop('checked', true);
				$('#hardwarecontent #AC').prop('checked', true);
				$('#hardwarecontent #HomeEasyEU').prop('checked', true);
				$('#hardwarecontent #Meiantech').prop('checked', false);
				$('#hardwarecontent #OregonScientific').prop('checked', true);
				$('#hardwarecontent #ATIremote').prop('checked', false);
				$('#hardwarecontent #Visonic').prop('checked', false);
				$('#hardwarecontent #Mertik').prop('checked', false);
				$('#hardwarecontent #ADLightwaveRF').prop('checked', false);
				$('#hardwarecontent #HidekiUPM').prop('checked', true);
				$('#hardwarecontent #LaCrosse').prop('checked', true);
				$('#hardwarecontent #Legrand').prop('checked', false);
				$('#hardwarecontent #ProGuard').prop('checked', false);
				$('#hardwarecontent #BlindT0').prop('checked', false);
				$('#hardwarecontent #BlindT1T2T3T4').prop('checked', false);
				$('#hardwarecontent #AEBlyss').prop('checked', false);
				$('#hardwarecontent #Rubicson').prop('checked', false);
				$('#hardwarecontent #FineOffsetViking').prop('checked', false);
				$('#hardwarecontent #Lighting4').prop('checked', false);
				$('#hardwarecontent #RSL').prop('checked', false);
				$('#hardwarecontent #ByronSX').prop('checked', false);
				$('#hardwarecontent #ImaginTronix').prop('checked', false);
			});
		}

		EditRFXCOMMode868 = function (idx, name, Mode1, Mode2, Mode3, Mode4, Mode5, Mode6) {
			cursordefault();
			var htmlcontent = '';
			htmlcontent = '<p><center><h2><span data-i18n="Device"></span>: ' + name + '</h2></center></p>\n';
			htmlcontent += $('#rfx868hardwaremode').html();
			$('#hardwarecontent').html(GetBackbuttonHTMLTable('ShowHardware') + htmlcontent);
			$('#hardwarecontent').i18n();

			$('#hardwarecontent #submitbutton').click(function (e) {
				e.preventDefault();
				SetRFXCOMMode868();
			});

			$('#hardwarecontent #idx').val(idx);

			$('#hardwarecontent #defaultbutton').click(function (e) {
				e.preventDefault();
				$('#hardwarecontent #LaCrosse').prop('checked', false);
				$('#hardwarecontent #Alecto').prop('checked', false);
				$('#hardwarecontent #Legrand').prop('checked', false);
				$('#hardwarecontent #ProGuard').prop('checked', false);
				$('#hardwarecontent #VionicPowerCode').prop('checked', false);
				$('#hardwarecontent #Hideki').prop('checked', false);
				$('#hardwarecontent #FHT8').prop('checked', false);
				$('#hardwarecontent #VionicCodeSecure').prop('checked', false);
			});
		}

		EditRego6XXType = function (idx, name, Mode1, Mode2, Mode3, Mode4, Mode5, Mode6) {
			cursordefault();
			var htmlcontent = '';
			htmlcontent = '<p><center><h2><span data-i18n="Device"></span>: ' + name + '</h2></center></p>\n';
			htmlcontent += $('#rego6xxtypeedit').html();
			$('#hardwarecontent').html(GetBackbuttonHTMLTable('ShowHardware') + htmlcontent);
			$('#hardwarecontent').i18n();

			$('#hardwarecontent #submitbuttonrego').click(function (e) {
				e.preventDefault();
				SetRego6XXType();
			});

			$('#hardwarecontent #idx').val(idx);
			$('#hardwarecontent #comborego6xxtype').val(Mode1);
		}

		SetCCUSBType = function () {
			$http({
				url: "json.htm?type=command&param=setccmetertype&idx=" + $('#hardwarecontent #ccusbtype #idx').val() + "&CCBaudrate=" + $('#hardwarecontent #ccusbtype #CCBaudrate').val()
			}).then(function successCallback(response) {
				var data = response.data;
				if (data.status != "OK") {
					ShowNotify($.t(data.error), 2500, true);
					return;
				}
				ShowHardware();
				return;
			});
		}

		RefreshLMSNodeTable = function () {
			$('#modal').show();
			$('#updelclr #nodeupdate').attr("class", "btnstyle3-dis");
			$('#updelclr #nodedelete').attr("class", "btnstyle3-dis");
			$("#hardwarecontent #lmsnodeparamstable #nodename").val("");
			$("#hardwarecontent #lmsnodeparamstable #nodeip").val("");
			$("#hardwarecontent #lmsnodeparamstable #nodeport").val("9000");

			var oTable = $('#lmsnodestable').DataTable();
			oTable.clear().draw();

			$.ajax({
				url: "json.htm?type=command&param=lmsgetnodes&idx=" + $.devIdx,
				async: false,
				dataType: 'json',
				success: function (data) {
					if (typeof data.result != 'undefined') {
						$.each(data.result, function (i, item) {
							oTable.row.add({
								"DT_RowId": item.idx,
								"Name": item.Name,
								"Mac": item.Mac,
								"Timeout": item.Status,
								"0": item.idx,
								"1": item.Name,
								"2": item.Mac,
								"3": item.Status
							}).draw();
						});
					}
				}
			});

			$('#modal').hide();
		}

		SetLMSSettings = function () {
			var Mode1 = parseInt($("#hardwarecontent #lmssettingstable #pollinterval").val());
			if (Mode1 < 1)
				Mode1 = 30;
			$.ajax({
				url: "json.htm?type=command&param=lmssetmode" +
				"&idx=" + $.devIdx +
				"&mode1=" + Mode1,
				async: false,
				dataType: 'json',
				success: function (data) {
					bootbox.alert($.t('Settings saved'));
				},
				error: function () {
					ShowNotify($.t('Problem Updating Settings!'), 2500, true);
				}
			});
		}

		EditLMS = function (idx, name, Mode1, Mode2, Mode3, Mode4, Mode5, Mode6) {
			$.devIdx = idx;
			cursordefault();
			var htmlcontent = '';
			htmlcontent = '<p><center><h2><span data-i18n="Device"></span>: ' + name + '</h2></center></p>\n';
			htmlcontent += $('#lms').html();
			$('#hardwarecontent').html(GetBackbuttonHTMLTable('ShowHardware') + htmlcontent);
			$('#hardwarecontent').i18n();

			$("#hardwarecontent #lmssettingstable #pollinterval").val(Mode1);

			var oTable = $('#lmsnodestable').dataTable({
				"sDom": '<"H"lfr>t<"F"ip>',
				"aaSorting": [[0, "desc"]],
				"bSortClasses": false,
				"bProcessing": true,
				"bStateSave": true,
				"bJQueryUI": true,
				"aLengthMenu": [[25, 50, 100, -1], [25, 50, 100, "All"]],
				"iDisplayLength": 25,
				"sPaginationType": "full_numbers",
				language: $.DataTableLanguage
			});

			$('#hardwarecontent #idx').val(idx);

			RefreshLMSNodeTable();
		}

		DeleteUnusedLMSDevices = function () {
			bootbox.confirm($.t("Are you sure to delete all unused devices?"), function (result) {
				if (result == true) {
					$.ajax({
						url: "json.htm?type=command&param=lmsdeleteunuseddevices" +
							"&idx=" + $.devIdx,
						async: false,
						dataType: 'json',
						success: function (data) {
							RefreshLMSNodeTable();
							bootbox.alert($.t('Devices deleted'));
						},
						error: function () {
							ShowNotify($.t('Problem Deleting devices!'), 2500, true);
						}
					});
				}
			});
		}

		EditSBFSpot = function (idx, name, Mode1, Mode2, Mode3, Mode4, Mode5, Mode6) {
			$.devIdx = idx;
			cursordefault();
			var htmlcontent = '';
			htmlcontent = '<p><center><h2><span data-i18n="Device"></span>: ' + name + '</h2></center></p>\n';
			htmlcontent += $('#sbfspot').html();
			$('#hardwarecontent').html(GetBackbuttonHTMLTable('ShowHardware') + htmlcontent);
			$('#hardwarecontent').i18n();
			$('#hardwarecontent #idx').val(idx);
			$('#hardwarecontent #btnimportolddata').click(function (e) {
				e.preventDefault();
				bootbox.alert($.t('Importing old data, this could take a while!<br>You should automaticly return on the Dashboard'));
				$.post("sbfspotimportolddata.webem", $("#hardwarecontent #sbfspot").serialize(), function (data) {
					SwitchLayout('Dashboard');
				});
			});
		}

		EditS0MeterType = function (idx, name, Address) {
			cursordefault();
			var htmlcontent = '';
			htmlcontent = '<p><center><h2><span data-i18n="Device"></span>: ' + name + '</h2></center></p>\n';
			htmlcontent += $('#s0metertypeedit').html();
			$('#hardwarecontent').html(GetBackbuttonHTMLTable('ShowHardware') + htmlcontent);
			$('#hardwarecontent').i18n();

			$('#hardwarecontent #submitbuttons0meter').click(function (e) {
				e.preventDefault();
				SetS0MeterType();
			});
			$('#hardwarecontent #idx').val(idx);

			var res = Address.split(";");

			$('#hardwarecontent #combom1type').val(res[0]);
			if (res[1] != 0) {
				$('#hardwarecontent #M1PulsesPerHour').val(res[1]);
			}
			else {
				$('#hardwarecontent #M1PulsesPerHour').val(2000);
			}
			$('#hardwarecontent #combom2type').val(res[2]);
			if (res[3] != 0) {
				$('#hardwarecontent #M2PulsesPerHour').val(res[3]);
			}
			else {
				$('#hardwarecontent #M2PulsesPerHour').val(2000);
			}
			$('#hardwarecontent #combom3type').val(res[4]);
			if (res[5] != 0) {
				$('#hardwarecontent #M3PulsesPerHour').val(res[5]);
			}
			else {
				$('#hardwarecontent #M3PulsesPerHour').val(2000);
			}
			$('#hardwarecontent #combom4type').val(res[6]);
			if (res[7] != 0) {
				$('#hardwarecontent #M4PulsesPerHour').val(res[7]);
			}
			else {
				$('#hardwarecontent #M4PulsesPerHour').val(2000);
			}
			$('#hardwarecontent #combom5type').val(res[8]);
			if (res[9] != 0) {
				$('#hardwarecontent #M5PulsesPerHour').val(res[9]);
			}
			else {
				$('#hardwarecontent #M5PulsesPerHour').val(2000);
			}
		}

		EditLimitlessType = function (idx, name, Mode1, Mode2, Mode3, Mode4, Mode5, Mode6) {
			cursordefault();
			var htmlcontent = '';
			htmlcontent = '<p><center><h2><span data-i18n="Device"></span>: ' + name + '</h2></center></p>\n';
			htmlcontent += $('#limitlessmetertype').html();
			$('#hardwarecontent').html(GetBackbuttonHTMLTable('ShowHardware') + htmlcontent);
			$('#hardwarecontent').i18n();

			$('#hardwarecontent #submitbuttonlimitless').click(function (e) {
				e.preventDefault();
				SetLimitlessType();
			});

			$('#hardwarecontent #idx').val(idx);
			$('#hardwarecontent #combom1type').val(Mode1);
			$('#hardwarecontent #CCBridgeType').val(Mode2);
		}

		EditCCUSB = function (idx, name, Mode1, Mode2, Mode3, Mode4, Mode5, Mode6) {
			$.devIdx = idx;
			cursordefault();
			var htmlcontent = '';
			htmlcontent = '<p><center><h2><span data-i18n="Device"></span>: ' + name + '</h2></center></p>\n';
			htmlcontent += $('#ccusbeedit').html();
			$('#hardwarecontent').html(GetBackbuttonHTMLTable('ShowHardware') + htmlcontent);
			$('#hardwarecontent').i18n();

			$('#hardwarecontent #submitbuttonccusb').click(function (e) {
				e.preventDefault();
				SetCCUSBType();
			});

			$('#hardwarecontent #idx').val(idx);
			$('#hardwarecontent #CCBaudrate').val(Mode1);
		}

		SetOpenThermSettings = function () {
			$.post("setopenthermsettings.webem", $("#hardwarecontent #openthermform").serialize(), function (data) {
				ShowHardware();
			});
		}

		SendOTGWCommand = function () {
			var idx = $('#hardwarecontent #idx').val();
			var cmnd = $('#hardwarecontent #otgwcmnd').val();
			$.ajax({
				url: "json.htm?type=command&param=sendopenthermcommand" +
				"&idx=" + idx +
				"&cmnd=" + cmnd,
				async: false,
				dataType: 'json',
				success: function (data) {
				},
				error: function () {
				}
			});
		}

		EditOpenTherm = function (idx, name, Mode1, Mode2, Mode3, Mode4, Mode5, Mode6) {
			//Mode1=Outside Temperature Sensor DeviceIdx, 0=Not Using
			$.devIdx = idx;
			cursordefault();
			var htmlcontent = '';
			htmlcontent = '<p><center><h2><span data-i18n="Device"></span>: ' + name + '</h2></center></p>\n';
			htmlcontent += $('#opentherm').html();
			$('#hardwarecontent').html(GetBackbuttonHTMLTable('ShowHardware') + htmlcontent);
			$('#hardwarecontent').i18n();

			$('#hardwarecontent #idx').val(idx);
			$('#hardwarecontent #combooutsidesensor >option').remove();
			var option = $('<option />');
			option.attr('value', 0).text("Use Build In");
			$("#hardwarecontent #combooutsidesensor").append(option);

			$('#hardwarecontent #submitbuttonopentherm').click(function (e) {
				e.preventDefault();
				SetOpenThermSettings();
			});
			$('#hardwarecontent #buttonsendotgwcmnd').click(function (e) {
				e.preventDefault();
				SendOTGWCommand();
			});


			//Get Temperature Sensors
			$.ajax({
				url: "json.htm?type=command&param=getdevices&filter=temp&used=true&order=Name",
				async: false,
				dataType: 'json',
				success: function (data) {
					if (typeof data.result != 'undefined') {
						$.each(data.result, function (i, item) {
							if (typeof item.Temp != 'undefined') {
								var option = $('<option />');
								option.attr('value', item.idx).text(item.Name + " (" + item.Temp + "\u00B0)");
								$("#hardwarecontent #combooutsidesensor").append(option);
							}
						});
					}
					$("#hardwarecontent #combooutsidesensor").val(Mode1);
				}
			});
			$("#hardwarecontent #combooutsidesensor").val(Mode1);
		}

		SetRFXCOMMode = function () {
			$.post("setrfxcommode.webem", $("#hardwarecontent #settings").serialize(), function (data) {
				SwitchLayout('Dashboard');
			});
		}

		SetRFXCOMMode868 = function () {
			HideNotify();
			ShowNotify($.t('This should (for now) be set via the RFXmngr application!'), 2500, true);
/*
			$.post("setrfxcommode.webem", $("#hardwarecontent #settings").serialize(), function (data) {
				SwitchLayout('Dashboard');
			});
*/
		}

		SetRego6XXType = function () {
			$.post("setrego6xxtype.webem", $("#hardwarecontent #regotype").serialize(), function (data) {
				ShowHardware();
			});
		}

		SetS0MeterType = function () {
			$.post("sets0metertype.webem", $("#hardwarecontent #s0metertype").serialize(), function (data) {
				ShowHardware();
			});
		}

		SetLimitlessType = function () {
			$.post("setlimitlesstype.webem", $("#hardwarecontent #limitform").serialize(), function (data) {
				ShowHardware();
			});
		}

		BindEvohome = function (idx, name, devtype) {
			$.devIdx = idx;
			if (devtype == "Relay")
				ShowNotify($.t('Hold bind button on relay...'), 2500);
			else if (devtype == "AllSensors")
				ShowNotify($.t('Creating additional sensors...'));
			else if (devtype == "ZoneSensor")
				ShowNotify($.t('Binding Domoticz zone temperature sensor to controller...'), 2500);
			else
				ShowNotify($.t('Binding Domoticz outdoor temperature device to evohome controller...'), 2500);

			setTimeout(function () {
				var bNewDevice = false;
				var bIsUsed = false;
				var Name = "";

				$.ajax({
					url: "json.htm?type=command&param=bindevohome&idx=" + $.devIdx + "&devtype=" + devtype,
					async: false,
					dataType: 'json',
					success: function (data) {
						if (typeof data.status != 'undefined') {
							bIsUsed = data.Used;
							if (data.status == 'OK')
								bNewDevice = true;
							else
								Name = data.Name;
						}
					}
				});
				HideNotify();

				setTimeout(function () {
					if ((bNewDevice == true) && (bIsUsed == false)) {
						if (devtype == "Relay")
							ShowNotify($.t('Relay bound, and can be found in the devices tab!'), 2500);
						else if (devtype == "AllSensors")
							ShowNotify($.t('New sensors will appear in the devices tab after 10min'), 2500);
						else if (devtype == "ZoneSensor")
							ShowNotify($.t('Sensor bound, and can be found in the devices tab!'), 2500);
						else
							ShowNotify($.t('Domoticz outdoor temperature device has been bound to evohome controller'), 2500);
					}
					else {
						if (bIsUsed == true)
							ShowNotify($.t('Already used by') + ':<br>"' + Name + '"', 3500, true);
						else
							ShowNotify($.t('Timeout...<br>Please try again!'), 2500, true);
					}
				}, 200);
			}, 600);
		}

		CreateEvohomeSensors = function (idx, name) {
			$.devIdx = idx;
			$("#dialog-createevohomesensor").dialog({
				autoOpen: false,
				width: 380,
				height: 160,
				modal: true,
				resizable: false,
				buttons: {
					"OK": function () {
						var bValid = true;
						$(this).dialog("close");
						var SensorType = $("#dialog-createevohomesensor #sensortype option:selected").val();
						if (typeof SensorType == 'undefined') {
							bootbox.alert($.t('No Sensor Type Selected!'));
							return;
						}
						$.ajax({
							url: "json.htm?type=command&param=createevohomesensor&idx=" + $.devIdx +
							"&sensortype=" + SensorType,
							async: false,
							dataType: 'json',
							success: function (data) {
								if (data.status == 'OK') {
									ShowNotify($.t('Sensor Created, and can be found in the devices tab!'), 2500);
								}
								else {
									ShowNotify($.t('Problem creating Sensor!'), 2500, true);
								}
							},
							error: function () {
								HideNotify();
								ShowNotify($.t('Problem creating Sensor!'), 2500, true);
							}
						});
					},
					Cancel: function () {
						$(this).dialog("close");
					}
				},
				close: function () {
					$(this).dialog("close");
				}
			});

			$("#dialog-createevohomesensor").i18n();
			$("#dialog-createevohomesensor").dialog("open");
		}

		CreateRFLinkDevices = function (idx, name) {
			$.devIdx = idx;
			$("#dialog-createrflinkdevice #vsensoraxis").hide();
			$("#dialog-createrflinkdevice #sensoraxis").val("");
			$("#dialog-createrflinkdevice").dialog({
				autoOpen: false,
				width: 420,
				height: 250,
				modal: true,
				resizable: false,
				buttons: {
					"OK": function () {
						var bValid = true;
						$(this).dialog("close");
						var SensorName = $("#dialog-createrflinkdevice #sensorname").val();
						if (SensorName == "") {
							ShowNotify($.t('Please enter a command!'), 2500, true);
							return;
						}
						$.ajax({
							url: "json.htm?type=command&param=createrflinkdevice&idx=" + $.devIdx +
							"&rflcommand=" + SensorName,
							async: false,
							dataType: 'json',
							success: function (data) {
								if (data.status == 'OK') {
									ShowNotify($.t('Device created, it can be found in the devices tab!'), 2500);
								}
								else {
									ShowNotify($.t('Problem creating Sensor!'), 2500, true);
								}
							},
							error: function () {
								HideNotify();
								ShowNotify($.t('Problem creating Sensor!'), 2500, true);
							}
						});
					},
					Cancel: function () {
						$(this).dialog("close");
					}
				},
				close: function () {
					$(this).dialog("close");
				}
			});

			$("#dialog-createrflinkdevice").i18n();
			$("#dialog-createrflinkdevice").dialog("open");
		}

		function OnDummySensorTypeChange() {
			var stype = $("#dialog-createsensor #sensortype option:selected").val();
			$("#dialog-createsensor #sensoraxis").val("");
			if (stype == 0xF31F) {
				$("#dialog-createsensor #vsensoraxis").show();
			}
			else {
				$("#dialog-createsensor #vsensoraxis").hide();
			}
		}

		CreateDummySensors = function (idx, name) {
			$.devIdx = idx;

			$("#dialog-createsensor #vsensoraxis").hide();
			$("#dialog-createsensor #sensoraxis").val("");

			$("#dialog-createsensor #sensortype").change(function () {
				OnDummySensorTypeChange();
			});

			$("#dialog-createsensor").dialog({
				autoOpen: false,
				width: 420,
				height: 250,
				modal: true,
				resizable: false,
				buttons: {
					"OK": function () {
						var bValid = true;
						$(this).dialog("close");
						var SensorName = $("#dialog-createsensor #sensorname").val();
						if (SensorName == "") {
							ShowNotify($.t('Please enter a Name!'), 2500, true);
							return;
						}
						var SensorType = $("#dialog-createsensor #sensortype option:selected").val();
						if (typeof SensorType == 'undefined') {
							bootbox.alert($.t('No Sensor Type Selected!'));
							return;
						}
						var extraSendData = "";
						if (SensorType == 0xF31F) {
							var AxisLabel = $("#dialog-createsensor #sensoraxis").val();
							if (AxisLabel == "") {
								ShowNotify($.t('Please enter a Axis Label!'), 2500, true);
								return;
							}
							extraSendData = "&sensoroptions=1;" + encodeURIComponent(AxisLabel);
						}
						$.ajax({
							url: "json.htm?type=command&param=createdevice&idx=" + $.devIdx +
							"&sensorname=" + encodeURIComponent(SensorName) +
							"&sensormappedtype=" + SensorType +
							extraSendData,
							async: false,
							dataType: 'json',
							success: function (data) {
								if (data.status == 'OK') {
									ShowNotify($.t('Sensor Created, and can be found in the devices tab!'), 2500);
								}
								else {
									ShowNotify($.t('Problem creating Sensor!'), 2500, true);
								}
							},
							error: function () {
								HideNotify();
								ShowNotify($.t('Problem creating Sensor!'), 2500, true);
							}
						});
					},
					Cancel: function () {
						$(this).dialog("close");
					}
				},
				close: function () {
					$(this).dialog("close");
				}
			});

			$("#dialog-createsensor").i18n();
			$("#dialog-createsensor").dialog("open");
			OnDummySensorTypeChange();
		}

		AddYeeLight = function (idx, name) {
			$.devIdx = idx;

			$("#dialog-addyeelight").dialog({
				autoOpen: false,
				width: 420,
				height: 250,
				modal: true,
				resizable: false,
				buttons: {
					"OK": function () {
						var bValid = true;
						var SensorName = $("#dialog-addyeelight #name").val();
						if (SensorName == "") {
							ShowNotify($.t('Please enter a Name!'), 2500, true);
							return;
						}
						var IPAddress = $("#dialog-addyeelight #ipaddress").val();
						if (IPAddress == "") {
							ShowNotify($.t('Please enter a IP Address!'), 2500, true);
							return;
						}
						var SensorType = $("#dialog-addyeelight #lighttype option:selected").val();
						if (typeof SensorType == 'undefined') {
							bootbox.alert($.t('No Light Type Selected!'));
							return;
						}
						$(this).dialog("close");
						$.ajax({
							url: "json.htm?type=command&param=addyeelight&idx=" + $.devIdx +
							"&name=" + encodeURIComponent(SensorName) +
							"&ipaddress=" + encodeURIComponent(IPAddress) +
							"&stype=" + SensorType,
							async: false,
							dataType: 'json',
							success: function (data) {
								if (data.status == 'OK') {
									ShowNotify($.t('Light created, and can be found in the devices tab!'), 2500);
								}
								else {
									ShowNotify($.t('Problem adding Light!'), 2500, true);
								}
							},
							error: function () {
								HideNotify();
								ShowNotify($.t('Problem adding Light!'), 2500, true);
							}
						});
					},
					Cancel: function () {
						$(this).dialog("close");
					}
				},
				close: function () {
					$(this).dialog("close");
				}
			});

			$("#dialog-addyeelight").i18n();
			$("#dialog-addyeelight").dialog("open");
		}

		AddArilux = function (idx, name) {
			$.devIdx = idx;

			$("#dialog-addArilux").dialog({
				autoOpen: false,
				width: 420,
				height: 250,
				modal: true,
				resizable: false,
				buttons: {
					"OK": function () {
						var bValid = true;
						var SensorName = $("#dialog-addArilux #name").val();
						if (SensorName == "") {
							ShowNotify($.t('Please enter a Name!'), 2500, true);
							return;
						}
						var IPAddress = $("#dialog-addArilux #ipaddress").val();
						if (IPAddress == "") {
							ShowNotify($.t('Please enter a IP Address!'), 2500, true);
							return;
						}
						var SensorType = $("#dialog-addArilux #lighttype option:selected").val();
						if (typeof SensorType == 'undefined') {
							bootbox.alert($.t('No Light Type Selected!'));
							return;
						}
						$(this).dialog("close");
						$.ajax({
							url: "json.htm?type=command&param=addArilux&idx=" + $.devIdx +
							"&name=" + encodeURIComponent(SensorName) +
							"&ipaddress=" + encodeURIComponent(IPAddress) +
							"&stype=" + SensorType,
							async: false,
							dataType: 'json',
							success: function (data) {
								if (data.status == 'OK') {
									ShowNotify($.t('Light created, and can be found in the devices tab!'), 2500);
								}
								else {
									ShowNotify($.t('Problem adding Light!'), 2500, true);
								}
							},
							error: function () {
								HideNotify();
								ShowNotify($.t('Problem adding Light!'), 2500, true);
							}
						});
					},
					Cancel: function () {
						$(this).dialog("close");
					}
				},
				close: function () {
					$(this).dialog("close");
				}
			});

			$("#dialog-addArilux").i18n();
			$("#dialog-addArilux").dialog("open");
		}

		ReloadPiFace = function (idx, name) {
			$.post("reloadpiface.webem", { 'idx': idx }, function (data) {
				ShowNotify($.t('PiFace config reloaded!'), 2500);
			});
		}

		TellstickSettings = function (idx, name, repeats, repeatInterval) {
			$.idx = idx;
			cursordefault();
			var htmlcontent = '';
			htmlcontent = '<p><center><h2><span data-i18n="Device"></span>: ' + name + '</h2></center></p>\n';
			htmlcontent += $('#tellstick').html();
			$('#hardwarecontent').html(GetBackbuttonHTMLTable('ShowHardware') + htmlcontent);
			$('#hardwarecontent').i18n();

			$('#hardwarecontent #idx').val(idx);
			$("#hardwarecontent #tellstickSettingsTable #repeats").val(repeats);
			$("#hardwarecontent #tellstickSettingsTable #repeatInterval").val(repeatInterval);
		}

		TellstickApplySettings = function () {
			var repeats = parseInt($("#hardwarecontent #tellstickSettingsTable #repeats").val());
			if (repeats < 0)
				repeats = 0;
			if (repeats > 10)
				repeats = 10;
			var repeatInterval = parseInt($("#hardwarecontent #tellstickSettingsTable #repeatInterval").val());
			if (repeatInterval < 10)
				repeatInterval = 10;
			if (repeatInterval > 2000)
				repeatInterval = 2000;
			$.ajax({
				url: "json.htm?type=command&param=tellstickApplySettings" +
				"&idx=" + $.idx +
				"&repeats=" + repeats +
				"&repeatInterval=" + repeatInterval,
				async: false,
				dataType: 'json',
				success: function (data) {
					bootbox.alert($.t('Settings saved'));
				},
				error: function () {
					ShowNotify($.t('Failed saving settings'), 2500, true);
				}
			});
		}

		// Set while a hardware row is selected. Callers used to test this by looking
		// for the Update button's href attribute, which no longer exists.
		var bHardwareRowSelected = false;

		// The action buttons in this view are anchors without an href, which the browser
		// does not activate from the keyboard on its own. tabindex="0" in Hardware.html puts
		// them in the tab order and this maps Enter and Space onto their click handler.
		ActivateButtonOnKey = function (e) {
			if (e.key === "Enter" || e.key === " " || e.key === "Spacebar") {
				e.preventDefault();
				$(e.currentTarget).trigger("click");
			}
		}

		EnableUpdateAndDeleteButtons = function (enableFlag, onUpdate, onDelete) {
			var $update = $("#updelclr #hardwareupdate");
			var $delete = $("#updelclr #hardwaredelete");
			$update.off(".updelclr");
			$delete.off(".updelclr");
			bHardwareRowSelected = !!enableFlag;
			if (enableFlag){
				$update.on("click.updelclr", onUpdate);
				$delete.on("click.updelclr", onDelete);
				$update.show();
				$delete.show();
			}
			else {
				$update.hide();
				$delete.hide();
			}
		}

		EnableNetatmoLoginButton= function(enableFlag) {
			if (enableFlag) {
				$("#hardwarecontent #hardwareparamsnetatmo #netatmologin").attr("class", "btnstyle3");
				$("#hardwarecontent #hardwareparamsnetatmo #netatmologin").prop("disabled", false);
				$("#hardwarecontent #hardwareparamsnetatmo #netatmologinrequiredtext").show();
			}
			else {
				$("#hardwarecontent #hardwareparamsnetatmo #netatmologin").attr("class", "btnstyle3-dis");
				$("#hardwarecontent #hardwareparamsnetatmo #netatmologin").prop("disabled", true);
				$("#hardwarecontent #hardwareparamsnetatmo #netatmologinrequiredtext").hide();
			}
		}

		RefreshHardwareTable = function () {
			$('#modal').show();
			EnableUpdateAndDeleteButtons(false);

			var oTable = $('#hardwaretable').DataTable();
			oTable.clear().draw();

			$.ajax({
				url: "json.htm?type=command&param=gethardware",
				async: false,
				dataType: 'json',
				success: function (data) {

					if (typeof data.result != 'undefined') {
						$.each(data.result, function (i, item) {

							var HwTypeStrOrg = $.myglobals.HardwareTypesStr[item.Type];
							var HwTypeStr = HwTypeStrOrg;
							var hardwareSetupLink = '<a href="#/Hardware/' + item.idx + '" class="label label-info lcursor btn-link">' + $.t("Setup") + '</a>';

							if (typeof HwTypeStr == 'undefined') {
								HwTypeStr = "???? Unknown (NA/Not supported)";
							}

							var SerialName = "Unknown!?";
							var intport = 0;
							if ((HwTypeStr.indexOf("LAN") >= 0) || (HwTypeStr.indexOf("MySensors Gateway with MQTT") >= 0) || (HwTypeStr.indexOf("Domoticz") >= 0) || (HwTypeStr.indexOf("Harmony") >= 0) || (HwTypeStr.indexOf("Philips Hue") >= 0) || (HwTypeStr.indexOf("Daikin") >= 0)) {
								SerialName = item.Port;
							}
							else if ((item.Type == 7) || (item.Type == 11)) {
								SerialName = "USB";
							}
							else if ((item.Type == 14) || (item.Type == 25) || (item.Type == 28) || (item.Type == 30) || (item.Type == 34)) {
								SerialName = "WWW";
							}
							else if (item.Type == 23) {
								// Motherboard/System: show port for LHM mode, WWW for local
								SerialName = (item.Mode1 == 1) ? item.Port : "WWW";
							}
							else if ((item.Type == 15) || (item.Type == 26) || (item.Type == 27) || (item.Type == 51) || (item.Type == 54)) {
								SerialName = "";
							}
							else if ((item.Type == 16) || (item.Type == 32)) {
								SerialName = "GPIO";
							}
							else if (HwTypeStr.indexOf("Evohome") >= 0 && HwTypeStr.indexOf("script") >= 0) {
								SerialName = "Script";
							}
							else if (item.Type == 74) {
								intport = item.Port;
								SerialName = "";
							}
							else if (item.Type == 94) // For Python plugins show the actual plug description
							{
								HwTypeStr = eval('$("#' + item.Extra + '").text()')
								HwTypeStrOrg = "PLUGIN";
								intport = item.Port;
								SerialName = item.SerialPort;
							}
							else {
								SerialName = item.SerialPort;
								intport = jQuery.inArray(item.SerialPort, $scope.SerialPortStr);
							}

							var enabledstr = $.t("No");
							if (item.Enabled == "true") {
								enabledstr = $.t("Yes");
							}
							if (HwTypeStr.indexOf("RFXCOM") >= 0) {
								HwTypeStr += '<br>Version: ' + item.version;
								if (item.noiselvl != 0) {
									HwTypeStr += ', Noise: ' + item.noiselvl + ' dB';
								}
								if (HwTypeStr.indexOf("868") >= 0) {
									HwTypeStr += ' <span class="label label-info lcursor" onclick="EditRFXCOMMode868(' + item.idx + ',\'' + item.Name + '\',' + item.Mode1 + ',' + item.Mode2 + ',' + item.Mode3 + ',' + item.Mode4 + ',' + item.Mode5 + ',' + item.Mode6 + ');">' + $.t("Set Mode") + '</span>';
								}
								else {
									HwTypeStr += ' <span class="label label-info lcursor" onclick="EditRFXCOMMode(' + item.idx + ',\'' + item.Name + '\',' + item.Mode1 + ',' + item.Mode2 + ',' + item.Mode3 + ',' + item.Mode4 + ',' + item.Mode5 + ',' + item.Mode6 + ',\'' + item.Extra + '\'' + ',\'' + item.version + '\');">' + $.t("Set Mode") + '</span>';
								}
							}
							else if (HwTypeStr.indexOf("S0 Meter") >= 0) {
								HwTypeStr += ' <span class="label label-info lcursor" onclick="EditS0MeterType(' + item.idx + ',\'' + item.Name + '\',\'' + item.Extra + '\');">' + $.t("Set Mode") + '</span>';
							}
							else if (HwTypeStr.indexOf("Limitless") >= 0) {
								HwTypeStr += ' <span class="label label-info lcursor" onclick="EditLimitlessType(' + item.idx + ',\'' + item.Name + '\',' + item.Mode1 + ',' + item.Mode2 + ',' + item.Mode3 + ',' + item.Mode4 + ',' + item.Mode5 + ',' + item.Mode6 + ');">' + $.t("Set Mode") + '</span>';
							}
							else if (HwTypeStr.indexOf("OpenZWave") >= 0) {
								HwTypeStr += '<br>Version: ' + item.version;

								if (typeof item.NodesQueried != 'undefined') {
									var lblStatus = "label-info";
									if (item.NodesQueried != true) {
										lblStatus = "label-important";
									}
									HwTypeStr += ' <a href="#/Hardware/' + item.idx + '" class="label ' + lblStatus + ' btn-link">' + $.t("Setup") + '</a>';
								}
							}
							else if (item.Type === 128) { // Mitsubishi WF-RAC
								if (typeof item.version !== 'undefined' && item.version !== '') {
									HwTypeStr += '<br>Version: ' + item.version;
								}
							}
							else if (item.Type === 129) { // Matter
								if (typeof item.version !== 'undefined' && item.version !== '') {
									HwTypeStr += '<br>Version: ' + item.version;
									var lblStatus = item.Connected ? "label-info" : "label-important";
									HwTypeStr += ' <a href="#/Hardware/' + item.idx + '" class="label ' + lblStatus + ' btn-link">' + $.t("Setup") + '</a>';
								}
							}
							else if (HwTypeStr.indexOf("Enphase") >= 0) {
								HwTypeStr += '<br>Version: ' + item.version;
							}
							else if (HwTypeStr.indexOf("Alfen") >= 0) {
								HwTypeStr += '<br>Version: ' + item.version;
							}
							else if (HwTypeStr.indexOf("SolarEdge") >= 0) {
								if (typeof item.version !== 'undefined' && item.version !== '') {
									HwTypeStr += '<br>Version: ' + item.version;
								}
							}
							else if (HwTypeStr.indexOf("EnOcean") >= 0 && HwTypeStr.indexOf("(ESP3)") >= 0) {
								HwTypeStr += ' ' + hardwareSetupLink;
							}
							else if (HwTypeStr.indexOf("SBFSpot") >= 0) {
								HwTypeStr += ' <span class="label label-info lcursor" onclick="EditSBFSpot(' + item.idx + ',\'' + item.Name + '\',' + item.Mode1 + ',' + item.Mode2 + ',' + item.Mode3 + ',' + item.Mode4 + ',' + item.Mode5 + ',' + item.Mode6 + ');">' + $.t("Setup") + '</span>';
							}
							else if (HwTypeStr.indexOf("MySensors") >= 0) {
								HwTypeStr += '<br>Version: ' + item.version;
								HwTypeStr += ' ' + hardwareSetupLink;
							}
							else if (HwTypeStr.indexOf("OpenTherm") >= 0) {
								HwTypeStr += '<br>Version: ' + item.version;
								HwTypeStr += ' <span class="label label-info lcursor" onclick="EditOpenTherm(' + item.idx + ',\'' + item.Name + '\',' + item.Mode1 + ',' + item.Mode2 + ',' + item.Mode3 + ',' + item.Mode4 + ',' + item.Mode5 + ',' + item.Mode6 + ');">' + $.t("Setup") + '</span>';
							}
							else if (HwTypeStr.indexOf("Wake-on-LAN") >= 0) {
								HwTypeStr += ' ' + hardwareSetupLink;
							}
							else if (HwTypeStr.indexOf("System Alive") >= 0) {
								HwTypeStr += ' ' + hardwareSetupLink;
							}
							else if (HwTypeStr.indexOf("Kodi Media") >= 0) {
								HwTypeStr += ' ' + hardwareSetupLink;
							}
							else if (HwTypeStr.indexOf("Panasonic") >= 0) {
								HwTypeStr += ' ' + hardwareSetupLink;
							}
							else if (HwTypeStr.indexOf("BleBox") >= 0) {
								HwTypeStr += ' ' + hardwareSetupLink;
							}
							else if (HwTypeStr.indexOf("Shelly devices") >= 0) {
								HwTypeStr += ' ' + hardwareSetupLink;
							}
							else if (HwTypeStr.indexOf("MQTT Client") >= 0) {
								HwTypeStr += ' ' + hardwareSetupLink;
							}
							else if (HwTypeStr.indexOf("MQTT Auto") >= 0) {
								HwTypeStr += ' ' + hardwareSetupLink;
							}
							else if (HwTypeStr.indexOf("Logitech Media Server") >= 0) {
								HwTypeStr += ' <span class="label label-info lcursor" onclick="EditLMS(' + item.idx + ',\'' + item.Name + '\',' + item.Mode1 + ',' + item.Mode2 + ',' + item.Mode3 + ',' + item.Mode4 + ',' + item.Mode5 + ',' + item.Mode6 + ');">' + $.t("Setup") + '</span>';
							}
							else if (HwTypeStr.indexOf("HEOS by DENON") >= 0) {
								HwTypeStr += ' <span class="label label-info lcursor" onclick="EditHEOS by DENON(' + item.idx + ',\'' + item.Name + '\',' + item.Mode1 + ',' + item.Mode2 + ',' + item.Mode3 + ',' + item.Mode4 + ',' + item.Mode5 + ',' + item.Mode6 + ');">' + $.t("Setup") + '</span>';
							}
							else if (HwTypeStr.indexOf("Dummy") >= 0) {
								HwTypeStr += ' <span class="label label-info lcursor" onclick="CreateDummySensors(' + item.idx + ',\'' + item.Name + '\');">' + $.t("Create Virtual Sensors") + '</span>';
							}
							else if (HwTypeStr.indexOf("YeeLight") >= 0) {
								HwTypeStr += ' <span class="label label-info lcursor" onclick="AddYeeLight(' + item.idx + ',\'' + item.Name + '\');">' + $.t("Add Light") + '</span>';
							}
							else if (HwTypeStr.indexOf("PiFace") >= 0) {
								HwTypeStr += ' <span class="label label-info lcursor" onclick="ReloadPiFace(' + item.idx + ',\'' + item.Name + '\');">' + $.t("Reload") + '</span>';
							}
							else if (HwTypeStr.indexOf("HTTP/HTTPS") >= 0) {
								HwTypeStr += ' <span class="label label-info lcursor" onclick="CreateDummySensors(' + item.idx + ',\'' + item.Name + '\');">' + $.t("Create Virtual Sensors") + '</span>';
							}
							else if (HwTypeStr.indexOf("RFLink") >= 0) {
								HwTypeStr += '<br>Version: ' + item.version;
								HwTypeStr += ' <span class="label label-info lcursor" onclick="CreateRFLinkDevices(' + item.idx + ',\'' + item.Name + '\');">' + $.t("Create RFLink Devices") + '</span>';
							}
							else if (HwTypeStr.indexOf("Evohome") >= 0) {
								if (HwTypeStr.indexOf("script") >= 0 || HwTypeStr.indexOf("Web") >= 0)
									HwTypeStr += ' <span class="label label-info lcursor" onclick="CreateEvohomeSensors(' + item.idx + ',\'' + item.Name + '\');">' + $.t("Create Devices") + '</span>';
								else {
									HwTypeStr += ' <span class="label label-info lcursor" onclick="BindEvohome(' + item.idx + ',\'' + item.Name + '\',\'Relay\');">Bind Relay</span>';
									HwTypeStr += ' <span class="label label-info lcursor" onclick="BindEvohome(' + item.idx + ',\'' + item.Name + '\',\'OutdoorSensor\');">Outdoor Sensor</span>';
									HwTypeStr += ' <span class="label label-info lcursor" onclick="BindEvohome(' + item.idx + ',\'' + item.Name + '\',\'AllSensors\');">All Sensors</span>';
									HwTypeStr += ' <span class="label label-info lcursor" onclick="BindEvohome(' + item.idx + ',\'' + item.Name + '\',\'ZoneSensor\');">Bind Temp Sensor</span>';
								}
							}
							else if (HwTypeStr.indexOf("Rego 6XX") >= 0) {
								HwTypeStr += '<br>Type: ';
								if (item.Mode1 == "0") {
									HwTypeStr += '600-635, 637 single language';
								}
								else if (item.Mode1 == "1") {
									HwTypeStr += '636';
								}
								else if (item.Mode1 == "2") {
									HwTypeStr += '637 multi language';
								}
								HwTypeStr += ' <span class="label label-info lcursor" onclick="EditRego6XXType(' + item.idx + ',\'' + item.Name + '\',' + item.Mode1 + ',' + item.Mode2 + ',' + item.Mode3 + ',' + item.Mode4 + ',' + item.Mode5 + ',' + item.Mode6 + ');">Change Type</span>';
							}
							else if (HwTypeStr.indexOf("CurrentCost Meter USB") >= 0) {
								HwTypeStr += ' <span class="label label-info lcursor" onclick="EditCCUSB(' + item.idx + ',\'' + item.Name + '\',\'' + item.Mode1 + '\');">' + $.t("Set Mode") + '</span>';
							}
							else if (HwTypeStr.indexOf("Tellstick") >= 0) {
								HwTypeStr += ' <span class="label label-info lcursor" onclick="TellstickSettings(' + item.idx + ',\'' + item.Name + '\',' + item.Mode1 + ',' + item.Mode2 + ');">' + $.t("Settings") + '</span>';
							}
							else if (HwTypeStr.indexOf("Arilux AL-LC0x") >= 0) {
								HwTypeStr += ' <span class="label label-info lcursor" onclick="AddArilux(' + item.idx + ',\'' + item.Name + '\');">' + $.t("Add Light") + '</span>';
							}

							var sDataTimeout = "";
							if (item.DataTimeout == 0) {
								sDataTimeout = $.t("Disabled");
							}
							else if (item.DataTimeout < 60) {
								sDataTimeout = item.DataTimeout + " " + $.t("Seconds");
							}
							else if (item.DataTimeout < 3600) {
								var minutes = item.DataTimeout / 60;
								if (minutes == 1) {
									sDataTimeout = minutes + " " + $.t("Minute");
								}
								else {
									sDataTimeout = minutes + " " + $.t("Minutes");
								}
							}
							else if (item.DataTimeout <= 86400) {
								var hours = item.DataTimeout / 3600;
								if (hours == 1) {
									sDataTimeout = hours + " " + $.t("Hour");
								}
								else {
									sDataTimeout = hours + " " + $.t("Hours");
								}
							}
							else {
								var days = item.DataTimeout / 86400;
								if (days == 1) {
									sDataTimeout = days + " " + $.t("Day");
								}
								else {
									sDataTimeout = days + " " + $.t("Days");
								}
							}

							var dispAddress = item.Address;
							if ((item.Type == 13) || (item.Type == 71) || (item.Type == 85) || (item.Type == 96)) {
								dispAddress = "I2C";
							}
							else if (item.Type == 93 || item.Type == 109) {
								dispAddress = "I2C-" + dispAddress;
							}

							oTable.row.add({
								"DT_RowId": item.idx,
								"Username": item.Username,
								"Password": item.Password,
								"Extra": item.Extra,
								"Enabled": item.Enabled,
								"Name": item.Name,
								"Mode1": item.Mode1,
								"Mode2": item.Mode2,
								"Mode3": item.Mode3,
								"Mode4": item.Mode4,
								"Mode5": item.Mode5,
								"Mode6": item.Mode6,
								"Type": HwTypeStrOrg,
								"IntPort": intport,
								"Address": item.Address,
								"Port": SerialName,
								"DataTimeout": item.DataTimeout,
								"LogLevel": item.LogLevel,
								"0": item.idx,
								"1": item.Name,
								"2": enabledstr,
								"3": HwTypeStr,
								"4": dispAddress,
								"5": SerialName,
								"6": sDataTimeout
							}).draw();
						});
					}
				}
			});

			/* Add a click handler to the rows - this could be used as a callback */
			$("#hardwaretable tbody").off();
			$("#hardwaretable tbody").on('click', 'tr', function () {
				if ($(this).hasClass('row_selected')) {
					$(this).removeClass('row_selected');
					EnableUpdateAndDeleteButtons(false);
				}
				else {
					var oTable = $('#hardwaretable').DataTable();
					oTable.$('tr.row_selected').removeClass('row_selected');
					$(this).addClass('row_selected');
					var anSelected = fnGetSelected(oTable);
					if (anSelected.length !== 0) {
						var data = oTable.row(anSelected[0]).data();
						var idx = data["DT_RowId"];
						if (data["Type"] != "PLUGIN") {
							// gethardware sends these through atoi() for every non-plugin type
							// (main/WebServerCmds.cpp), so they are already numbers here, which
							// UpdateHardware() relies on (Netatmo tests Mode1 for truthiness).
							EnableUpdateAndDeleteButtons(
								true,
								function () {
									UpdateHardware(idx, data["Mode1"], data["Mode2"], data["Mode3"],
										data["Mode4"], data["Mode5"], data["Mode6"]);
								},
								function () { DeleteHardware(idx); }
							);
						}
						else {
							// For plugins, UpdateHardware() reads every Mode value from the form
							// fields, so the Mode1..Mode6 arguments are unused here. Pass only idx.
							EnableUpdateAndDeleteButtons(
								true,
								function () { UpdateHardware(idx); },
								function () { DeleteHardware(idx); }
							);
						}
						$("#hardwarecontent #hardwareparamstable #hardwarename").val(data["Name"]);
						if (data["Type"] != "PLUGIN")
							$("#hardwarecontent #hardwareparamstable #combotype").val(jQuery.inArray(data["Type"], $.myglobals.HardwareTypesStr));
						else
							$("#hardwarecontent #hardwareparamstable #combotype").val(data["Extra"]);
						if (data["Type"].indexOf("I2C ") >= 0) {
							$("#hardwarecontent #hardwareparamstable #combotype").val(1000);
						}

						$.devExtra = data["Extra"];

						// Handle plugins 1st because all the text indexof logic below will have unpredictable impacts for plugins
						// Handle plugins generically. If the plugin requires a data field it will have been created on page load.
						if (data["Type"] == "PLUGIN") {
							$('#hardwarecontent #hardwareparamstable #enabled').prop('checked', (data["Enabled"] == "true"));
							$('#hardwarecontent #hardwareparamstable #combodatatimeout').val(data["DataTimeout"]);
							$("#hardwarecontent #divpythonplugin #" + data["Extra"] + " #Username").val(data["Username"]);
							$("#hardwarecontent #divpythonplugin #" + data["Extra"] + " #Password").val(data["Password"]);
							$("#hardwarecontent #divpythonplugin #" + data["Extra"] + " #Address").val(data["Address"])
							$("#hardwarecontent #divpythonplugin #" + data["Extra"] + " #Port").val(data["IntPort"]);
							$("#hardwarecontent #divpythonplugin #" + data["Extra"] + " #SerialPort").val(data["Port"]);
							$("#hardwarecontent #divpythonplugin #" + data["Extra"] + " #Mode1").val(data["Mode1"]);
							$("#hardwarecontent #divpythonplugin #" + data["Extra"] + " #Mode2").val(data["Mode2"]);
							$("#hardwarecontent #divpythonplugin #" + data["Extra"] + " #Mode3").val(data["Mode3"]);
							$("#hardwarecontent #divpythonplugin #" + data["Extra"] + " #Mode4").val(data["Mode4"]);
							$("#hardwarecontent #divpythonplugin #" + data["Extra"] + " #Mode5").val(data["Mode5"]);
							$("#hardwarecontent #divpythonplugin #" + data["Extra"] + " #Mode6").val(data["Mode6"]);
							$("#hardwarecontent #divpythonplugin #" + data["Extra"] + " #Extra").val(data["Extra"]);
							UpdateHardwareParamControls();
							// Fetch Settings from API (not available in DataTable row data)
							// and restore after widgets are initialized
							var pluginIdx = idx;
							var pluginExtra = data["Extra"];
							$.ajax({
								url: "json.htm?type=command&param=gethardware",
								async: false,
								dataType: 'json',
								success: function (hwData) {
									if (!hwData.result) return;
									var hwEntry = hwData.result.find(function (h) { return h.idx == pluginIdx; });
									if (!hwEntry || !hwEntry.Settings || typeof hwEntry.Settings !== "object") return;
									var $visibleTable = $("#hardwarecontent #divpythonplugin #" + pluginExtra).filter(":visible").first();
									if ($visibleTable.length === 0)
										$visibleTable = $("#hardwarecontent #divpythonplugin #" + pluginExtra).first();
									$.each(hwEntry.Settings, function (key, value) {
										var $field = $visibleTable.find("#" + key);
										if ($field.length === 0)
											return;
										if ($field.is(":checkbox")) {
											$field.prop("checked", value === "true");
										} else if ($field.hasClass("slider-value")) {
											$field.val(value);
											var $slider = $field.prev().find(".dimslider");
											if ($slider.length > 0 && $slider.data("ui-slider")) {
												$slider.slider("value", parseInt(value));
											}
											$visibleTable.find("#sliderval_" + key).text(value);
										} else {
											$field.val(value);
										}
									});
									// Mark stored password fields so the user sees they are set and can leave
									// them blank to keep, and so required-validation does not force re-entry.
									if (hwEntry.SettingsPwdSet && typeof hwEntry.SettingsPwdSet === "object") {
										$.each(hwEntry.SettingsPwdSet, function (key, isSet) {
											if (!isSet) return;
											var $pf = $visibleTable.find("#" + key);
											if ($pf.length === 0) return;
											// Fixed-length dots (not the real length): language-neutral "a secret is
											// stored" affordance. Placeholder only, never a value, so it is never submitted.
											$pf.attr("placeholder", "••••••••");
											$pf.attr("data-haspwd", "true");
										});
									}
									// Trigger change events to re-evaluate conditional visibility
									$visibleTable.find("select, input").trigger("change");
								}
							});
							$('#hardwarecontent #hardwareparamstable #loglevelInfo').prop('checked', ((data["LogLevel"] & 1)!=0));
							$('#hardwarecontent #hardwareparamstable #loglevelStatus').prop('checked', ((data["LogLevel"] & 2)!=0));
							$('#hardwarecontent #hardwareparamstable #loglevelError').prop('checked', ((data["LogLevel"] & 4)!=0));
							return;
						}

						UpdateHardwareParamControls();

						$("#hardwarecontent #divlogin #password").removeAttr("placeholder");
						$('#hardwarecontent #hardwareparamstable #enabled').prop('checked', (data["Enabled"] == "true"));
						$('#hardwarecontent #hardwareparamstable #loglevelInfo').prop('checked', ((data["LogLevel"] & 1)!=0));
						$('#hardwarecontent #hardwareparamstable #loglevelStatus').prop('checked', ((data["LogLevel"] & 2)!=0));
						$('#hardwarecontent #hardwareparamstable #loglevelError').prop('checked', ((data["LogLevel"] & 4)!=0));
						$('#hardwarecontent #hardwareparamstable #combodatatimeout').val(data["DataTimeout"]);

						if($scope.calledFetch)
							extraHWInitParams(data);
						if (
							(data["Type"].indexOf("TE923") >= 0) ||
							(data["Type"].indexOf("Volcraft") >= 0) ||
							(data["Type"].indexOf("Dummy") >= 0) ||
							(data["Type"].indexOf("System Alive") >= 0) ||
							(data["Type"].indexOf("PiFace") >= 0) ||
							(data["Type"].indexOf("Tellstick") >= 0) ||
							(data["Type"].indexOf("Yeelight") >= 0) ||
							(data["Type"].indexOf("Arilux AL-LC0x") >= 0) ||
							(data["Type"].indexOf("Open-Meteo") >= 0)
						) {
							//nothing to be set
						}
						else if (data["Type"].indexOf("1-Wire") >= 0) {
							$("#hardwarecontent #hardwareparams1wire #owfspath").val(data["Extra"]);
							$("#hardwarecontent #hardwareparams1wire #OneWireSensorPollPeriod").val(data["Mode1"]);
							$("#hardwarecontent #hardwareparams1wire #OneWireSwitchPollPeriod").val(data["Mode2"]);
						}
						else if (data["Type"].indexOf("I2C ") >= 0) {
							$("#hardwareparamsi2clocal #comboi2clocal").val(jQuery.inArray(data["Type"], $.myglobals.HardwareI2CStr));
							$("#hardwareparamsi2clocal #i2cpath").val(data["Port"]);
							if (data["Type"].indexOf("I2C sensor PIO 8bit expander PCF8574") >= 0) {
								$("#hardwareparami2caddress #i2caddress").val(data["Address"]);
								$("#hardwareparami2cinvert #i2cinvert").prop("checked", data["Mode1"] == 1);
							}
							else if (data["Type"].indexOf("I2C sensor GPIO 16bit expander MCP23017") >= 0) {
								$("#hardwareparami2caddress #i2caddress").val(data["Address"]);
								$("#hardwareparami2cinvert #i2cinvert").prop("checked", data["Mode1"] == 1);
							}
						}
						else if ((data["Type"].indexOf("GPIO") >= 0) && (data["Type"].indexOf("sysfs GPIO") == -1)) {
							$("#hardwareparamsgpio #gpiodebounce").val(data["Mode1"]);
							$("#hardwareparamsgpio #gpioperiod").val(data["Mode2"]);
							$("#hardwareparamsgpio #gpiopollinterval").val(data["Mode3"]);
						}
						else if (data["Type"].indexOf("sysfs GPIO") >= 0) {
							$("#hardwarecontent #hardwareparamssysfsgpio #sysfsautoconfigure").prop("checked", data["Mode1"] == 1);
							$("#hardwarecontent #hardwareparamssysfsgpio #sysfsdebounce").val(data["Mode2"]);
						}
						else if (data["Type"].indexOf("USB") >= 0 || data["Type"] == "Teleinfo EDF") {
							// The port this is set to may not be there to be listed just now, or may be one
							// which we don't list. Offer it all the same: with none selected, saving sends
							// an empty port, which the server either stores or refuses without saying so.
							var serialCombo = $("#hardwarecontent #hardwareparamsserial #comboserialport");
							var serialValue = data["IntPort"];
							serialCombo.find("option.missingport").remove();
							if (serialValue < 0 && data["Port"]) {
								serialValue = "missing";
								serialCombo.append($('<option />').addClass("missingport").attr('value', serialValue).text(data["Port"]));
							}
							serialCombo.val(serialValue);
							if (data["Type"].indexOf("Evohome") >= 0) {
								$("#hardwarecontent #divevohome #combobaudrateevohome").val(data["Mode1"]);
								$("#hardwarecontent #divevohome #controllerid").val(data["Extra"]);
							}
							if (data["Type"].indexOf("MySensors") >= 0) {
								$("#hardwarecontent #divbaudratemysensors #combobaudrate").val(data["Mode1"]);
							}
							if (data["Type"].indexOf("P1 Smart Meter") >= 0) {
								$("#hardwarecontent #divbaudratep1 #combobaudratep1").val(data["Mode1"]);
								$("#hardwarecontent #divcrcp1 #disablecrcp1").prop("checked", data["Mode2"] == 0);
								var pollInterval = parseInt(data["Mode3"]);
								if (pollInterval==0)
									pollInterval=5;
								$("#hardwarecontent #hardwareparamsratelimitp1 #ratelimitp1").val(pollInterval);
								$("#hardwarecontent #divkeyp1p1 #decryptionkey").val(data["Password"]);
								if (data["Mode1"] == 0) {
									$("#hardwarecontent #divcrcp1").hide();
								}
								else {
									$("#hardwarecontent #divcrcp1").show();
								}
							}
							else if (data["Type"].indexOf("Teleinfo EDF") >= 0) {
								$("#hardwarecontent #divbaudrateteleinfo #combobaudrateteleinfo").val(data["Mode1"]);
								$("#hardwarecontent #divcrcp1 #disablecrcp1").prop("checked", data["Mode2"] == 0);
								$("#hardwarecontent #hardwareparamsratelimitp1 #ratelimitp1").val(data["Mode3"]);
								if (data["Mode1"] == 0) {
									$("#hardwarecontent #divcrcp1").hide();
								}
								else {
									$("#hardwarecontent #divcrcp1").show();
								}
							}
							else if (data["Type"].indexOf("USBtin") >= 0) {
								//$("#hardwarecontent #divusbtin #combotypecanusbtin").val( data["Mode1"] );
								$("#hardwarecontent #divusbtin #activateMultiblocV8").prop("checked", (data["Mode1"] &0x01) > 0 );
								$("#hardwarecontent #divusbtin #activateCanFree").prop("checked", (data["Mode1"] &0x02) > 0 );
								$("#hardwarecontent #divusbtin #combodebugusbtin").val( data["Mode2"] );

							} else if (data["Type"].indexOf("Denkovi") >= 0) {
								$("#hardwarecontent #divmodeldenkoviusbdevices #combomodeldenkoviusbdevices").val(data["Mode1"]);
							} else if (data["Type"].indexOf("EnOcean") >= 0 && data["Type"].indexOf("(ESP3)") >= 0) {
								$("#hardwarecontent #divenocean #usebaseid").prop("checked", data["Mode1"] > 0 );
							}
						}
						else if ((((data["Type"].indexOf("LAN") >= 0) || (data["Type"].indexOf("Eco Devices") >= 0) || data["Type"].indexOf("MySensors Gateway with MQTT") >= 0 || data["Type"].indexOf("RFLink Gateway MQTT") >= 0) &&
						 		(data["Type"].indexOf("YouLess") == -1) && (data["Type"].indexOf("Denkovi") == -1) && (data["Type"].indexOf("Relay-Net") == -1) && (data["Type"].indexOf("Satel Integra") == -1) && (data["Type"].indexOf("eHouse") == -1) &&
								(data["Type"].indexOf("MyHome OpenWebNet with LAN interface") == -1)) || (data["Type"].indexOf("Domoticz") >= 0) || (data["Type"].indexOf("Harmony") >= 0)) {

							$("#hardwarecontent #hardwareparamsremote #tcpaddress").val(data["Address"]);
							$("#hardwarecontent #hardwareparamsremote #tcpport").val(data["Port"]);
							if (data["Type"].indexOf("P1 Smart Meter") >= 0) {
								$("#hardwarecontent #divcrcp1 #disablecrcp1").prop("checked", data["Mode2"] == 0);
								var pollInterval = parseInt(data["Mode3"]);
								if (pollInterval==0)
									pollInterval=5;
								$("#hardwarecontent #hardwareparamsratelimitp1 #ratelimitp1").val(pollInterval);
								$("#hardwarecontent #divkeyp1p1 #decryptionkey").val(data["Password"]);
							}
							else if (data["Type"].indexOf("Teleinfo EDF") >= 0 ) {
								$("#hardwarecontent #divcrcp1 #disablecrcp1").prop("checked", data["Mode2"] == 0);
								$("#hardwarecontent #hardwareparamsratelimitp1 #ratelimitp1").val(data["Mode3"]);
							}
							else if (data["Type"].indexOf("Eco Devices") >= 0) {
								$("#hardwarecontent #divmodelecodevices #combomodelecodevices").val(data["Mode1"]);
								$("#hardwarecontent #hardwareparamsratelimitp1 #ratelimitp1").val(data["Mode2"]);
							}
							else if (data["Type"].indexOf("Evohome") >= 0) {
								$("#hardwarecontent #divevohometcp #controlleridevohometcp").val(data["Extra"]);
							}
							else if (data["Type"].indexOf("Enphase") >= 0) {
								var pollInterval = parseInt(data["Mode1"]);
								if (pollInterval<5)
									pollInterval=30;
								if (pollInterval>120)
									pollInterval=120;
								$("#hardwarecontent #divenphase #pollinterval").val(pollInterval);
								$("#hardwarecontent #divenphase #readinverters").prop('checked', parseInt(data["Mode2"]) != 0);
								$("#hardwarecontent #divenphase #dontreadmeteredvalues").prop('checked', parseInt(data["Mode3"]) != 0);
								$("#hardwarecontent #divenphase #siteid").val(data["Extra"]);
								$("#hardwarecontent #divenphase #inverterdetails").val(parseInt(data["Mode4"]));
							}
						}
						else if (
							(((data["Type"].indexOf("LAN") >= 0) || data["Type"].indexOf("MySensors Gateway with MQTT") >= 0) && (data["Type"].indexOf("YouLess") >= 0)) ||
							(data["Type"].indexOf("Domoticz") >= 0) ||
							(data["Type"].indexOf("Denkovi") >= 0) ||
							(data["Type"].indexOf("Relay-Net") >= 0) ||
							(data["Type"].indexOf("Satel Integra") >= 0) ||
							(data["Type"].indexOf("eHouse") >= 0) ||
							(data["Type"].indexOf("Logitech Media Server") >= 0) ||
							(data["Type"].indexOf("HEOS by DENON") >= 0) ||
							(data["Type"].indexOf("Xiaomi Gateway") >= 0) ||
							(data["Type"].indexOf("MyHome OpenWebNet with LAN interface") >= 0)
							) {
							$("#hardwarecontent #hardwareparamsremote #tcpaddress").val(data["Address"]);
							$("#hardwarecontent #hardwareparamsremote #tcpport").val(data["Port"]);
							$("#hardwarecontent #hardwareparamslogin #password").val(data["Password"]);

							if (data["Type"].indexOf("Satel Integra") >= 0) {
								$("#hardwarecontent #hardwareparamspollinterval #pollinterval").val(data["Mode1"]);
							}
							else if (data["Type"].indexOf("MyHome OpenWebNet with LAN interface") >= 0) {
								var RateLimit = parseInt(data["Mode1"]);
								if (RateLimit && (RateLimit < 300)) {
									RateLimit = 300;
								}
								$("#hardwarecontent #hardwareparamsratelimitp1 #ratelimitp1").val(RateLimit);

								var ensynchro = parseInt(data["Mode2"]);
								if (ensynchro && (ensynchro < 5)) {
									ensynchro = 5;
								}
								$("#hardwarecontent #hardwareparamsensynchro #ensynchro").val(ensynchro);
								$("#hardwarecontent #ownsetpointmethod").val(parseInt(data["Mode3"]) === 7 ? "7" : "0");
							}
							else if (data["Type"].indexOf("eHouse") >= 0) {
								$("#hardwarecontent #hardwareparamspollinterval #pollinterval").val(data["Mode1"]);
					 			$('#hardwarecontent #hardwareparamsehouse #ehouseautodiscovery').prop("checked",data["Mode2"] == 1);
								$('#hardwarecontent #hardwareparamsehouse #ehouseaddalarmin').prop("checked",data["Mode3"] == 1);
								$('#hardwarecontent #hardwareparamsehouse #ehouseprodiscovery').prop("checked",data["Mode4"] == 1);
								$('#hardwarecontent #hardwareparamsehouse #ehouseopts').val(data["Mode5"]);
								$('#hardwarecontent #hardwareparamsehouse #ehouseopts2').val(data["Mode6"]);
							}
							else if (data["Type"].indexOf("Relay-Net") >= 0) {
								$("#hardwarecontent #hardwareparamsrelaynet #relaynetpollinputs").prop("checked", data["Mode1"] == 1);
								$("#hardwarecontent #hardwareparamsrelaynet #relaynetpollrelays").prop("checked", data["Mode2"] == 1);
								$("#hardwarecontent #hardwareparamsrelaynet #relaynetpollinterval").val(data["Mode3"]);
								$("#hardwarecontent #hardwareparamsrelaynet #relaynetinputcount").val(data["Mode4"]);
								$("#hardwarecontent #hardwareparamsrelaynet #relaynetrelaycount").val(data["Mode5"]);
							}
							else if (data["Type"].indexOf("Denkovi") >= 0) {
								$("#hardwarecontent #hardwareparamspollinterval #pollinterval").val(data["Mode1"]);
								if (data["Type"].indexOf("Modules with LAN (HTTP)") >= 0)
									$("#hardwarecontent #divmodeldenkovidevices #combomodeldenkovidevices").val(data["Mode2"]);
								else if (data["Type"].indexOf("Modules with LAN (TCP)") >= 0) {
									$("#hardwarecontent #divmodeldenkovitcpdevices #combomodeldenkovitcpdevices").val(data["Mode2"]);
									if(data["Mode2"] == "1"){
										$("#hardwarecontent #hardwareparamsmodeldenkovitcpdevices #lbldenkovislaveid").show();
										$("#hardwarecontent #hardwareparamsmodeldenkovitcpdevices #denkovislaveid").show();
										$("#hardwarecontent #hardwareparamsmodeldenkovitcpdevices #denkovislaveid").val(data["Mode3"]);
									} else {
										$("#hardwarecontent #hardwareparamsmodeldenkovitcpdevices #lbldenkovislaveid").hide();
										$("#hardwarecontent #hardwareparamsmodeldenkovitcpdevices #denkovislaveid").hide();
									}
								}
							}
						}
						else if (data["Type"].indexOf("Motherboard") >= 0) {
							$("#hardwarecontent #divmotherboardmode #combomotherboardmode").val(data["Mode1"]);
							$("#hardwarecontent #divlhmextendedsensors #combolhmextendedsensors").val(data["Mode2"]);
							if (data["Mode1"] == 1) {
								$("#hardwarecontent #hardwareparamsremote #tcpaddress").val(data["Address"]);
								$("#hardwarecontent #hardwareparamsremote #tcpport").val(data["Port"]);
								$("#hardwarecontent #divlogin #username").val(data["Username"]);
								$("#hardwarecontent #divlogin #password").val(data["Password"]);
							}
							$("#hardwarecontent #divmotherboardmode #combomotherboardmode").trigger("change");
						}
						else if ((data["Type"].indexOf("Underground") >= 0) || (data["Type"].indexOf("DarkSky") >= 0) || (data["Type"].indexOf("Visual Crossing") >= 0) || (data["Type"].indexOf("AccuWeather") >= 0)) {
							$("#hardwarecontent #hardwareparamsunderground #apikey").val(data["Username"]);
							$("#hardwarecontent #hardwareparamsunderground #location").val(data["Password"]);
						}
						else if ((data["Type"].indexOf("Meteorologisk") >= 0)) {
							$("#hardwarecontent #hardwareparamsmeteorologisk #location").val(data["Password"]);
						}
						else if (data["Type"].indexOf("Open Weather Map") >= 0) {
							$("#hardwarecontent #hardwareparamsopenweathermap #apikey").val(data["Username"]);
							$("#hardwarecontent #hardwareparamsopenweathermap #location").val(data["Password"]);
							$("#hardwarecontent #hardwareparamsopenweathermap #adddayforecast").prop("checked", data["Mode1"] == 1);
							$("#hardwarecontent #hardwareparamsopenweathermap #addhourforecast").prop("checked", data["Mode2"] == 1);
							$("#hardwarecontent #hardwareparamsopenweathermap #adddescdev").prop("checked", data["Mode3"] == 1);
							$("#hardwarecontent #hardwareparamsopenweathermap #useowmforecast").prop("checked", data["Mode4"] == 1);
							$("#hardwarecontent #divopenweathermap #comboapiversion").val(data["Mode5"]);
						}
						else if (data["Type"].indexOf("Buienradar") >= 0) {
							var timeframe = parseInt(data["Mode1"]);
							var threshold = parseInt(data["Mode2"]);
							if (timeframe == 0) timeframe = 15;
							if (threshold == 0) threshold = 25;
							$("#hardwarecontent #divbuienradar #timeframe").val(timeframe);
							$("#hardwarecontent #divbuienradar #threshold").val(threshold);
							$("#hardwarecontent #divbuienradar #location").val(data["Password"]);
						}
						else if ((data["Type"].indexOf("HTTP/HTTPS") >= 0)) {
							$("#hardwarecontent #hardwareparamshttp #url").val(data["Address"]);
							var tmp = data["Extra"];
							var tmparray = tmp.split("|");
							if (tmparray.length >= 4) {
								$("#hardwarecontent #hardwareparamshttp #script").val(atob(tmparray[0]));
								$("#hardwarecontent #hardwareparamshttp #combomethod").val(atob(tmparray[1]));
								$("#hardwarecontent #hardwareparamshttp #contenttype").val(atob(tmparray[2]));
								$("#hardwarecontent #hardwareparamshttp #headers").val(atob(tmparray[3]));
								if (tmparray.length >= 5) {
									$("#hardwarecontent #hardwareparamshttp #postdata").val(atob(tmparray[4]));
								}
								if (atob(tmparray[1]) == 1) {
									$("#hardwarecontent #hardwareparamshttp #divpostdatalabel").show();
									$("#hardwarecontent #hardwareparamshttp #divpostdatatextarea").show();
								}
								else {
									$("#hardwarecontent #hardwareparamshttp #divpostdatalabel").hide();
									$("#hardwarecontent #hardwareparamshttp #divpostdatatextarea").hide();
								}
							}
							$("#hardwarecontent #hardwareparamshttp #refresh").val(data["IntPort"]);
						}
						else if (data["Type"].indexOf("SBFSpot") >= 0) {
							$("#hardwarecontent #hardwareparamslocation #location").val(data["Username"]);
						}
						else if (data["Type"].indexOf("SolarEdge via") >= 0) {
							$("#hardwarecontent #hardwareparamssolaredgeapi #apikey").val(data["Username"]);
							$("#hardwarecontent #hardwareparamssolaredgeapi #webpassword").val(data["Password"]);
							$("#hardwarecontent #hardwareparamssolaredgeapi #polloptimizers").prop('checked', parseInt(data["Mode1"]) != 0);
							$("#hardwarecontent #hardwareparamssolaredgeapi #solaredgepollinterval").val(parseInt(data["Mode2"]) > 0 ? parseInt(data["Mode2"]) : 15);
							var extra = data["Extra"] || "";
							var parts = extra.split("|");
							if (parts.length >= 1) {
								$("#hardwarecontent #hardwareparamssolaredgeapi #webusername").val(parts[0]);
							}
							if (parts.length >= 2) {
								$("#hardwarecontent #hardwareparamssolaredgeapi #siteid").val(parts[1]);
							}
							if (parts.length >= 3 && parts[2] !== "") {
								$("#hardwarecontent #hardwareparamssolaredgeapi #oauthclientid").val(atob(parts[2]));
							}
							if (parts.length >= 4 && parts[3] !== "") {
								$("#hardwarecontent #hardwareparamssolaredgeapi #oauthclientsecret").val(atob(parts[3]));
							}
							// parts[4] (the one-time authorization code) is intentionally never restored here:
							// it's cleared server-side once exchanged, and left blank means "already authorized".
						}
						else if (data["Type"].indexOf("Nest Th") >= 0 && data["Type"].indexOf("OAuth") >= 0) {
							$("#hardwarecontent #hardwareparamsnestoauthapi #apikey").val(data["Username"]);

							var tmp = data["Extra"];
							var tmparray = tmp.split("|");
							if (tmparray.length == 3) {
								$("#hardwarecontent #divnestoauthapi #productid").val(atob(tmparray[0]));
								$("#hardwarecontent #divnestoauthapi #productsecret").val(atob(tmparray[1]));
								$("#hardwarecontent #divnestoauthapi #productpin").val(atob(tmparray[2]));
							}
						}
						else if (data["Type"].indexOf("Toon") >= 0) {
							$("#hardwarecontent #hardwareparamsenecotoon #agreement").val(data["Mode1"]);
						}
						else if (data["Type"].indexOf("Tesla") >= 0) {
							var tmp = data["Extra"];
							var tmparray = tmp.split("|");
							if (tmparray.length >= 1) {
								$("#hardwarecontent #hardwareparamstesla #vinnr").val(tmparray[0]);
								if (tmparray.length >= 2) {
									$("#hardwarecontent #hardwareparamstesla #apikey").val(atob(tmparray[1]));
								}
							}
							$("#hardwarecontent #hardwareparamstesla #defaultinterval").val(data["Mode1"]);
							$("#hardwarecontent #hardwareparamstesla #activeinterval").val(data["Mode2"]);
							$("#hardwarecontent #hardwareparamstesla #comboallowwakeup").val(data["Mode3"]);
						}
						else if (data["Type"].indexOf("Mercedes") >= 0) {
							$("#hardwarecontent #hardwareparamsmercedes #vinnr").val(data["Extra"]);
							$("#hardwarecontent #hardwareparamsmercedes #defaultinterval").val(data["Mode1"]);
							$("#hardwarecontent #hardwareparamsmercedes #activeinterval").val(data["Mode2"]);
							$("#hardwarecontent #hardwareparamsmercedes #comboallowwakeup").val(data["Mode3"]);
						}
						else if (data["Type"].indexOf("Shelly devices") >= 0) {
							var shellyPoll = parseInt(data["Mode1"]);
							if (!shellyPoll || shellyPoll < 1) shellyPoll = 30;
							$("#hardwarecontent #hardwareparamsshelly #shellypollinterval").val(shellyPoll);
							var shellyPeriod = parseInt(data["Mode2"]);
							$("#hardwarecontent #hardwareparamsshelly #shellycoiotport").val(parseInt(data["Port"]) || 0);
							$("#hardwarecontent #hardwareparamsshelly #shellycoiotaddress").val(data["Address"] || '');
							$("#hardwarecontent #hardwareparamsshelly #shellycoiotperiod").val(shellyPeriod > 0 ? shellyPeriod : ShellyCoiot.DEFAULT_PERIOD);
							$("#hardwarecontent #hardwareparamsshelly #shellycoiotpeerport").val(parseInt(data["Mode3"]) || 0);
							$("#hardwarecontent #divlogin #username").val(data["Username"]);
							$("#hardwarecontent #divlogin #password").val('');
							if (data["Password"]) {
								$("#hardwarecontent #divlogin #password").attr("placeholder", $.t("(stored)"));
							}
							$("#hardwarecontent #hardwareparamsshelly #shellyclearpassword").prop("checked", false);
						}
						else if (data["Type"].indexOf("Satel Integra") >= 0) {
							$("#hardwarecontent #hardwareparamspollinterval #pollinterval").val(data["Mode1"]);
						}
						else if (data["Type"].indexOf("eHouse") >= 0) {
							$("#hardwarecontent #hardwareparamspollinterval #pollinterval").val(data["Mode1"]);
					 		$('#hardwarecontent #hardwareparamsehouse #ehouseautodiscovery').prop("checked",data["Mode2"] == 1);
							$('#hardwarecontent #hardwareparamsehouse #ehouseaddalarmin').prop("checked",data["Mode3"] == 1);
							$('#hardwarecontent #hardwareparamsehouse #ehouseprodiscovery').prop("checked",data["Mode4"] == 1);
							$('#hardwarecontent #hardwareparamsehouse #ehouseopts').val(data["Mode5"]);
							$('#hardwarecontent #hardwareparamsehouse #ehouseopts2').val(data["Mode6"]);
						}
						else if (data["Type"].indexOf("Relay-Net") >= 0) {
							$("#hardwarecontent #hardwareparamsrelaynet #relaynetpollinputs").prop("checked", data["Mode1"] == 1);
							$("#hardwarecontent #hardwareparamsrelaynet #relaynetpollrelays").prop("checked", data["Mode2"] == 1);
							$("#hardwarecontent #hardwareparamsrelaynet #relaynetpollinterval").val(data["Mode3"]);
							$("#hardwarecontent #hardwareparamsrelaynet #relaynetinputcount").val(data["Mode4"]);
							$("#hardwarecontent #hardwareparamsrelaynet #relaynetrelaycount").val(data["Mode5"]);
						}
						else if (data["Type"].indexOf("Philips Hue") >= 0) {
							$("#hardwarecontent #hardwareparamsremote #tcpaddress").val(data["Address"]);
							$("#hardwarecontent #divremote #tcpport").closest('tr').hide();
							$("#hardwarecontent #hardwareparamsphilipshue #username").val(data["Username"]);
							$("#hardwarecontent #hardwareparamsphilipshue #pollinterval").val(data["Mode1"]);
							$("#hardwarecontent #hardwareparamsphilipshue #addgroups").prop('checked', (data["Mode2"]&1));
							$("#hardwarecontent #hardwareparamsphilipshue #addscenes").prop('checked', (data["Mode2"]&2));
						}
						else if (data["Type"].indexOf("Winddelen") >= 0) {
							$("#hardwarecontent #hardwareparamswinddelen #combomillselect").val(data["Mode1"]);
							$("#hardwarecontent #hardwareparamswinddelen #nrofwinddelen").val(data["Port"]);
						}
						else if (data["Type"].indexOf("Enever") >= 0) {
							$("#hardwarecontent #divenever #AccessToken").val(data["Username"]);
							var ProviderParts = data["Extra"].split(";");
							if (ProviderParts.length == 1) {
								$("#hardwarecontent #divenever #providerAC").val(ProviderParts[0]);
								$("#hardwarecontent #divenever #providerGas").val(ProviderParts[0]);
							}
							else if (ProviderParts.length == 2) {
								$("#hardwarecontent #divenever #providerAC").val(ProviderParts[0]);
								$("#hardwarecontent #divenever #providerGas").val(ProviderParts[1]);
							}
						}
						else if (data["Type"].indexOf("Honeywell") >= 0) {
							$("#hardwarecontent #hardwareparamshoneywell #hwAccessToken").val(data["Username"]);
							$("#hardwarecontent #hardwareparamshoneywell #hwRefreshToken").val(data["Password"]);
							var tmp = data["Extra"];
							var tmparray = tmp.split("|");
							if (tmparray.length == 2) {
								$("#hardwarecontent #hardwareparamshoneywell #hwApiKey").val(atob(tmparray[0]));
								$("#hardwarecontent #hardwareparamshoneywell #hwApiSecret").val(atob(tmparray[1]));
							}
						}
						else if (data["Type"].indexOf("Netatmo") >= 0) {

							var splittedUserName = data["Username"].split(":");
							var scopes = data["Password"];

							if (scopes.indexOf("_") > 0) 	// Old or new format?
								scopes = scopes.split(",");	// New format: This field contains one or more scopes
							else
								scopes = "";	// Old format: This field contained the authorization code


							$("#hardwarecontent #hardwareparamsnetatmo #clientid").val(splittedUserName[0]);
							$("#hardwarecontent #hardwareparamsnetatmo #clientsecret").val(splittedUserName[1]);
							$("#hardwarecontent #hardwareparamsnetatmo #scope").val(scopes);

							$("#hardwarecontent #hardwareparamsnetatmo #netatmologin").off("click");
							$("#hardwarecontent #hardwareparamsnetatmo #netatmologin").on("click", function(){javascript:OnNetatmoLogin(idx)});
							EnableNetatmoLoginButton (false);
							if (data["Mode1"]== 1)
								NetatmoEnableLogin();
						}
						if (data["Type"].indexOf("MySensors Gateway with MQTT") >= 0) {

							// Break out any possible topic prefix pieces.
							var CAfilenameParts = data["Extra"].split("#");

							// There should be 1 piece or 3 pieces.
							switch (CAfilenameParts.length) {
								case 2:
									console.log("MySensorsMQTT: Truncating CAfilename; Stray topic was present.");
									$("#hardwarecontent #hardwareparamsmysensorsmqtt #filename").val(CAfilenameParts[0]);
									$("#hardwarecontent #hardwareparamsmysensorsmqtt #mqtttopicin").val("");
									$("#hardwarecontent #hardwareparamsmysensorsmqtt #mqtttopicout").val("");
									break;
								case 1:
								case 0:
									console.log("MySensorsMQTT: Only a CAfilename present.");
									$("#hardwarecontent #hardwareparamsmysensorsmqtt #filename").val(data["Extra"]);
									$("#hardwarecontent #hardwareparamsmysensorsmqtt #mqtttopicin").val("");
									$("#hardwarecontent #hardwareparamsmysensorsmqtt #mqtttopicout").val("");
									break;
								default:
									console.log("MySensorsMQTT: Stacked data in CAfilename present. Separating out topic prefixes.");
									$("#hardwarecontent #hardwareparamsmysensorsmqtt #filename").val(CAfilenameParts[0]);
									$("#hardwarecontent #hardwareparamsmysensorsmqtt #mqtttopicin").val(CAfilenameParts[1]);
									$("#hardwarecontent #hardwareparamsmysensorsmqtt #mqtttopicout").val(CAfilenameParts[2]);
									break;
							}
							$("#hardwarecontent #hardwareparamsmysensorsmqtt #combotopicselect").val(data["Mode1"]);
							$("#hardwarecontent #hardwareparamsmysensorsmqtt #combotlsversion").val(data["Mode2"]);
							$("#hardwarecontent #hardwareparamsmysensorsmqtt #combopreventloop").val(data["Mode3"]);
						}
						else if (data["Type"].indexOf("Rtl433") >= 0) {
							$("#hardwarecontent #hardwareparamsrtl433 #rtl433cmdline").val(data["Extra"]);
						}
						else if (data["Type"].indexOf("AirconWithMe") >= 0) {
							$("#hardwarecontent #hardwareparamsremote #tcpaddress").val(data["Address"]);
							$("#hardwarecontent #hardwareparamslogin #username").val(data["Username"]);
							$("#hardwarecontent #hardwareparamslogin #password").val(data["Password"]);
						}
						else if (data["Type"].indexOf("Matter") >= 0) {
							$("#hardwarecontent #hardwareparamsremote #tcpaddress").val(data["Address"]);
							$("#hardwarecontent #hardwareparamsremote #tcpport").val(data["Port"]);
						}
						if (
							(data["Type"].indexOf("Domoticz") >= 0) ||
							(data["Type"].indexOf("ICY") >= 0) ||
							(data["Type"].indexOf("Eco Devices") >= 0) ||
							(data["Type"].indexOf("Toon") >= 0) ||
							(data["Type"].indexOf("Atag") >= 0) ||
							(data["Type"].indexOf("Nest Th") >= 0 && data["Type"].indexOf("OAuth") === -1) ||
							(data["Type"].indexOf("PVOutput") >= 0) ||
							(data["Type"].indexOf("ETH8020") >= 0) ||
							(data["Type"].indexOf("Daikin") >= 0) ||
							(data["Type"].indexOf("Alfen") >= 0) ||
							(data["Type"].indexOf("Sterbox") >= 0) ||
							(data["Type"].indexOf("Anna") >= 0) ||
							(data["Type"].indexOf("KMTronic") >= 0) ||
							(data["Type"].indexOf("MySensors Gateway with MQTT") >= 0) ||
							(data["Type"].indexOf("Netatmo") >= 0) ||
							(data["Type"].indexOf("HTTP") >= 0) ||
							(data["Type"].indexOf("Tesla") >= 0) ||
							(data["Type"].indexOf("Mercedes") >= 0) ||
							(data["Type"].indexOf("Logitech Media Server") >= 0) ||
							(data["Type"].indexOf("HEOS by DENON") >= 0) ||
							(data["Type"].indexOf("Razberry") >= 0) ||
							(data["Type"].indexOf("Comm5") >= 0) ||
							(data["Type"].indexOf("Intergas InComfort") >= 0) ||
							(data["Type"].indexOf("Enphase") >= 0)
						) {
							$("#hardwarecontent #hardwareparamslogin #username").val(data["Username"]);
							$("#hardwarecontent #hardwareparamslogin #password").val(data["Password"]);
						}
						else if (data["Type"].indexOf("Evohome via Web") >= 0) {
							$("#hardwarecontent #hardwareparamslogin #username").val(data["Username"]);
							$("#hardwarecontent #hardwareparamslogin #password").val(data["Password"]);

							var Pollseconds = parseInt(data["Mode1"]);
							if ( Pollseconds < 10 ) {
								Pollseconds = 60;
							}
							$("#hardwarecontent #divevohomeweb #updatefrequencyevohomeweb").val(Pollseconds);

							var UseFlags = parseInt(data["Mode2"]);
							$("#hardwarecontent #divevohomeweb #disableautoevohomeweb").prop("checked",((UseFlags & 1) ^ 1));
							$("#hardwarecontent #divevohomeweb #showscheduleevohomeweb").prop("checked",((UseFlags & 2) >>> 1));
							$("#hardwarecontent #divevohomeweb #showlocationevohomeweb").prop("checked",((UseFlags & 4) >>> 2));
							$("#hardwarecontent #divevohomeweb #comboevoprecision").val((UseFlags & 24));

							var Location = parseInt(data["Mode3"]);
							for (var i=1;i<10;i++){
								$("#hardwarecontent #divevohomeweb #comboevolocation")[0].options[i]=new Option(i,i);
								$("#hardwarecontent #divevohomeweb #comboevogateway")[0].options[i]=new Option(i,i);
								$("#hardwarecontent #divevohomeweb #comboevotcs")[0].options[i]=new Option(i,i);
							}
							$("#hardwarecontent #divevohomeweb #comboevolocation").val(Location >>> 12);
							$("#hardwarecontent #divevohomeweb #comboevogateway").val((Location >>> 8) & 15);
							$("#hardwarecontent #divevohomeweb #comboevotcs").val((Location >>> 4) & 15);
						}
					}
				}
			});

			$('#modal').hide();
		}

		NetatmoEnableLogin = function () {
			// Enable login option when the user has changed the client credentials or the  scope
			// This function may also called when the back-end lost its token and sets the mode1 flag

			// if ($("#hardwaretable tbody tr").hasClass('row_selected'))
				EnableNetatmoLoginButton(true);
		}

		decodeJsonValues = function (JsonString, separator) {
			const obj = JSON.parse(JsonString);
			var result = "";

			for (const [key, value] of Object.entries(obj)) {
				if (result != "")
					result += separator;
				result += `${key} = ${value}`;
			}
			return result;
		}

		expandScope = function (scopeArray, separator) {
			//Netatmo Scopes
			var scopeGroups = {
				station_RW :				'read_station write_station',
				thermostat_RW :				'read_thermostat write_thermostat',
				camera_RWA :				'read_camera write_camera access_camera',
				doorbell_RWA :				'read_doorbell write_doorbell access_doorbell',
				presence_RWA :				'read_presence write_presence access_presence',
				cameraextnoc2_RWA :			'read_cameraextnoc2 write_cameraextnoc2 access_cameraextnoc2',
				carbonmonoxidedetector_RW :	'read_carbonmonoxidedetector write_carbonmonoxidedetector',
				smokedetector_RW :			'read_smokedetector write_smokedetector',
				homecoach_RW :				'read_homecoach write_homecoach',
				magellan_RW :				'read_magellan write_magellan',
				bubendorff_RW :				'read_bubendorff write_bubendorff',
				smarther_RW :				'read_smarther write_smarther',
				mx_RW :						'read_mx write_mx',
				mhs1_RW :					'read_mhs1 write_mhs1',
				camerapro_RWA :				'read_camerapro write_camerapro access_camerapro',
				doorlock_RW :				'read_doorlock write_doorlock',
				hybrid_RW :					'read_hybrid write_hybrid',
				phnx_RWA :					'read_phnx write_phnx access_phnx',
				bfi_RWA :					'read_bfi write_bfi access_bfi',
				bdiy_RWA :					'read_bdiy write_bdiy access_bdiy',
				boreal_RW :					'read_boreal write_boreal',
				cep_RWA :					'read_cep write_cep access_cep',
				clim_RW :					'read_clim write_clim',
				c100x_RWA :					'read_c100x write_c100x access_c100x',
				c300x_RWA :					'read_c300x write_c300x access_c300x',
				ntg_RW :					'read_ntg write_ntg'
			};

			var result = "";

			for (const element of scopeArray) {
				if (result !== "")
					result += separator;
				const value = scopeGroups[element];
				result += value;
			}
			return result;
		}

		OnNetatmoLogin = function (idx) {

			var pwidth = 800;
			var pheight = 600;

			var dualScreenLeft = window.screenLeft != undefined ? window.screenLeft : screen.left;
			var dualScreenTop = window.screenTop != undefined ? window.screenTop : screen.top;

			var width = window.innerWidth ? window.innerWidth : document.documentElement.clientWidth ? document.documentElement.clientWidth : screen.width;
			var height = window.innerHeight ? window.innerHeight : document.documentElement.clientHeight ? document.documentElement.clientHeight : screen.height;

			var left = ((width / 2) - (pwidth / 2)) + dualScreenLeft;
			var top = ((height / 2) - (pheight / 2)) + dualScreenTop;

			var redirectUri = window.document.URL;
			var pos = redirectUri.indexOf ("#");

			if (pos >= 0) {
				redirectUri = redirectUri.substr(0, pos);
			}

			if (typeof(idx) == "undefined")
				idx = -1;

			var scope = $("#hardwarecontent #hardwareparamsnetatmo #scope").val();
			var clientId = $("#hardwarecontent #hardwareparamsnetatmo #clientid").val();
			var clientSecret = $("#hardwarecontent #hardwareparamsnetatmo #clientsecret").val();
			var date = new Date();
			var state = date.getTime() + '_' + idx;

			if (clientId == "" || clientSecret == "") {
				alert("Please enter a valid client ID and secret for your app from the Netatmo website!");
				return;
			}
			if (scope  == "") {
				alert("Please enter one or more scopes, appropriate for the devices you own!");
				return;
			}

			if (!bHardwareRowSelected) {
				if (!confirm('No device selected, this data will be added as a new device; Do you want to Continue?'))
					return;
			}

			var expandedScope = expandScope(scope, ' ');
			var _url = 'https://api.netatmo.com/oauth2/authorize?client_id='+clientId
				+ '&scope=' + expandedScope
				+ '&state=' + state
				+ '&redirect_uri=' + redirectUri;

			var win = window.open(_url, "windowNetatmoAuthorizie", 'scrollbars=yes, width=' + pwidth + ', height=' + pheight + ', left=' + left + ', top=' + top);
			if (window.focus) {
				win.focus();
			}
			var pollTimer = window.setInterval(function () {

				// Note: The followng code will run asynchronic

				if (win.closed == true) { // !== is required for compatibility with Opera
					window.clearInterval(pollTimer);
					alert('Login aborted: Window closed before completion');
				}
				else if (win.document.URL.indexOf(redirectUri) != -1) {
					window.clearInterval(pollTimer);

					var authorizationCode = gup(win.document.URL, 'code');
					var returnedState = gup(win.document.URL, 'state');
					if (returnedState != state) {
						alert ("Warning: The returned respomse from the server contained unexpected data: Response ignored!");
						win.close();
					}
					else {
						win.close();

						//Exchange the authorization code for tokens
						var urlToken = "https://api.netatmo.com/oauth2/token";
						$scope.loginRequired = true;

						const xhr = new XMLHttpRequest();
						xhr.onload = () => {
							$scope.refreshToken = "";

							if (xhr.readyState == 4 && xhr.status == 200) {
								const data = xhr.response;
								console.log('Success: $(data)');

								const parsedJsonData = JSON.parse(data);
								$scope.refreshToken = parsedJsonData.refresh_token;
								$scope.accessToken  = parsedJsonData.access_token;
								if ($scope.refreshToken == "") {
									alert('Access denied: Failed to receive a valid token from server: ' + decodeJsonValues(xhr.responseText), ', ');
									console.log('Error: Access denied: Failed to receive a valid token from server: ' + data);
									$scope.loginRequired = true;     //Still need to login
								}
								else
									$scope.loginRequired = false     //Login done: Notify server
							} else {
								alert('Access denied: Failed to receive a valid reponse from server (' + xhr.status + "): " + decodeJsonValues(xhr.responseText), ', ');
								console.log(`Error: Access denied: Failed to receive a valid reponse from server:  ${xhr.status}`);
								$scope.loginRequired = true;             //Still need to login
							}
							if (!bHardwareRowSelected) {
								AddHardware ();	                         //Is not a selected device. so must be new
							}
							else
								UpdateHardware (idx, 0, 0, 0, 0, 0, 0);	 //Is Selected device, update
						}

						var body = "grant_type=authorization_code"
							+ "&client_id=" + clientId
							+ "&client_secret=" + clientSecret
							+ "&code=" + authorizationCode
							+ "&redirect_uri=" + redirectUri
							+ "&scope=" + expandedScope;

						xhr.open("POST", urlToken);
						xhr.setRequestHeader("Content-Type", "application/x-www-form-urlencoded;charset=UTF-8");
						xhr.send(body);
					};
				}
			}, 500);
		}


		RegisterPhilipsHue = function () {
			var address = $("#hardwarecontent #divremote #tcpaddress").val();
			if (address == "") {
				ShowNotify($.t('Please enter an Address!'), 2500, true);
				return;
			}
			var port = 443;
			var username = $("#hardwarecontent #hardwareparamsphilipshue #username").val();
			$.ajax({
				url: "json.htm?type=command&param=registerhue" +
				"&ipaddress=" + address +
				"&port=" + port +
				"&username=" + encodeURIComponent(username),
				async: false,
				dataType: 'json',
				success: function (data) {
					if (data.status == "ERR") {
						ShowNotify(data.statustext, 2500, true);
						return;
					}
					$("#hardwarecontent #hardwareparamsphilipshue #username").val(data.username)
					ShowNotify($.t('Registration successful!'), 2500);
				},
				error: function () {
					HideNotify();
					ShowNotify($.t('Problem registrating with the Philips Hue bridge!'), 2500, true);
				}
			});
		}

		//credits: http://www.netlobo.com/url_query_string_javascript.html
		function gup(url, name) {
			name = name.replace(/[[]/, "\[").replace(/[]]/, "\]");
			var regexS = "[\?&]" + name + "=([^&#]*)";
			var regex = new RegExp(regexS);
			var results = regex.exec(url);
			if (results == null)
				return "";
			else
				return results[1];
		}

		function validateToonToken(token) {
			alert(token);
		}

		OnAuthenticateToon = function () {
			var pwidth = 800;
			var pheight = 600;

			var dualScreenLeft = window.screenLeft != undefined ? window.screenLeft : screen.left;
			var dualScreenTop = window.screenTop != undefined ? window.screenTop : screen.top;

			var width = window.innerWidth ? window.innerWidth : document.documentElement.clientWidth ? document.documentElement.clientWidth : screen.width;
			var height = window.innerHeight ? window.innerHeight : document.documentElement.clientHeight ? document.documentElement.clientHeight : screen.height;

			var left = ((width / 2) - (pwidth / 2)) + dualScreenLeft;
			var top = ((height / 2) - (pheight / 2)) + dualScreenTop;

			var REDIRECT = 'http://127.0.0.1/domoticiz_toon';
			var CLIENT_ID = '7gQMPclYzm8haCHAgdvjq1yILLwa';
			var _url = 'https://api.toonapi.com/authorize?response_type=code&redirect_uri=' + REDIRECT + '&client_id=' + CLIENT_ID;
			//_url = "http://127.0.0.1:8081/11";
			var win = window.open(_url, "windowtoonaith", 'scrollbars=yes, width=' + pwidth + ', height=' + pheight + ', left=' + left + ', top=' + top);
			if (window.focus) {
				win.focus();
			}
			var pollTimer = window.setInterval(function () {
				if (win.closed !== false) { // !== is required for compatibility with Opera
					window.clearInterval(pollTimer);
				}
				else if (win.document.URL.indexOf(REDIRECT) != -1) {
					window.clearInterval(pollTimer);
					console.log(win.document.URL);
					var url = win.document.URL;
					var code = gup(url, 'code');
					win.close();
					validateToonToken(code);
				}
			}, 200);
		}

		InitPluginWidgets = function ($table) {
			// Initialize jQuery UI sliders within this plugin table
			$table.find(".dimslider").each(function () {
				var $slider = $(this);
				// Skip if widget already initialized (check jQuery UI data, not CSS class)
				if ($slider.data("ui-slider"))
					return;
				var fieldId = $slider.data("field");
				var sliderMin = $slider.data("min");
				var sliderMax = $slider.data("max");
				var $input = $table.find("#" + fieldId);
				var $label = $table.find("#sliderval_" + fieldId);
				// Remove stale CSS classes from Angular.js DOM cloning
				$slider.removeClass("ui-slider ui-corner-all ui-slider-horizontal ui-widget ui-widget-content");
				$slider.empty(); // Remove any stale slider handle elements
				var initVal = parseInt($input.val()) || sliderMin;
				$slider.slider({
					range: "min",
					min: sliderMin,
					max: sliderMax,
					value: initVal,
					slide: function (event, ui) {
						$input.val(ui.value);
						$label.text(ui.value);
					}
				});
				$label.text(initVal);
			});

			// A group header with every param inside it hidden by visible_when is an
			// empty section, so hide the whole group row. The group <tr> holds both the
			// header and the nested param table, so one row covers both.
			// This tests each row's INLINE display: groups render collapsed, so every
			// row inside has a display:none ancestor and :visible would report them all
			// hidden regardless of their own visible_when state.
			var updateGroupVisibility = function () {
				$table.find("tr.plugin-group-row").each(function () {
					var $groupRow = $(this);
					var $groupParams = $groupRow.find("table tr");
					if ($groupParams.length === 0)
						return;
					var bAnyVisible = $groupParams.filter(function () {
						return this.style.display !== "none";
					}).length > 0;
					if (bAnyVisible)
						$groupRow.show();
					else
						$groupRow.hide();
				});
			};

			// Set up conditional visibility within this plugin table
			$table.find("tr[data-visible-when]").each(function () {
				var $row = $(this);
				// Skip if already set up
				if ($row.data("visibility-bound"))
					return;
				$row.data("visibility-bound", true);
				var condition = $row.data("visible-when");
				var parts = condition.split("=");
				if (parts.length !== 2)
					return;
				var depField = parts[0];
				var depValue = parts[1];
				var $depInput = $table.find("#" + depField);
				if ($depInput.length === 0)
					return;
				var updateVisibility = function () {
					var currentVal = $depInput.is(":checkbox") ? ($depInput.prop("checked") ? "true" : "false") : $depInput.val();
					if (currentVal === depValue) {
						$row.show();
					} else {
						$row.hide();
					}
				};
				$depInput.on("change", updateVisibility);
				updateVisibility();
			});

			$table.off("change.plugingroup").on("change.plugingroup", "input, select, textarea", updateGroupVisibility);
			updateGroupVisibility();
		}

		var PluginDeviceList = null;

		FillPluginDevicePickers = function ($table) {
			var $pickers = $table.find("select.plugin-device-picker");
			if ($pickers.length === 0)
				return;
			if (PluginDeviceList === null) {
				$.ajax({
					url: "json.htm?type=command&param=getdevices&order=Name&displayhidden=1",
					async: false,
					dataType: 'json',
					success: function (data) {
						PluginDeviceList = data.result || [];
					},
					error: function () {
						PluginDeviceList = [];
					}
				});
			}
			var matches = function (d, filter) {
				var t = d.Type || "";
				var st = d.SubType || "";
				if (filter === "kwh") {
					return (t === "General" && (st === "kWh" || st === "Managed Counter") && (d.SwitchTypeVal === 0 || d.SwitchTypeVal === 4)) ||
						(t.indexOf("Meter") >= 0 && (d.SwitchTypeVal === 0 || d.SwitchTypeVal === 4)) ||
						(t === "General" && st === "kWh");
				}
				if (filter === "gas")
					return t.indexOf("Meter") >= 0 && d.SwitchTypeVal === 1;
				if (filter === "temp")
					return t.indexOf("Temp") >= 0;
				return true;
			};
			$pickers.each(function () {
				var $select = $(this);
				var filter = $select.attr("data-device-filter") || "";
				$.each(PluginDeviceList, function (i, d) {
					if (!matches(d, filter))
						return;
					var typeStr = (d.SubType && d.SubType !== d.Type) ? d.Type + "/" + d.SubType : d.Type;
					$select.append($("<option />").val(d.idx).text(d.Name + " (" + d.idx + (typeStr ? ", " + typeStr : "") + ")"));
				});
			});
		};

		CollectPluginSettings = function (selector) {
			var reservedFields = ["address", "port", "serialport", "username", "password", "extra", "mode1", "mode2", "mode3", "mode4", "mode5", "mode6"];
			var pluginSettings = {};
			$(selector + " input, " + selector + " select, " + selector + " textarea").each(function () {
				var fieldId = this.id;
				if (!fieldId || reservedFields.indexOf(fieldId.toLowerCase()) !== -1)
					return;
				var $row = $(this).closest("tr");
				if ($row.length > 0 && $row.css("display") === "none")
					return;
				if ($(this).is(":checkbox")) {
					pluginSettings[fieldId] = this.checked ? "true" : "false";
				} else if ($(this).is("input[type='hidden']") && $(this).hasClass("slider-value")) {
					pluginSettings[fieldId] = $(this).val();
				} else if (!$(this).is("input[type='hidden']")) {
					pluginSettings[fieldId] = $(this).val();
				}
			});
			return pluginSettings;
		}

		UpdateHardwareParamControls = function () {
			var oTable = $('#hardwaretable').DataTable();
			var anSelected = fnGetSelected(oTable);
			if (anSelected.length !== 0) {
				var data = oTable.row(anSelected[0]).data();
			}
			$scope.calledFetch = false;
			extraHWInitParams = function() { };
			extraHWUpdate = function() { };
			extraHWValidateParams = function() { };
			$("#hardwarecontent #hardwareparamstable #enabled").prop('disabled', false);
			$("#hardwarecontent #hardwareparamstable #hardwarename").prop('disabled', false);
			$("#hardwarecontent #hardwareparamstable #combotype").prop('disabled', false);
			$("#hardwarecontent #hardwareparamstable #combodatatimeout").prop('disabled', false);
			$('#hardwarecontent #hardwareparamstable #loglevelInfo').prop('checked', true);
			$('#hardwarecontent #hardwareparamstable #loglevelStatus').prop('checked', true);
			$('#hardwarecontent #hardwareparamstable #loglevelError').prop('checked', true);

			var text = $("#hardwarecontent #hardwareparamstable #combotype option:selected").text();
			$("#hardwarecontent #username").show();
			$("#hardwarecontent #lblusername").show();
			$("#hardwarecontent #divehouse").hide();
			$("#hardwarecontent #divevohome").hide();
			$("#hardwarecontent #divevohometcp").hide();
			$("#hardwarecontent #divevohomeweb").hide();
			$("#hardwarecontent #divusbtin").hide();
			$("#hardwarecontent #divbaudratemysensors").hide();
			$("#hardwarecontent #divbaudratep1").hide();
			$("#hardwarecontent #divbaudrateteleinfo").hide();
			$("#hardwarecontent #divmodelecodevices").hide();
			$("#hardwarecontent #divcrcp1").hide();
			$("#hardwarecontent #divratelimitp1").hide();
			$("#hardwarecontent #divkeyp1p1").hide();
			$("#hardwarecontent #divensynchro").hide();
			$("#hardwarecontent #divownsetpointmethod").hide();
			$("#hardwarecontent #divlocation").hide();
			$("#hardwarecontent #divphilipshue").hide();
			$("#hardwarecontent #divwinddelen").hide();
			$("#hardwarecontent #divenphase").hide();
			$("#hardwarecontent #divenever").hide();
			$("#hardwarecontent #divhoneywell").hide();
			$("#hardwarecontent #divnetatmo").hide();
			$("#hardwarecontent #divmqtt").hide();
			$("#hardwarecontent #divmysensorsmqtt").hide();
			$("#hardwarecontent #divsolaredgeapi").hide();
			$("#hardwarecontent #divnestoauthapi").hide();
			$("#hardwarecontent #divenecotoon").hide();
			$("#hardwarecontent #divtesla").hide();
			$("#hardwarecontent #divmercedes").hide();
			$("#hardwarecontent #div1wire").hide();
			$("#hardwarecontent #divi2clocal").hide();
			$("#hardwarecontent #divi2caddress").hide();
			$("#hardwarecontent #divi2cinvert").hide();
			$("#hardwarecontent #divpollinterval").hide();
			$("#hardwarecontent #divpythonplugin").hide();
			$("#hardwarecontent #divrelaynet").hide();
			$("#hardwarecontent #divgpio").hide();
			$("#hardwarecontent #divsysfsgpio").hide();
			$("#hardwarecontent #divmodeldenkovidevices").hide();
			$("#hardwarecontent #divmodeldenkoviusbdevices").hide();
			$("#hardwarecontent #divmodeldenkovitcpdevices").hide();
			$("#hardwarecontent #divunderground").hide();
			$("#hardwarecontent #divopenweathermap").hide();
			$("#hardwarecontent #divbuienradar").hide();
			$("#hardwarecontent #divmeteorologisk").hide();
			$("#hardwarecontent #divserial").hide();
			$("#hardwarecontent #divmotherboardmode").hide();
			$("#hardwarecontent #divlhmextendedsensors").hide();
			$("#hardwarecontent #divremote").hide();
			$("#hardwarecontent #divlogin").hide();
			$("#hardwarecontent #divhttppoller").hide();
			$("#hardwarecontent #divenocean").hide();
			$("#hardwarecontent #divshelly").hide();

			// Handle plugins 1st because all the text indexof logic below will have unpredictable impacts for plugins
			// Python Plugins have the plugin name, not the hardware type id, as the value
			if (!$.isNumeric($("#hardwarecontent #hardwareparamstable #combotype option:selected").val())) {
				$("#hardwarecontent #extrahw").val("");
				$("#hardwarecontent #divextrahwparams").empty();
				$("#hardwarecontent #divextrahwparams").hide();
				$("#hardwarecontent #divpythonplugin .plugin").hide();
				var plugin = $("#hardwarecontent #hardwareparamstable #combotype option:selected").attr("id");
				$("#hardwarecontent #divpythonplugin .plugin").each(function () {
					if ($(this).attr("id") === plugin) {
						$(this).show();
						// Initialize sliders and conditional visibility on the visible table
						InitPluginWidgets($(this));
					}
				});
				// Clear stored-password markers so they never leak across add/edit sessions on the
				// reused plugin fields; edit-restore re-applies them for the current device via SettingsPwdSet.
				$("#hardwarecontent #divpythonplugin input[type=password]").removeAttr("data-haspwd").removeAttr("placeholder");
				$("#hardwarecontent #divpythonplugin").show();
				return;
			}

			if (extraHWTable[text]) {
				loadExtraHWCode(extraHWTable[text], data);
				$("#hardwarecontent #divextrahwparams").show();
				return;
			} else {
				$("#hardwarecontent #extrahw").val("");
				$("#hardwarecontent #divextrahwparams").empty();
				$("#hardwarecontent #divextrahwparams").hide();
			}

			if (text.indexOf("eHouse") >= 0) {
				$("#hardwarecontent #divehouse").show();
			}
			else if (text.indexOf("I2C ") >= 0) {
				$("#hardwarecontent #divi2clocal").show();
				$("#hardwarecontent #divi2caddress").hide();
				$("#hardwarecontent #divi2cinvert").hide();
				var text1 = $("#hardwarecontent #divi2clocal #hardwareparamsi2clocal #comboi2clocal option:selected").text();
				if (text1.indexOf("I2C sensor PIO 8bit expander PCF8574") >= 0) {
					$("#hardwarecontent #divi2caddress").show();
					$("#hardwarecontent #divi2cinvert").show();
				}
				else if (text1.indexOf("I2C sensor GPIO 16bit expander MCP23017") >= 0) {
					$("#hardwarecontent #divi2caddress").show();
					$("#hardwarecontent #divi2cinvert").show();
				}
			}
			else if ((text.indexOf("GPIO") >= 0) && (text.indexOf("sysfs GPIO") == -1)) {
				$("#hardwarecontent #divgpio").show();
			}
			else if (text.indexOf("sysfs GPIO") >= 0) {
				$("#hardwarecontent #divsysfsgpio").show();
			}
			else if (text.indexOf("USB") >= 0 || text == "Teleinfo EDF") {
				if (text.indexOf("Evohome") >= 0) {
					$("#hardwarecontent #divevohome").show();
				}
				if (text.indexOf("MySensors") >= 0) {
					$("#hardwarecontent #divbaudratemysensors").show();
				}
				if (text.indexOf("P1 Smart Meter") >= 0) {
					$("#hardwarecontent #hardwareparamsratelimitp1 #ratelimitp1").val(5);
					$("#hardwarecontent #divbaudratep1").show();
					$("#hardwarecontent #divratelimitp1").show();
					$("#hardwarecontent #divkeyp1p1").show();
					$("#hardwarecontent #divcrcp1").show();
				}
				if (text.indexOf("Teleinfo EDF") >= 0) {
					$("#hardwarecontent #divbaudrateteleinfo").show();
					$("#hardwarecontent #divratelimitp1").show();
					$("#hardwarecontent #divcrcp1").show();
				}
				if (text.indexOf("USBtin") >= 0){
					$("#hardwarecontent #divusbtin").show();
				}
				if (text.indexOf("Denkovi") >= 0) {
					$("#hardwarecontent #divmodeldenkoviusbdevices").show();
				}
				if (text.indexOf("EnOcean") >= 0 && text.indexOf("(ESP3)") >= 0) {
					$("#hardwarecontent #divenocean").show();
				}
				$("#hardwarecontent #divserial").show();
			}
			else if (
				(text.indexOf("LAN") >= 0 ||
				text.indexOf("Harmony") >= 0 ||
				text.indexOf("Eco Devices") >= 0 ||
				text.indexOf("Intergas InComfort") >= 0 ||
				text.indexOf("MySensors Gateway with MQTT") >= 0) &&
				text.indexOf("YouLess") == -1 &&
				text.indexOf("Denkovi") == -1 &&
				text.indexOf("Relay-Net") == -1 &&
				text.indexOf("Satel Integra") == -1 &&
				text.indexOf("eHouse") == -1 &&
				text.indexOf("MyHome OpenWebNet with LAN interface") == -1) {
					$("#hardwarecontent #divremote").show();
					if (text.indexOf("Eco Devices") >= 0) {
						$("#hardwarecontent #divmodelecodevices").show();
						$("#hardwarecontent #divratelimitp1").show();
						$("#hardwarecontent #divlogin").show();
					}
					else if (text.indexOf("P1 Smart Meter") >= 0) {
						$("#hardwarecontent #hardwareparamsratelimitp1 #ratelimitp1").val(5);
						$("#hardwarecontent #divratelimitp1").show();
						$("#hardwarecontent #divcrcp1").show();
						$("#hardwarecontent #divkeyp1p1").show();
					}
					else if (text.indexOf("Teleinfo EDF") >= 0) {
						$("#hardwarecontent #divratelimitp1").show();
						$("#hardwarecontent #divcrcp1").show();
					}
					else if (text.indexOf("Evohome") >= 0) {
						$("#hardwarecontent #divevohometcp").show();
					}
					else if (text.indexOf("Intergas InComfort") >= 0) {
						$("#hardwarecontent #divlogin").show();
					}
					else if (text.indexOf("Enphase") >= 0) {
						$("#hardwarecontent #divenphase").show();
						$("#hardwarecontent #divlogin").show();
					}
					else if (text.indexOf("Alfen") >= 0) {
						$("#hardwarecontent #divlogin").show();
						$("#hardwarecontent #hardwareparamsremote #tcpport").val(443);
						$("#hardwarecontent #username").val("admin");
					}
					else if (text.indexOf("Mitsubishi WF") >= 0) {
						$("#hardwarecontent #hardwareparamsremote #tcpport").val(51443);
					}
				}
				else if (
					(text.indexOf("LAN") >= 0 || text.indexOf("MySensors Gateway with MQTT") >= 0) &&
					(text.indexOf("YouLess") >= 0 ||
					text.indexOf("Denkovi") >= 0 ||
					text.indexOf("Relay-Net") >= 0 ||
					text.indexOf("Satel Integra") >= 0) ||
					text.indexOf("eHouse") >= 0 ||
					(text.indexOf("Xiaomi Gateway") >= 0) || text.indexOf("MyHome OpenWebNet with LAN interface") >= 0) {
						$("#hardwarecontent #divremote").show();
						$("#hardwarecontent #divlogin").show();
						if (text.indexOf("Relay-Net") >= 0) {
							$("#hardwarecontent #username").show();
							$("#hardwarecontent #lblusername").show();
							$("#hardwarecontent #password").show();
							$("#hardwarecontent #lblpassword").show();
							$("#hardwarecontent #divrelaynet").show();
						}
						else if (text.indexOf("Satel Integra") >= 0) {
							$("#hardwarecontent #divpollinterval").show();
							$("#hardwarecontent #hardwareparamspollinterval #pollinterval").val(1000);
						}
						else if (text.indexOf("eHouse") >= 0) {
							$("#hardwarecontent #divpollinterval").show();
							$("#hardwarecontent #hardwareparamspollinterval #pollinterval").val(1000);
							//$("#hardwarecontent #password").show();
							//$("#hardwarecontent #lblpassword").show();
							$("#hardwarecontent #divehouse").show();
						}
						else if (text.indexOf("MyHome OpenWebNet with LAN interface") >= 0) {
							$("#hardwarecontent #divratelimitp1").show();
							$("#hardwarecontent #divensynchro").show();
							$("#hardwarecontent #divownsetpointmethod").show();
							$("#hardwarecontent #ownsetpointmethod").val("0");
							$("#hardwarecontent #hardwareparamsremote #tcpport").val(20000);
							$("#hardwarecontent #hardwareparamsratelimitp1 #ratelimitp1").val(0);
							$("#hardwarecontent #hardwareparamsensynchro #ensynchro").val(0);
						}
						else if (text.indexOf("Denkovi") >= 0) {
							$("#hardwarecontent #divpollinterval").show();
							$("#hardwarecontent #hardwareparamspollinterval #pollinterval").val(10000);
							if (text.indexOf("Modules with LAN (HTTP)") >= 0){
								$("#hardwarecontent #divmodeldenkovidevices").show();
								$("#hardwarecontent #password").show();
								$("#hardwarecontent #lblpassword").show();
							}
							else if (text.indexOf("Modules with LAN (TCP)") >= 0) {
								$("#hardwarecontent #divmodeldenkovitcpdevices").show();
								var board = $("#hardwarecontent #divmodeldenkovitcpdevices #combomodeldenkovitcpdevices option:selected").val();
								if (board == 0) {
									$("#hardwarecontent #hardwareparamsmodeldenkovitcpdevices #lbldenkovislaveid").hide();
									$("#hardwarecontent #hardwareparamsmodeldenkovitcpdevices #denkovislaveid").hide();
								}
								else {
									$("#hardwarecontent #hardwareparamsmodeldenkovitcpdevices #lbldenkovislaveid").show();
									$("#hardwarecontent #hardwareparamsmodeldenkovitcpdevices #denkovislaveid").show();
								}
								$("#hardwarecontent #password").hide();
								$("#hardwarecontent #lblpassword").hide();
							}
							$("#hardwarecontent #username").hide();
							$("#hardwarecontent #lblusername").hide();
						}
			}
			else if (text.indexOf("Motherboard") >= 0) {
				$("#hardwarecontent #divmotherboardmode").show();
				$("#hardwarecontent #divmotherboardmode #combomotherboardmode").off("change").on("change", function () {
					var mode = $(this).val();
					if (mode == "1") {
						$("#hardwarecontent #divremote").show();
						$("#hardwarecontent #divlogin").show();
						$("#hardwarecontent #divlhmextendedsensors").show();
						if ($("#hardwarecontent #hardwareparamsremote #tcpaddress").val() == "")
							$("#hardwarecontent #hardwareparamsremote #tcpaddress").val("127.0.0.1");
						if ($("#hardwarecontent #hardwareparamsremote #tcpport").val() == "")
							$("#hardwarecontent #hardwareparamsremote #tcpport").val(8085);
					} else {
						$("#hardwarecontent #divremote").hide();
						$("#hardwarecontent #divlogin").hide();
						$("#hardwarecontent #divlhmextendedsensors").hide();
					}
				});
				$("#hardwarecontent #divmotherboardmode #combomotherboardmode").trigger("change");
			}
			else if (text.indexOf("Domoticz") >= 0) {
				$("#hardwarecontent #divremote").show();
				$("#hardwarecontent #divlogin").show();
				$("#hardwarecontent #hardwareparamsremote #tcpport").val(6144);
			}
			else if (text.indexOf("SolarEdge via") >= 0) {
				$("#hardwarecontent #divsolaredgeapi").show();
			}
			else if (text.indexOf("Nest Th") >= 0 && text.indexOf("OAuth") >= 0) {
				$("#hardwarecontent #divnestoauthapi").show();
			}
			else if (text.indexOf("Toon") >= 0) {
				$("#hardwarecontent #divlogin").show();
				$("#hardwarecontent #divenecotoon").show();
			}
			else if (text.indexOf("Tesla") >= 0) {
				$("#hardwarecontent #divlogin").show();
				$("#hardwarecontent #divtesla").show();
			}
			else if (text.indexOf("Mercedes") >= 0) {
				$("#hardwarecontent #divlogin").show();
				$("#hardwarecontent #divmercedes").show();
			}
			else if (text.indexOf("SBFSpot") >= 0) {
				$("#hardwarecontent #divlocation").show();
			}
			else if (
				(text.indexOf("ICY") >= 0) ||
				(text.indexOf("Atag") >= 0) ||
				(text.indexOf("Nest Th") >= 0 && text.indexOf("OAuth") === -1) ||
				(text.indexOf("PVOutput") >= 0)
			) {
				$("#hardwarecontent #divlogin").show();
			}
			else if (text.indexOf("HTTP") >= 0) {
				$("#hardwarecontent #divlogin").show();
				$("#hardwarecontent #divhttppoller").show();

				var method = $("#hardwarecontent #divhttppoller #combomethod option:selected").val();
				if (method == 0) {
					$("#hardwarecontent #hardwareparamshttp #divpostdatalabel").hide();
					$("#hardwarecontent #hardwareparamshttp #divpostdatatextarea").hide();
				}
				else {
					$("#hardwarecontent #hardwareparamshttp #divpostdatalabel").show();
					$("#hardwarecontent #hardwareparamshttp #divpostdatatextarea").show();
				}
			}
			else if ((text.indexOf("Underground") >= 0) || (text.indexOf("DarkSky") >= 0) || (text.indexOf("Visual Crossing") >= 0) || (text.indexOf("AccuWeather") >= 0)) {
				$("#hardwarecontent #divunderground").show();
			}
			else if(text.indexOf("Meteorologisk") >= 0){
				$("#hardwarecontent #divmeteorologisk").show();
			}
			else if(text.indexOf("Open Weather Map") >= 0){
				$("#hardwarecontent #divopenweathermap").show();
			}
			else if (text.indexOf("Buienradar") >= 0) {
				$("#hardwarecontent #divbuienradar").show();
			}
			else if (text.indexOf("Philips Hue") >= 0) {
				$("#hardwarecontent #divremote").show();
				$("#hardwarecontent #divremote #tcpport").closest('tr').hide();
				$("#hardwarecontent #divphilipshue").show();
			}
			else if (text.indexOf("Yeelight") >= 0) {
			}
			else if (text.indexOf("Arilux AL-LC0x") >= 0) {
			}
			else if (text.indexOf("Winddelen") >= 0) {
				$("#hardwarecontent #divwinddelen").show();
			}
			else if (text.indexOf("Honeywell") >= 0) {
				$("#hardwarecontent #divhoneywell").show();
			}
			else if (text.indexOf("Netatmo") >= 0) {
				$("#hardwarecontent #divnetatmo").show();
				$("#hardwarecontent #hardwareparamsnetatmo #netatmologin").off("click");
				$("#hardwarecontent #hardwareparamsnetatmo #netatmologin").on("click", function(){javascript:OnNetatmoLogin()});
			}
			else if (text.indexOf("Logitech Media Server") >= 0) {
				$("#hardwarecontent #divremote").show();
				$("#hardwarecontent #divlogin").show();
				$("#hardwarecontent #hardwareparamsremote #tcpport").val(9000);
			}
			else if (text.indexOf("HEOS by DENON") >= 0) {
				$("#hardwarecontent #divremote").show();
				$("#hardwarecontent #divlogin").show();
				$("#hardwarecontent #hardwareparamsremote #tcpport").val(1255);
			}
			else if (text.indexOf("MyHome OpenWebNet") >= 0) {
				$("#hardwarecontent #divremote").show();
				$("#hardwarecontent #hardwareparamsremote #tcpport").val(20000);
			}
			else if (text.indexOf("1-Wire") >= 0) {
				$("#hardwarecontent #div1wire").show();
			}
			else if (text.indexOf("Evohome via Web") >= 0) {
				$("#hardwarecontent #divevohomeweb").show();
				$("#hardwarecontent #divlogin").show();
			}
			else if (text.indexOf("AirconWithMe") >= 0) {
				$("#hardwarecontent #divremote").show();
				$("#hardwarecontent #divremote #lblremoteport").hide();
				$("#hardwarecontent #divremote #tcpport").hide();
				$("#hardwarecontent #divlogin #username").val("operator")
				$("#hardwarecontent #divlogin #password").val("operator")
				$("#hardwarecontent #divlogin").show();
			}
			else if (text.indexOf("Shelly devices") >= 0) {
				$("#hardwarecontent #divlogin").show();
				$("#hardwarecontent #divshelly").show();
				var shellypoll = parseInt($("#hardwarecontent #hardwareparamsshelly #shellypollinterval").val());
				if (!shellypoll || shellypoll < 1) {
					$("#hardwarecontent #hardwareparamsshelly #shellypollinterval").val(30);
				}
				$("#hardwarecontent #hardwareparamsshelly #shellycoiotport").val(0);
				$("#hardwarecontent #hardwareparamsshelly #shellycoiotaddress").val("");
				$("#hardwarecontent #hardwareparamsshelly #shellycoiotperiod").val(15);
				$("#hardwarecontent #hardwareparamsshelly #shellycoiotpeerport").val(0);
				$("#hardwarecontent #hardwareparamsshelly #shellyclearpassword").prop("checked", false);
			}
			else if (text.indexOf("Matter") >= 0) {
				$("#hardwarecontent #divremote").show();
				$("#hardwarecontent #hardwareparamsremote #tcpport").val(5580);
			}
			if (
				(text.indexOf("ETH8020") >= 0) ||
				(text.indexOf("Sterbox") >= 0) ||
				(text.indexOf("Anna") >= 0) ||
				(text.indexOf("MySensors Gateway with MQTT") >= 0) ||
				(text.indexOf("KMTronic Gateway with LAN") >= 0) ||
				(text.indexOf("Razberry") >= 0)
			) {
				$("#hardwarecontent #divlogin").show();
			}
			if (text.indexOf("Rtl433") >= 0) {
				$("#hardwarecontent #divrtl433").show();
			} else {
				$("#hardwarecontent #divrtl433").hide();
			}
			if (text.indexOf("MySensors Gateway with MQTT") >= 0) {
				$("#hardwarecontent #divmysensorsmqtt").show();
			}
			else if (text.indexOf("Enever") >= 0) {
				$("#hardwarecontent #divenever").show();
			}
			else if (text.indexOf("MQTT") >= 0) {
				$("#hardwarecontent #divmqtt").show();
				if (
					(text.indexOf("The Things Network (MQTT") >= 0)
					||(text.indexOf("OctoPrint") >= 0)
				) {
					$("#hardwarecontent #divmqtt #mqtt_publish").hide();
				}
				else {
					$("#hardwarecontent #divmqtt #mqtt_publish").show();
				}
			}
		}

		ShowHardware = function () {
			$('#modal').show();
			var htmlcontent = "";
			htmlcontent += $('#hardwaremain').html();
			$('#hardwarecontent').html(htmlcontent);
			$('#hardwarecontent').i18n();
			var oTable = $('#hardwaretable').dataTable({
				"sDom": '<"H"lfr>t<"F"ip>',
				columnDefs: [
					{
					targets: 1, // first column (0-based index)
					render: $.fn.dataTable.render.text()
					}
				],
				"aaSorting": [[0, "desc"]],
				"bSortClasses": false,
				"bProcessing": true,
				"bStateSave": true,
				"bJQueryUI": true,
				"aLengthMenu": [[25, 50, 100, -1], [25, 50, 100, "All"]],
				"iDisplayLength": 25,
				"sPaginationType": "full_numbers",
				language: $.DataTableLanguage
			});


			$("#hardwarecontent #hardwareparamstable #combotype").change(function () {
				UpdateHardwareParamControls();
			});

			$("#hardwarecontent #hardwareparamsmodeldenkovitcpdevices #combomodeldenkovitcpdevices").change(function () {
				UpdateHardwareParamControls();
			});

			$("#hardwarecontent #divi2clocal #hardwareparamsi2clocal #comboi2clocal").change(function () {
				UpdateHardwareParamControls();
			});


			$("#hardwarecontent #divbaudratep1 #combobaudratep1").change(function () {
				if ($("#hardwarecontent #divbaudratep1 #combobaudratep1 option:selected").val() == 0) {
					$("#hardwarecontent #divcrcp1 #disablecrcp1").prop("checked", 0);
					$("#hardwarecontent #divcrcp1").hide();
				}
				else {
					$("#hardwarecontent #divcrcp1 #disablecrcp1").prop("checked", 1);
					$("#hardwarecontent #divcrcp1").show();
				}
			});

			$("#hardwarecontent #divhttppoller #combomethod").change(function () {
				if ($("#hardwarecontent #divhttppoller #combomethod option:selected").val() == 0) {
					$("#hardwarecontent #hardwareparamshttp #divpostdatalabel").hide();
					$("#hardwarecontent #hardwareparamshttp #divpostdatatextarea").hide();
				}
				else {
					$("#hardwarecontent #hardwareparamshttp #divpostdatalabel").show();
					$("#hardwarecontent #hardwareparamshttp #divpostdatatextarea").show();
				}
			});

			$('#modal').hide();
			RefreshHardwareTable();
			UpdateHardwareParamControls();
		}

		function SortByName(a, b) {
			var aName = a.name.toLowerCase();
			var bName = b.name.toLowerCase();
			return ((aName < bName) ? -1 : ((aName > bName) ? 1 : 0));
		}

		$scope.$on('$destroy', function () {
			$(document).off("keydown.hwbtnkeys");
		});

		function init() {
			// Anchors styled as buttons are not keyboard operable by themselves. Delegated so
			// it also covers the ones living in the hidden sub-tab templates outside
			// #hardwarecontent, and re-bound defensively so re-entering the view cannot stack it.
			$(document).off("keydown.hwbtnkeys")
				.on("keydown.hwbtnkeys", "a.btn[role='button']", ActivateButtonOnKey);

			//global var
			$.devIdx = 0;
			$.extend($.myglobals, {
				HardwareTypesStr: [],
				HardwareI2CStr: [],
				SelectedHardwareIdx: 0
			});
			$scope.SerialPortStr = [];
			$scope.MakeGlobalConfig();

			//Get Serial devices
			$("#hardwareparamsserial #comboserialport").html("");
			$.ajax({
				url: "json.htm?type=command&param=serial_devices",
				async: false,
				dataType: 'json',
				success: function (data) {
					if (typeof data.result != 'undefined') {
						$.each(data.result, function (i, item) {
							var option = $('<option />');
							option.attr('value', item.value).text(item.name);
							$("#hardwareparamsserial #comboserialport").append(option);
						});
					}
				}
			});

			$('#hardwareparamsserial #comboserialport > option').each(function () {
				$scope.SerialPortStr.push($(this).text());
			});

			//Get hardware types
			$("#hardwareparamstable #combotype").html("");
			$.ajax({
				url: "json.htm?type=command&param=gethardwaretypes",
				async: false,
				dataType: 'json',
				success: function (data) {
					if (typeof data.result != 'undefined') {
						data.result.sort(SortByName);  // Plugins will not be in order so sort the array
						var i2cidx = 0, idx = 0;
						$.each(data.result, function (i, item) {
							$.myglobals.HardwareTypesStr[item.idx] = item.name;
							// Don't show I2C sensors
							if (item.name.indexOf("I2C sensor") != -1) {
								$.myglobals.HardwareI2CStr[item.idx] = item.name;
								i2cidx = idx;
								return true;
							}
							// Show other sensors
							var option = $('<option />');
							if (item.idx != 94) {
								option.attr('value', item.idx).text(item.name);
							}
							else {  // For Python Plugins build the input fields
								// Escape manifest-derived strings before HTML interpolation. The plugin and
								// param <description> elements are deliberately NOT escaped: they are documented
								// to contain intentional HTML markup (e.g. <h2>, <br/>).
								var escapeHtml = function (s) {
									return String(s).replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;').replace(/"/g, '&quot;').replace(/'/g, '&#39;');
								};
								option.attr('value', item.key).text(item.name);
								option.attr('id', item.key).text(item.name);
								var PluginParams = '<table class="display plugin" id="' + escapeHtml(item.key) + '" border="0" cellpadding="0" cellspacing="20"><tr><td> </td></tr>';
								if (item.wikiURL.length > 0) {
									PluginParams += '<tr><td align="right" style="width:110px"><span data-i18n="Wiki URL">Wiki URL</span>:</td>' +
										'<td><a href="' + escapeHtml(item.wikiURL) + '" target="_blank">' + escapeHtml(item.wikiURL) + '</a></td></tr>';
								}
								if (item.externalURL.length > 0) {
									PluginParams += '<tr><td align="right" style="width:110px"><span data-i18n="Product URL">Product URL</span>:</td>' +
										'<td><a href="' + escapeHtml(item.externalURL) + '" target="_blank">' + escapeHtml(item.externalURL) + '</a></td></tr>';
								}
								if (item.description.length > 0) {
									PluginParams += '<tr><td></td><td>' + item.description + '</td></tr>';
								}
								var currentGroup = "";
								var renderParam = function (param) {
									// Build the visibility markers before the description row is emitted. A
									// param's description belongs to its input, so one visible_when has to
									// govern both rows, otherwise the help text is left behind on its own
									// with no field under it.
									var visibleWhen = (typeof (param.visible_when) != "undefined") ? param.visible_when : "";
									var trStyle = visibleWhen ? ' style="display:none"' : '';
									var trAttr = visibleWhen ? ' data-visible-when="' + escapeHtml(param.visible_when) + '"' : '';
									if (typeof (param.description) != "undefined") {
										PluginParams += '<tr' + trStyle + trAttr + '><td></td><td>' + param.description + '</td></tr>';
									}
									PluginParams += '<tr' + trStyle + trAttr + '><td align="right" style="width:110px"><label id="lbl' + escapeHtml(param.field) + '"><span data-i18n="' + escapeHtml(param.label) + '">' + escapeHtml(param.label) + '</span>:</label></td>';
									var paramType = (typeof (param.type) != "undefined") ? param.type : "";
									var paramWidth = (typeof (param.width) != "undefined") ? param.width : "200px";
									if (typeof (param.options) != "undefined") {
										// Select dropdown
										PluginParams += '<td><select id="' + escapeHtml(param.field) + '" style="width:' + escapeHtml(paramWidth) + '" class="combobox ui-corner-all">';
										// A per-option default="true" wins; if none is set, fall back to selecting the
										// option whose value matches the param-level default.
										var hasOptionDefault = false;
										$.each(param.options, function (i, option) {
											if ((typeof (option.default) != "undefined") && (option.default == "true")) hasOptionDefault = true;
										});
										var fallbackValue = hasOptionDefault ? undefined : param.default;
										var selectedApplied = false;
										$.each(param.options, function (i, option) {
											PluginParams += '<option data-i18n="' + escapeHtml(option.label) + '" value="' + escapeHtml(option.value) + '"';
											var isDefault = hasOptionDefault
												? ((typeof (option.default) != "undefined") && (option.default == "true"))
												: ((typeof (fallbackValue) != "undefined") && (String(option.value) === String(fallbackValue)));
											if (isDefault && !selectedApplied) {
												PluginParams += ' selected';
												selectedApplied = true;
											}
											PluginParams += '>' + escapeHtml(option.label) + '</option>';
										});
										PluginParams += '</select></td>';
									}
									else if (paramType === "boolean") {
										var checked = (typeof (param.default) != "undefined" && param.default === "true") ? ' checked' : '';
										PluginParams += '<td><input type="checkbox" id="' + escapeHtml(param.field) + '"' + checked + ' /><label for="' + escapeHtml(param.field) + '"></label></td>';
									}
									else if (paramType === "device") {
										// Filled with the Domoticz devices after the table is in the page
										PluginParams += '<td><select id="' + escapeHtml(param.field) + '" data-device-filter="' + escapeHtml((typeof (param.filter) != "undefined") ? param.filter : "") + '" style="width:' + escapeHtml(paramWidth) + '" class="combobox ui-corner-all plugin-device-picker"><option value="">-</option></select></td>';
									}
									else if (paramType === "number") {
										var minAttr = (typeof (param.min) != "undefined") ? ' min="' + escapeHtml(param.min) + '"' : '';
										var maxAttr = (typeof (param.max) != "undefined") ? ' max="' + escapeHtml(param.max) + '"' : '';
										var stepAttr = (typeof (param.step) != "undefined") ? ' step="' + escapeHtml(param.step) + '"' : '';
										var defaultVal = (typeof (param.default) != "undefined") ? param.default : '';
										PluginParams += '<td><input type="number" id="' + escapeHtml(param.field) + '" autocomplete="off" style="width:' + escapeHtml(paramWidth) + '; padding: .2em;" class="text ui-widget-content ui-corner-all"' +
											minAttr + maxAttr + stepAttr + ' value="' + escapeHtml(defaultVal) + '"';
										if ((typeof (param.required) != "undefined") && (param.required == "true")) PluginParams += ' required';
										PluginParams += ' /></td>';
									}
									else if (paramType === "slider") {
										var sliderMin = (typeof (param.min) != "undefined") ? parseInt(param.min) : 0;
										var sliderMax = (typeof (param.max) != "undefined") ? parseInt(param.max) : 100;
										var sliderDefault = (typeof (param.default) != "undefined") ? parseInt(param.default) : sliderMin;
										PluginParams += '<td>' +
											'<div style="display:inline-block; width:' + escapeHtml(paramWidth) + '; position:relative; height:16px; vertical-align:middle; margin-right:10px;">' +
											'<div class="dimslider" id="slider_' + escapeHtml(param.field) + '" data-min="' + sliderMin + '" data-max="' + sliderMax + '" data-field="' + escapeHtml(param.field) + '"></div>' +
											'</div>' +
											'<input type="hidden" id="' + escapeHtml(param.field) + '" class="slider-value" value="' + sliderDefault + '" />' +
											'<span id="sliderval_' + escapeHtml(param.field) + '" style="display:inline-block; min-width:30px; text-align:center; vertical-align:middle;">' + sliderDefault + '</span>' +
											'</td>';
									}
									else if (param.field == "SerialPort") {
										PluginParams += '<td><select id="' + escapeHtml(param.field) + '" style="width:' + escapeHtml(paramWidth) + '" class="combobox ui-corner-all">';
										$.each($("#hardwareparamsserial #comboserialport > option"), function (i, option) {
											PluginParams += '<option data-i18n="' + option.innerText + '" value="' + option.innerText + '"';
											PluginParams += '>' + option.innerText + '</option>';
										});
										PluginParams += '</select></td>';
									}
									else {
										PluginParams += '<td>';
										var nbRows = parseInt(param.rows);
										if (nbRows >= 0) {
											PluginParams += '<textarea id="' + escapeHtml(param.field) + '" autocomplete="off" style="width:' + escapeHtml(paramWidth) + '; padding: .2em;" class="text ui-widget-content ui-corner-all" rows="' + nbRows + '" ';
											if ((typeof (param.required) != "undefined") && (param.required == "true")) PluginParams += 'required';
											PluginParams += '>';
											if (typeof (param.default) != "undefined") PluginParams += escapeHtml(param.default);
											PluginParams += '</textarea>';
										} else {
											if ((typeof (param.password) != "undefined") && (String(param.password).toLowerCase() == "true" || String(param.password) == "1"))
												PluginParams += '<input type="password" ';
											else
												PluginParams += '<input type="text" ';
											PluginParams += 'id="' + escapeHtml(param.field) + '" autocomplete="off" style="width:' + escapeHtml(paramWidth) + '; padding: .2em;" class="text ui-widget-content ui-corner-all" ';
											if (typeof (param.default) != "undefined") PluginParams += 'value="' + escapeHtml(param.default) + '"';
											if ((typeof (param.required) != "undefined") && (param.required == "true")) PluginParams += ' required';
											PluginParams += ' />';
										}
										PluginParams += '</td>';
									}
									PluginParams += '</tr>';
								};

								$.each(item.parameters, function (i, param) {
									var paramGroup = (typeof (param.group) != "undefined") ? param.group : "";
									if (paramGroup !== currentGroup) {
										if (currentGroup !== "") {
											// Close previous group table
											PluginParams += '</table></div></td></tr>';
										}
										if (paramGroup !== "") {
											// Open new collapsible group
											PluginParams += '<tr class="plugin-group-row"><td colspan="2">' +
												'<div class="plugin-group" style="margin:5px 0; cursor:pointer;" onclick="var t=$(this).next(); t.toggle(); $(this).find(\'.fa\').toggleClass(\'fa-chevron-right fa-chevron-down\');">' +
												'<i class="fa fa-chevron-right" style="margin-right:5px;"></i><b>' + escapeHtml(paramGroup) + '</b></div>' +
												'<div style="display:none;"><table class="display" border="0" cellpadding="0" cellspacing="5">';
										}
										currentGroup = paramGroup;
									}
									renderParam(param);
								});
								if (currentGroup !== "") {
									// Close last group table
									PluginParams += '</table></div></td></tr>';
								}
								PluginParams += '</table>';
								$("#divpythonplugin").append(PluginParams);
								FillPluginDevicePickers($("#divpythonplugin").children("table").last());
							}
							$("#hardwareparamstable #combotype").append(option);
							idx++;
						});
						// regroup I2C sensors under index 1000
						var option = $('<option />');
						option.attr('value', 1000).text("I2C sensors");
						option.insertAfter('#hardwareparamstable #combotype :nth-child(' + i2cidx + ')')
					}
				}
			});

			//Build I2C devices combo
			$("#hardwareparamsi2clocal #comboi2clocal").html("");
			$.each($.myglobals.HardwareI2CStr, function (idx, name) {
				if (name) {
					var option = $('<option />');
					option.attr('value', idx).text(name);
					$("#hardwareparamsi2clocal #comboi2clocal").append(option);
				}
			});

			ShowHardware();
		}

		$scope.$on('$viewContentLoaded', function(){
			$timeout(init);
		});
	});
});
