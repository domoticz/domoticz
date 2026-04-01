define(['app'], function (app) {
	app.controller('SetupController', ['$scope', '$rootScope', '$window', '$location', '$http', '$interval', 'md5', function ($scope, $rootScope, $window, $location, $http, $interval, md5) {
		
		$scope.GetGeoLocation = function () {
			$("#dialog-findlatlong").dialog("open");
		}

		$scope.AllowNewHardware = function (minutes) {
			$.ajax({
				url: "json.htm?type=command&param=allownewhardware&timeout=" + minutes,
				async: false,
				dataType: 'json',
				success: function (data) {
					SwitchLayout('Log');
					var msg = $.t('Allowing new sensors for ') + minutes + ' ' + $.t('Minutes');
					ShowNotify(msg, 3000);
				}
			});
		}

		$scope.TestNotification = function (subsystem) {
			var extraparams = "";
			switch (subsystem) {
				case "clickatell":
					var ClickatellAPI = encodeURIComponent($("#smstable #ClickatellAPI").val());
					var ClickatellTo = encodeURIComponent($("#smstable #ClickatellTo").val());
					if (ClickatellAPI == "" || ClickatellTo == "") {
						ShowNotify($.t('All Clickatell fields are required!...'), 3500, true);
						return;
					}
					extraparams = "ClickatellAPI=" + ClickatellAPI + "&ClickatellTo=" + ClickatellTo;
					var ClickatellFrom = encodeURIComponent($("#smstable #ClickatellFrom").val());
					if (ClickatellFrom != "") {
						extraparams = extraparams + "&ClickatellFrom=" + ClickatellFrom;
					}
					break;
				case "http":
					var HTTPField1 = encodeURIComponent($("#httptable #HTTPField1").val());
					var HTTPField2 = encodeURIComponent($("#httptable #HTTPField2").val());
					var HTTPField3 = encodeURIComponent($("#httptable #HTTPField3").val());
					var HTTPField4 = encodeURIComponent($("#httptable #HTTPField4").val());
					var HTTPTo = encodeURIComponent($("#httptable #HTTPTo").val());
					var HTTPURL = encodeURIComponent($("#httptable #HTTPURL").val());
					var HTTPPostData = encodeURIComponent($("#httptable #HTTPPostData").val());
					var HTTPPostHeaders = encodeURIComponent($("#httptable #HTTPPostHeaders").val());
					var HTTPPostContentType = encodeURIComponent($("#httptable #HTTPPostContentType").val());
					if (HTTPPostData != "" && HTTPPostContentType == "") {
						ShowNotify($.t('Please specify the content type...'), 3500, true);
						return;
					}
					if (HTTPURL == "") {
						ShowNotify($.t('Please specify the base URL!...'), 3500, true);
						return;
					}
					extraparams =
						"HTTPField1=" + HTTPField1 +
						"&HTTPField2=" + HTTPField2 +
						"&HTTPField3=" + HTTPField3 +
						"&HTTPField4=" + HTTPField4 +
						"&HTTPTo=" + HTTPTo +
						"&HTTPURL=" + HTTPURL +
						"&HTTPPostData=" + HTTPPostData +
						"&HTTPPostContentType=" + HTTPPostContentType +
						"&HTTPPostHeaders=" + HTTPPostHeaders;
					break;
				case "prowl":
					var ProwlAPI = encodeURIComponent($("#prowltable #ProwlAPI").val());
					if (ProwlAPI == "") {
						ShowNotify($.t('Please enter the API key!...'), 3500, true);
						return;
					}
					extraparams = "ProwlAPI=" + ProwlAPI;
					break;
				case "pushbullet":
					var PushbulletAPI = encodeURIComponent($("#pushbullettable #PushbulletAPI").val());
					if (PushbulletAPI == "") {
						ShowNotify($.t('Please enter the API key!...'), 3500, true);
						return;
					}
					extraparams = "PushbulletAPI=" + PushbulletAPI;
					break;
                                case "telegram":
                                        var TelegramAPI = encodeURIComponent($("#telegramtable #TelegramAPI").val());
                                        if (TelegramAPI == "") {
                                                ShowNotify($.t('Please enter the API key!...'), 3500, true);
                                                return;
                                        }
                                        extraparams = "TelegramAPI=" + TelegramAPI;
                                        break;
				case "pushsafer":
					var PushsaferAPI = encodeURIComponent($("#pushsafertable #PushsaferAPI").val());
					var PushsaferImage = encodeURIComponent($("#pushsafertable #PushsaferImage").val());
					if (PushsaferAPI == "") {
						ShowNotify($.t('Please enter the API key!...'), 3500, true);
						return;
					}
					extraparams = "PushsaferAPI=" + PushsaferAPI + "&PushsaferImage=" + PushsaferImage;
					break;
				case "pushover":
					var POAPI = encodeURIComponent($("#pushovertable #PushoverAPI").val());
					if (POAPI == "") {
						ShowNotify($.t('Please enter the API key!...'), 3500, true);
						return;
					}
					var POUSERID = encodeURIComponent($("#pushovertable #PushoverUser").val());
					if (POUSERID == "") {
						ShowNotify($.t('Please enter the user id!...'), 3500, true);
						return;
					}
					extraparams = "PushoverAPI=" + POAPI + "&PushoverUser=" + POUSERID;
					break;
				case "pushalot":
					var PushAlotAPI = encodeURIComponent($("#pushalottable #PushALotAPI").val());
					if (PushAlotAPI == "") {
						ShowNotify($.t('Please enter the API key!...'), 3500, true);
						return;
					}
					extraparams = "PushAlotAPI=" + PushAlotAPI;
					break;
				case "email":
					var EmailServer = encodeURIComponent($("#emailtable #EmailServer").val());
					if (EmailServer == "") {
						ShowNotify($.t('Invalid Email Settings...'), 2000, true);
						return;
					}
					var EmailPort = encodeURIComponent($("#emailtable #EmailPort").val());
					if (EmailPort == "") {
						ShowNotify($.t('Invalid Email Settings...'), 2000, true);
						return;
					}
					var EmailFrom = encodeURIComponent($("#emailtable #EmailFrom").val());
					var EmailTo = encodeURIComponent($("#emailtable #EmailTo").val());
					var EmailUsername = encodeURIComponent($("#emailtable #EmailUsername").val());
					var EmailPassword = encodeURIComponent($("#emailtable #EmailPassword").val());
					if ((EmailFrom == "") || (EmailTo == "")) {
						ShowNotify($.t('Invalid Email From/To Settings...'), 2000, true);
						return;
					}
					if ((EmailUsername != "") && (EmailPassword == "")) {
						ShowNotify($.t('Please enter an Email Password...'), 2000, true);
						return;
					}
					extraparams = "EmailServer=" + EmailServer + "&EmailPort=" + EmailPort + "&EmailFrom=" + EmailFrom + "&EmailTo=" + EmailTo + "&EmailUsername=" + EmailUsername + "&EmailPassword=" + EmailPassword;
					break;
				case "kodi":
					if ($("#koditable #KodiIPAddress").val() == "") $("#koditable #KodiIPAddress").val("224.0.0.1");
					if (($("#koditable #KodiPort").val() == "") || !$.isNumeric($("#koditable #KodiPort").val())) $("#koditable #KodiPort").val("9777");
					if (($("#koditable #KodiTimeToLive").val() == "") || !$.isNumeric($("#koditable #KodiTimeToLive").val())) $("#koditable #KodiTimeToLive").val("5");
					extraparams = 'KodiIPAddress=' + $("#koditable #KodiIPAddress").val() + '&KodiPort=' + $("#koditable #KodiPort").val() + "&KodiTimeToLive=" + $("#koditable #KodiTimeToLive").val();
					break;
				case "lms":
					if (($("#lmstable #LmsDuration").val() == "") || !$.isNumeric($("#lmstable #LmsDuration").val())) $("#lmstable #LmsDuration").val("5");
					var LmsPlayerMac = encodeURIComponent($("#lmstable #LmsPlayerMac").val());
					var LmsDuration = encodeURIComponent($("#lmstable #LmsDuration").val());
					if (LmsPlayerMac == "" || LmsDuration == "") {
						ShowNotify($.t('All Logitech Media Server fields are required!...'), 3500, true);
						return;
					}
					extraparams = 'LmsPlayerMac=' + $("#lmstable #LmsPlayerMac").val() + '&LmsDuration=' + $("#lmstable #LmsDuration").val();
					break;
				case "fcm":
					var FCMClientEmail = encodeURIComponent($("#gcmtable #FCMClientEmail").val());
					var FCMPrivateKey = encodeURIComponent($("#gcmtable #FCMPrivateKey").val());
					var FCMProjectId = encodeURIComponent($("#gcmtable #FCMProjectId").val());
					if (FCMClientEmail == "" || FCMPrivateKey == "" || FCMProjectId == "") {
						ShowNotify($.t('All Firebase fields are required!...'), 3500, true);
						return;
					}
					extraparams = "FCMClientEmail=" + FCMClientEmail + "&FCMPrivateKey=" + FCMPrivateKey + "&FCMProjectId=" + FCMProjectId;
					break;
				default:
					return;
			}
			$.ajax({
				url: "json.htm?type=command&param=testnotification&subsystem=" + subsystem + "&" + extraparams,
				async: false,
				dataType: 'json',
				success: function (data) {
					if (data.status != "OK") {
						HideNotify();
						if ((subsystem == "http") || (subsystem == "kodi") || (subsystem == "lms") || (subsystem == "fcm")) {
							ShowNotify($.t('Problem Sending Notification'), 3000, true);
						}
						else if (subsystem == "email") {
							ShowNotify($.t('Problem sending Email, please check credentials!'), 3000, true);
						}
						else {
							ShowNotify($.t('Problem sending notification, please check the API key!'), 3000, true);
						}
						return;
					}
					else {
						HideNotify();
						ShowNotify($.t('Notification sent!<br>Should arrive at your device soon...'), 3000);
					}
				},
				error: function () {
					HideNotify();
					if (subsystem == "email") {
						ShowNotify($.t('Invalid Email Settings...'), 3000, true);
					}
					else {
						ShowNotify($.t('Problem sending notification, please check the API key!'), 3000, true);
					}
				}
			});
		}

		$scope.ShowSettings = function () {
			var sunRise = "";
			var sunSet = "";
			$.ajax({
				url: "json.htm?type=command&param=getSunRiseSet",
				async: false,
				dataType: 'json',
				success: function (data) {
					if (typeof data.Sunrise != 'undefined') {
						sunRise = data.Sunrise;
						sunSet = data.Sunset;
					}
				}
			});

			var suntext = "";
			if (sunRise != "") {
				suntext = '<br>' + $.t('SunRise') + ': ' + sunRise + ', ' + $.t('SunSet') + ': ' + sunSet + '<br><br>\n';
				$("#sunriseset").html(suntext);
			}

			//Get Themes
			var actTheme = "default";
			$.ajax({
				url: "json.htm?type=command&param=getthemes",
				async: false,
				dataType: 'json',
				success: function (data) {
					if (typeof data.result != 'undefined') {
						actTheme = data.acttheme;
						$("#settingscontent #combothemes").html("");
						$.each(data.result, function (i, item) {
							var option = $('<option />');
							option.attr('value', item.theme).text(item.theme);
							$("#settingscontent #combothemes").append(option);
						});
					}
				}
			});

			//Get Languages
			$.ajax({
				url: "json.htm?type=command&param=getlanguages",
				async: false,
				dataType: 'json',
				success: function (data) {
					if (typeof data.result != 'undefined') {
						$("#settingscontent #combolanguages").html("");
						$.each(data.result, function (language, langcode) {
							var option = $('<option />');
							option.attr('value', langcode).text(language);
							$("#settingscontent #combolanguages").append(option);
						});
					}
				}
			});

			//Get Timer Plans
			$.ajax({
				url: "json.htm?type=command&param=gettimerplans",
				async: false,
				dataType: 'json',
				success: function (data) {
					if (typeof data.result != 'undefined') {
						$("#settingscontent #comboTimerplan").html("");
						$.each(data.result, function (i, item) {
							var option = $('<option />');
							option.attr('value', item.idx).text(item.Name);
							$("#settingscontent #comboTimerplan").append(option);
						});
					}
				}
			});
			
			//Get Dynamic Price devices
			$.ajax({
				url: "json.htm?type=command&param=getdynamicpricedevices",
				async: false,
				dataType: 'json',
				success: function (data) {
					if (typeof data.result != 'undefined') {
						var $comboEP = $("#comboDPElectricity");
						var $comboEG = $("#comboDPGas");
						$.each(data.result, function (i, item) {
							$comboEP.append($("<option />").val(item.idx).text(item.Name));
							$comboEG.append($("<option />").val(item.idx).text(item.Name));
						});
					}
				}
			});
			
			//Populate Energy Dashboard Devices
			$.ajax({
				url: "json.htm?displaydisabled=1&displayhidden=1&filter=all&param=getdevices&type=command&used=true&order=Name",
				async: false,
				dataType: 'json',
				success: function (data) {
					if (typeof data.result != 'undefined') {
						
						let listP1 = [];
						let listGas = [];
						let listWater = [];
						let listSolar = [];
						let listBatteryWatt = [];
						let listBatterySoc = [];
						let listBatteryVolt = [];
						let listBatteryEnergy = [];
						let listText = [];
						let listExtra = [];
						let listTemperatureSensors = [];
						
						let $comboEP1 = $("#comboEP1");
						let $comboEGas = $("#comboEGas");
						let $comboEWater = $("#comboEWater");

						let $comboESolar = $("#comboESolar");

						let $comboEBatteryWatt = $("#comboEBatteryWatt");
						let $comboEBatterySoc = $("#comboEBatterySoc");
						let $comboEBatteryVolt = $("#comboEBatteryVolt");
					let $comboEBatteryEnergyIn = $("#comboEBatteryEnergyIn");
					let $comboEBatteryEnergyOut = $("#comboEBatteryEnergyOut");

						let $comboEText = $("#comboETextSensor");
						let $comboEExtra1 = $("#comboEExtra1");
						let $comboEExtra2 = $("#comboEExtra2");
						let $comboEExtra3 = $("#comboEExtra3");
						let $comboEOutsideTempSensor = $("#comboEOutsideTempSensor");
						
						$.each(data.result, function (i, item) {
							if (item.Type != "Group") {
								if (item.hasOwnProperty("SwitchTypeVal")) {
									SwitchTypeVal = parseInt(item["SwitchTypeVal"]);
								}

								if ((item.Type == "P1 Smart Meter")&&(item.SubType == "Energy")) {
									listP1.push({"idx": item.idx, "name": " " + item.Name});
									listBatteryEnergy.push({"idx": item.idx, "name": " " + item.Name});
								}
								else if ((item.Type == "P1 Smart Meter")&&(item.SubType == "Gas")) {
									listGas.push({"idx": item.idx, "name": item.Name});
								}
								else if (item.Type == "RFXMeter") {
									if (SwitchTypeVal == 1) {
										listGas.push({"idx": item.idx, "name": item.Name});
									}
									else if (SwitchTypeVal == 2) {
										listWater.push({"idx": item.idx, "name": item.Name});
									}
									else {
										listExtra.push({"idx": item.idx, "name": item.Name});
									}
								}
								else if (item.Type == "Setpoint") {
									listBatteryWatt.push({"idx": item.idx, "name": item.Name});
									listExtra.push({"idx": item.idx, "name": item.Name});
								}
								else if (item.Type.startsWith("Temp")) {
									listTemperatureSensors.push({"idx": item.idx, "name": item.Name});
								}
								else if (item.Type == "General") {
									if (item.SubType == "Counter Incremental") {
										if (SwitchTypeVal == 1) {
											listGas.push({"idx": item.idx, "name": item.Name});
										}
										else if (SwitchTypeVal == 2) {
											listWater.push({"idx": item.idx, "name": item.Name});
										}
										else {
											listExtra.push({"idx": item.idx, "name": item.Name});
										}
									}
									else if (item.SubType == "Percentage") {
										listBatterySoc.push({"idx": item.idx, "name": item.Name});
										listExtra.push({"idx": item.idx, "name": item.Name});
									}
									else if (item.SubType == "Voltage") {
										listBatteryVolt.push({"idx": item.idx, "name": item.Name});
										listExtra.push({"idx": item.idx, "name": item.Name});
									}
									else if (item.SubType == "Text") {
										listText.push({"idx": item.idx, "name": item.Name});
										listExtra.push({"idx": item.idx, "name": item.Name});
									}
									else if (item.SubType == "kWh") {
										listP1.push({"idx": item.idx, "name": item.Name});
										listSolar.push({"idx": item.idx, "name": item.Name});
										listBatteryWatt.push({"idx": item.idx, "name": item.Name});
										listBatteryEnergy.push({"idx": item.idx, "name": item.Name});
										listExtra.push({"idx": item.idx, "name": item.Name});
									} else {
										listExtra.push({"idx": item.idx, "name": item.Name});
									}
								}
								else if ((item.Type == "Usage")&&(item.SubType == "Electric")) {
									listSolar.push({"idx": item.idx, "name": item.Name});
									listBatteryWatt.push({"idx": item.idx, "name": item.Name});
									listExtra.push({"idx": item.idx, "name": item.Name});
								} else {
									listExtra.push({"idx": item.idx, "name": item.Name});
								}
							}
						});
						listP1.sort((a,b) => (a.name.toLowerCase() > b.name.toLowerCase()) ? 1 : ((b.name.toLowerCase() > a.name.toLowerCase()) ? -1 : 0));
						listGas.sort((a,b) => (a.name.toLowerCase() > b.name.toLowerCase()) ? 1 : ((b.name.toLowerCase() > a.name.toLowerCase()) ? -1 : 0));
						listWater.sort((a,b) => (a.name.toLowerCase() > b.name.toLowerCase()) ? 1 : ((b.name.toLowerCase() > a.name.toLowerCase()) ? -1 : 0));
						listSolar.sort((a,b) => (a.name.toLowerCase() > b.name.toLowerCase()) ? 1 : ((b.name.toLowerCase() > a.name.toLowerCase()) ? -1 : 0));
						listBatteryWatt.sort((a,b) => (a.name.toLowerCase() > b.name.toLowerCase()) ? 1 : ((b.name.toLowerCase() > a.name.toLowerCase()) ? -1 : 0));
						listBatterySoc.sort((a,b) => (a.name.toLowerCase() > b.name.toLowerCase()) ? 1 : ((b.name.toLowerCase() > a.name.toLowerCase()) ? -1 : 0));
						listBatteryVolt.sort((a,b) => (a.name.toLowerCase() > b.name.toLowerCase()) ? 1 : ((b.name.toLowerCase() > a.name.toLowerCase()) ? -1 : 0));
					listBatteryEnergy.sort((a,b) => (a.name.toLowerCase() > b.name.toLowerCase()) ? 1 : ((b.name.toLowerCase() > a.name.toLowerCase()) ? -1 : 0));
						listText.sort((a,b) => (a.name.toLowerCase() > b.name.toLowerCase()) ? 1 : ((b.name.toLowerCase() > a.name.toLowerCase()) ? -1 : 0));
						listExtra.sort((a,b) => (a.name.toLowerCase() > b.name.toLowerCase()) ? 1 : ((b.name.toLowerCase() > a.name.toLowerCase()) ? -1 : 0));
						listTemperatureSensors.sort((a,b) => (a.name.toLowerCase() > b.name.toLowerCase()) ? 1 : ((b.name.toLowerCase() > a.name.toLowerCase()) ? -1 : 0));

						$.each(listP1, function (i, item) {
							$comboEP1.append($("<option />").val(item.idx).text(item.name));
						});
						$.each(listGas, function (i, item) {
							$comboEGas.append($("<option />").val(item.idx).text(item.name));
						});
						$.each(listWater, function (i, item) {
							$comboEWater.append($("<option />").val(item.idx).text(item.name));
						});
						$.each(listSolar, function (i, item) {
							$comboESolar.append($("<option />").val(item.idx).text(item.name));
						});
						$.each(listBatteryWatt, function (i, item) {
							$comboEBatteryWatt.append($("<option />").val(item.idx).text(item.name));
						});
						$.each(listBatterySoc, function (i, item) {
							$comboEBatterySoc.append($("<option />").val(item.idx).text(item.name));
						});
						$.each(listBatteryVolt, function (i, item) {
							$comboEBatteryVolt.append($("<option />").val(item.idx).text(item.name));
						});
					$.each(listBatteryEnergy, function (i, item) {
						$comboEBatteryEnergyIn.append($("<option />").val(item.idx).text(item.name));
						$comboEBatteryEnergyOut.append($("<option />").val(item.idx).text(item.name));
					});
						// Airco kWh meters: checkbox list, selected idx values are kept in a hidden comma separated field
						let $aircoList = $("#EAircoList");
						// every kWh style meter: the P1 / kWh list plus Energy type devices and energy counters
						let listAirco = listP1.slice();
						$.each(data.result, function (j, item) {
							if (item.Type == "Group") { return; }
							let isEnergy = (item.Type == "Energy") || (item.Type == "Current/Energy") ||
								((item.Type == "RFXMeter") && (parseInt(item.SwitchTypeVal) === 0));
							if (isEnergy && !listAirco.some(function (a) { return a.idx == item.idx; })) {
								listAirco.push({"idx": item.idx, "name": item.Name});
							}
						});
						listAirco.sort((a,b) => (a.name.trim().toLowerCase() > b.name.trim().toLowerCase()) ? 1 : ((b.name.trim().toLowerCase() > a.name.trim().toLowerCase()) ? -1 : 0));
						// selected meters are shown as a list with a delete icon, the rest stay in the dropdown below it
						let aircoSelected = [];
						let $aircoCombo = $("#comboEAirco");
						function syncAirco() {
							$("#EAirco").val(aircoSelected.join(","));
							$aircoList.empty();
							$aircoCombo.empty().append($("<option />").val("-1").text($.t("Add...")));
							$.each(listAirco, function (j, dev) {
								if (aircoSelected.indexOf(parseInt(dev.idx)) != -1) {
									// one small table row: the name on the left, the delete icon at the right edge of the dropdown width
									// same look as the Actions list in the dynamic dashboard widget settings (dd-al-* classes)
									let $row = $("<div class='dd-al-item eairco-row' />").css({ width: "380px", boxSizing: "border-box", marginBottom: "3px" });
									$row.append($("<span class='dd-al-label' />").text(dev.name.trim()));
									$row.append($("<i class='fa-solid fa-trash dd-al-action-icon dd-al-delete-icon eairco-del' />").attr("data-idx", dev.idx).attr("title", $.t("Remove")));
									$aircoList.append($row);
								} else {
									$aircoCombo.append($("<option />").val(dev.idx).text(dev.name.trim()));
								}
							});
							$aircoCombo.val("-1");
						}
						$scope.SetAircoSelection = function (ids) {
							aircoSelected = [];
							$.each(ids, function (j, id) {
								id = parseInt(id);
								// a deleted device has no entry in the list and drops out
								if (listAirco.some(function (a) { return parseInt(a.idx) === id; }) && aircoSelected.indexOf(id) == -1) {
									aircoSelected.push(id);
								}
							});
							syncAirco();
						};
						$aircoCombo.on("change", function () {
							let id = parseInt($aircoCombo.val());
							if (id > 0 && aircoSelected.indexOf(id) == -1) {
								aircoSelected.push(id);
								syncAirco();
							}
						});
						$aircoList.on("click", ".eairco-del", function () {
							let id = parseInt($(this).attr("data-idx"));
							aircoSelected = aircoSelected.filter(function (x) { return x !== id; });
							syncAirco();
						});
						syncAirco();
						$.each(listText, function (i, item) {
							$comboEText.append($("<option />").val(item.idx).text(item.name));
						});
						$.each(listExtra, function (i, item) {
							$comboEExtra1.append($("<option />").val(item.idx).text(item.name));
							$comboEExtra2.append($("<option />").val(item.idx).text(item.name));
							$comboEExtra3.append($("<option />").val(item.idx).text(item.name));
						});
						$.each(listTemperatureSensors, function (i, item) {
							$comboEOutsideTempSensor.append($("<option />").val(item.idx).text(item.name));
						});
					}
				}
			});
			
			$.ajax({
				url: "json.htm?type=command&param=getsettings",
				async: false,
				dataType: 'json',
				success: function (data) {
					if (typeof data.Location != 'undefined') {
						$("#locationtable #Latitude").val(data.Location.Latitude);
						$("#locationtable #Longitude").val(data.Location.Longitude);
					}
					$("#locationtable #CurrencySymbol").val(data.Currency);
					if (typeof data.ProwlEnabled != 'undefined') {
						$("#prowltable #ProwlEnabled").prop('checked', data.ProwlEnabled == 1);
					}
					if (typeof data.ProwlAPI != 'undefined') {
						$("#prowltable #ProwlAPI").val(data.ProwlAPI);
					}
					if (typeof data.PushbulletEnabled != 'undefined') {
						$("#pushbullettable #PushbulletEnabled").prop('checked', data.PushbulletEnabled == 1);
					}
					if (typeof data.PushbulletAPI != 'undefined') {
						$("#pushbullettable #PushbulletAPI").val(data.PushbulletAPI);
					}
					if (typeof data.TelegramEnabled != 'undefined') {
							$("#telegramtable #TelegramEnabled").prop('checked', data.TelegramEnabled == 1);
					}
					if (typeof data.TelegramAPI != 'undefined') {
							$("#telegramtable #TelegramAPI").val(data.TelegramAPI);
					}
					if (typeof data.TelegramChat != 'undefined') {
							$("#telegramtable #TelegramChat").val(data.TelegramChat);
					}
					if (typeof data.PushsaferEnabled != 'undefined') {
						$("#pushsafertable #PushsaferEnabled").prop('checked', data.PushsaferEnabled == 1);
					}
					if (typeof data.PushsaferAPI != 'undefined') {
						$("#pushsafertable #PushsaferAPI").val(data.PushsaferAPI);
					}
					if (typeof data.PushsaferImage != 'undefined') {
						$("#pushsafertable #PushsaferImage").val(data.PushsaferImage);
					}
					if (typeof data.PushoverEnabled != 'undefined') {
						$("#pushovertable #PushoverEnabled").prop('checked', data.PushoverEnabled == 1);
					}
					if (typeof data.PushoverAPI != 'undefined') {
						$("#pushovertable #PushoverAPI").val(data.PushoverAPI);
					}
					if (typeof data.PushoverUser != 'undefined') {
						$("#pushovertable #PushoverUser").val(data.PushoverUser);
					}
					if (typeof data.PushALotEnabled != 'undefined') {
						$("#pushalottable #PushALotEnabled").prop('checked', data.PushALotEnabled == 1);
					}
					if (typeof data.PushALotAPI != 'undefined') {
						$("#pushalottable #PushALotAPI").val(data.PushALotAPI);
					}
					if (typeof data.ClickatellEnabled != 'undefined') {
						$("#smstable #ClickatellEnabled").prop('checked', data.ClickatellEnabled == 1);
					}
					if (typeof data.ClickatellAPI != 'undefined') {
						$("#smstable #ClickatellAPI").val(atob(data.ClickatellAPI));
					}
					if (typeof data.ClickatellTo != 'undefined') {
						$("#smstable #ClickatellTo").val(atob(data.ClickatellTo));
					}
					if (typeof data.ClickatellFrom != 'undefined') {
						$("#smstable #ClickatellFrom").val(atob(data.ClickatellFrom));
					}

					if (typeof data.HTTPEnabled != 'undefined') {
						$("#httptable #HTTPEnabled").prop('checked', data.HTTPEnabled == 1);
					}
					if (typeof data.HTTPField1 != 'undefined') {
						$("#httptable #HTTPField1").val(atob(data.HTTPField1));
					}
					if (typeof data.HTTPField2 != 'undefined') {
						$("#httptable #HTTPField2").val(atob(data.HTTPField2));
					}
					if (typeof data.HTTPField3 != 'undefined') {
						$("#httptable #HTTPField3").val(atob(data.HTTPField3));
					}
					if (typeof data.HTTPField4 != 'undefined') {
						$("#httptable #HTTPField4").val(atob(data.HTTPField4));
					}
					if (typeof data.HTTPTo != 'undefined') {
						$("#httptable #HTTPTo").val(atob(data.HTTPTo));
					}
					if (typeof data.HTTPURL != 'undefined') {
						$("#httptable #HTTPURL").val(atob(data.HTTPURL));
					}
					if (typeof data.HTTPPostData != 'undefined') {
						$("#httptable #HTTPPostData").val(atob(data.HTTPPostData));
					}
					if (typeof data.HTTPPostContentType != 'undefined') {
						$("#httptable #HTTPPostContentType").val(atob(data.HTTPPostContentType));
					}
					if (typeof data.HTTPPostHeaders != 'undefined') {
						$("#httptable #HTTPPostHeaders").val(atob(data.HTTPPostHeaders));
					}

					if (typeof data.KodiEnabled != 'undefined') {
						$("#koditable #KodiEnabled").prop('checked', data.KodiEnabled == 1);
					}
					$("#koditable #KodiIPAddress").val("224.0.0.1");
					if (typeof data.KodiIPAddress != 'undefined') {
						$("#koditable #KodiIPAddress").val(data.KodiIPAddress);
					}
					$("#koditable #KodiPort").val("9777");
					if (typeof data.KodiPort != 'undefined') {
						$("#koditable #KodiPort").val(data.KodiPort);
					}
					$("#koditable #KodiTimeToLive").val("5");
					if (typeof data.KodiTimeToLive != 'undefined') {
						$("#koditable #KodiTimeToLive").val(data.KodiTimeToLive);
					}

					if (typeof data.LmsEnabled != 'undefined') {
						$("#lmstable #LmsEnabled").prop('checked', data.LmsEnabled == 1);
					}
					if (typeof data.LmsPlayerMac != 'undefined') {
						$("#lmstable #LmsPlayerMac").val(data.LmsPlayerMac);
					}
					$("#lmstable #LmsDuration").val("5");
					if (typeof data.LmsDuration != 'undefined') {
						$("#lmstable #LmsDuration").val(data.LmsDuration);
					}
					if (typeof data.FCMEnabled != 'undefined') {
						$("#gcmtable #FCMEnabled").prop('checked', data.FCMEnabled == 1);
					}
					if (typeof data.FCMClientEmail != 'undefined') {
						$("#gcmtable #FCMClientEmail").val(data.FCMClientEmail);
					}
					if (typeof data.FCMPrivateKey != 'undefined') {
						$("#gcmtable #FCMPrivateKey").val(atob(data.FCMPrivateKey));
					}
					if (typeof data.FCMProjectId != 'undefined') {
						$("#gcmtable #FCMProjectId").val(data.FCMProjectId);
					}
					if (typeof data.LightHistoryDays != 'undefined') {
						$("#lightlogtable #LightHistoryDays").val(data.LightHistoryDays);
					}
					if (typeof data.ShortLogDays != 'undefined') {
						$("#shortlogtable #comboshortlogdays").val(data.ShortLogDays);
					}
					if (typeof data.ShortLogAddOnlyNewValues != 'undefined') {
						$("#shortlogtable #ShortLogAddOnlyNewValues").prop('checked', data.ShortLogAddOnlyNewValues == 1);
					}
					if (typeof data.LogUnusedSensors != 'undefined') {
						$("#shortlogtable #LogUnusedSensors").prop('checked', data.LogUnusedSensors == 1);
					}
					if (typeof data.ShortLogInterval != 'undefined') {
						$scope.ShortLogInterval = data.ShortLogInterval;
					}
					if (typeof data.DebugLevel != 'undefined') {
						var dl = data.DebugLevel;
						$("#debugleveltable #DebugNormal").prop('checked', (dl & 0x01) != 0);
						$("#debugleveltable #DebugHardware").prop('checked', (dl & 0x02) != 0);
						$("#debugleveltable #DebugReceived").prop('checked', (dl & 0x04) != 0);
						$("#debugleveltable #DebugWebServer").prop('checked', (dl & 0x08) != 0);
						$("#debugleveltable #DebugEventSystem").prop('checked', (dl & 0x10) != 0);
						$("#debugleveltable #DebugPython").prop('checked', (dl & 0x20) != 0);
						$("#debugleveltable #DebugThreadIDs").prop('checked', (dl & 0x40) != 0);
						$("#debugleveltable #DebugSQL").prop('checked', (dl & 0x80) != 0);
						$("#debugleveltable #DebugAuth").prop('checked', (dl & 0x100) != 0);
					}
					if (typeof data.DashboardType != 'undefined') {
						$("#settingscontent #combosdashtype").val(data.DashboardType);
					}
					if (typeof data.AllowWidgetOrdering != 'undefined') {
						$("#settingscontent #AllowWidgetOrdering").prop('checked', data.AllowWidgetOrdering == 1);
					}
					if (typeof data.MobileType != 'undefined') {
						$("#settingscontent #combosmobiletype").val(data.MobileType);
					}
					if (typeof data.SecPassword != 'undefined') {
						$("#sectable #SecPassword").val(data.SecPassword);
					}
					if (typeof data.ProtectionPassword != 'undefined') {
						$("#protectiontable #ProtectionPassword").val(data.ProtectionPassword);
					}
					if (typeof data.WebLocalNetworks != 'undefined') {
						$("#weblocaltable #WebLocalNetworks").val(data.WebLocalNetworks);
					}
					if (typeof data.WebProxyHeaderFamily != 'undefined') {
						$("#weblocaltable #WebProxyHeaderFamily").val(data.WebProxyHeaderFamily);
					}
					if (typeof data.WebAllowedCORSOrigins != 'undefined') {
						$("#webcorstable #WebAllowedCORSOrigins").val(data.WebAllowedCORSOrigins);
					}
					if (typeof data.WebCORSAllowTrustedNetworks != 'undefined') {
						$("#webcorstable #WebCORSAllowTrustedNetworks").prop('checked', data.WebCORSAllowTrustedNetworks == 1);
					}
					if (typeof data.EnergyDivider != 'undefined') {
						$("#rfxmetertable #EnergyDivider").val(data.EnergyDivider);
					}
					if (typeof data.MaxElectricPower != 'undefined') {
						$("#rfxmetertable #MaxElectricPower").val(data.MaxElectricPower);
					}
					if (typeof data.CostEnergy != 'undefined') {
						$("#rfxmetertable #CostEnergy").val(data.CostEnergy);
					}
					if (typeof data.CostEnergyT2 != 'undefined') {
						$("#rfxmetertable #CostEnergyT2").val(data.CostEnergyT2);
					}
					if (typeof data.CostEnergyR1 != 'undefined') {
						$("#rfxmetertable #CostEnergyR1").val(data.CostEnergyR1);
					}
					if (typeof data.CostEnergyR2 != 'undefined') {
						$("#rfxmetertable #CostEnergyR2").val(data.CostEnergyR2);
					}
					if (typeof data.GasDivider != 'undefined') {
						$("#rfxmetertable #GasDivider").val(data.GasDivider);
					}
					if (typeof data.CostGas != 'undefined') {
						$("#rfxmetertable #CostGas").val(data.CostGas);
					}
					if (typeof data.WaterDivider != 'undefined') {
						$("#rfxmetertable #WaterDivider").val(data.WaterDivider);
					}
					if (typeof data.CostWater != 'undefined') {
						$("#rfxmetertable #CostWater").val(data.CostWater);
					}
					if (typeof data.RandomTimerFrame != 'undefined') {
						$("#randomtable #RandomSpread").val(data.RandomTimerFrame);
					}
					if (typeof data.SensorTimeout != 'undefined') {
						$("#timeouttable #SensorTimeout").val(data.SensorTimeout);
					}
					if (typeof data.BatterLowLevel != 'undefined') {
						$("#batterytable #BatterLowLevel").val(data.BatterLowLevel);
					}
					if (typeof data.ElectricVoltage != 'undefined') {
						$("#owl113table #ElectricVoltage").val(data.ElectricVoltage);
					}
					if (typeof data.CM113DisplayType != 'undefined') {
						$("#owl113table #comboscm113type").val(data.CM113DisplayType);
					}
					if (typeof data.WindUnit != 'undefined') {
						$("#windmetertable #comboWindUnit").val(data.WindUnit);
					}
					if (typeof data.TempUnit != 'undefined') {
						$("#temperaturetable #comboTempUnit").val(data.TempUnit);
					}
					if (typeof data.WeightUnit != 'undefined') {
						$("#weighttable #comboWeightUnit").val(data.WeightUnit);
					}
					if (typeof data.DegreeDaysBaseTemperature != 'undefined') {
						$("#temperaturetable #DegreeDaysBaseTemperature").val(data.DegreeDaysBaseTemperature);
						}
						if (typeof data.CoolingDegreeDaysBaseTemperature != 'undefined') {
							$("#temperaturetable #CoolingDegreeDaysBaseTemperature").val(data.CoolingDegreeDaysBaseTemperature);
					}
					if (typeof data.UseAutoUpdate != 'undefined') {
						$("#autoupdatetable #checkforupdates").prop('checked', data.UseAutoUpdate == 1);
					}
					if (typeof data.UseAutoBackup != 'undefined') {
						$("#autobackuptable #enableautobackup").prop('checked', data.UseAutoBackup == 1);
					}
					if (typeof data.EmailEnabled != 'undefined') {
						$("#emailtable #EmailEnabled").prop('checked', data.EmailEnabled == 1);
					}
					if (typeof data.EmailFrom != 'undefined') {
						$("#emailtable #EmailFrom").val(data.EmailFrom);
					}
					if (typeof data.EmailTo != 'undefined') {
						$("#emailtable #EmailTo").val(data.EmailTo);
					}
					if (typeof data.EmailServer != 'undefined') {
						$("#emailtable #EmailServer").val(data.EmailServer);
					}
					if (typeof data.EmailPort != 'undefined') {
						$("#emailtable #EmailPort").val(data.EmailPort);
					}
					if (typeof data.EmailUsername != 'undefined') {
						$("#emailtable #EmailUsername").val(atob(data.EmailUsername));
					}
					if (typeof data.EmailPassword != 'undefined') {
						$("#emailtable #EmailPassword").val(atob(data.EmailPassword));
					}
					if (typeof data.UseEmailInNotifications != 'undefined') {
						$("#emailtable #UseEmailInNotifications").prop('checked', data.UseEmailInNotifications == 1);
					}
					if (typeof data.EmailAsAttachment != 'undefined') {
						$("#emailtable #EmailAsAttachment").prop('checked', data.EmailAsAttachment == 1);
					}
					if (typeof data.ActiveTimerPlan != 'undefined') {
						$("#timerplantable #comboTimerplan").val(data.ActiveTimerPlan);
					}
					if (typeof data.DoorbellCommand != 'undefined') {
						$("#doorbelltable #comboDoorbellCommand").val(data.DoorbellCommand);
					}
					if (typeof data.NotificationSensorInterval != 'undefined') {
						$("#nitable #comboNotificationSensorInterval").val(data.NotificationSensorInterval);
					}
					if (typeof data.NotificationSwitchInterval != 'undefined') {
						$("#nitable #comboNotificationSwitchesInterval").val(data.NotificationSwitchInterval);
					}
					if (typeof data.RemoteSharedPort != 'undefined') {
						$("#remotesharedtable #RemoteSharedPort").val(data.RemoteSharedPort);
					}
					if (typeof data.Language != 'undefined') {
						$("#languagetable #combolanguages").val(data.Language);
					}
					if (typeof data.WebTheme != 'undefined') {
						$("#settingscontent #combothemes").val(data.WebTheme);
						$scope.WebTheme = data.WebTheme;
					}
					$("#settingscontent #comboiconstyle").val(data.IconStyle == 1 ? "1" : "0");
					if (typeof data.Title != 'undefined') {
						sessionStorage.title = data.Title;
					}
					else {
						sessionStorage.title = 'Domoticz';
					}
					document.title = sessionStorage.title;
					$("#settingscontent #Title").val(sessionStorage.title);

					if (typeof data.AllowPlainBasicAuth != 'undefined') {
						$("#webtable #AllowPlainBasicAuth").prop('checked', data.AllowPlainBasicAuth == 1);
					}
					if (typeof data.VerifyCloudCertificates != 'undefined') {
						$("#webtable #VerifyCloudCertificates").prop('checked', data.VerifyCloudCertificates == 1);
					}
					if (typeof data.ReleaseChannel != 'undefined') {
						$("#autoupdatetable #comboReleaseChannel").val(data.ReleaseChannel);
					}
					if (typeof data.RaspCamParams != 'undefined') {
						$("#picamtable #RaspCamParams").val(data.RaspCamParams);
					}
					if (typeof data.UVCParams != 'undefined') {
						$("#uvctable #UVCParams").val(data.UVCParams);
					}
					if (typeof data.AcceptNewHardware != 'undefined') {
						$("#acceptnewhardwaretable #AcceptNewHardware").prop('checked', data.AcceptNewHardware == 1);
					}
					if (typeof data.HideDisabledHardwareSensors != 'undefined') {
						$("#acceptnewhardwaretable #HideDisabledHardwareSensors").prop('checked', data.HideDisabledHardwareSensors == 1);
					}
					if (typeof data.ShowUpdateEffect != 'undefined') {
						$("#acceptnewhardwaretable #ShowUpdateEffect").prop('checked', data.ShowUpdateEffect == 1);
					}

					if (typeof data.EnableEventScriptSystem != 'undefined') {
						$("#eventsystemtable #EnableEventScriptSystem").prop('checked', data.EnableEventScriptSystem == 1);
					}
					if (typeof data.DisableDzVentsSystem != 'undefined') {
						$("#DisableDzVentsSystem").prop('checked', data.DisableDzVentsSystem == 0);
					}
					if (typeof data.DzVentsLogLevel != 'undefined') {
						$("#comboDzVentsLogLevel").val(data.DzVentsLogLevel);
					}
					if (typeof data.LogEventScriptTrigger != 'undefined') {
						$("#eventsystemtable #LogEventScriptTrigger").prop('checked', data.LogEventScriptTrigger == 1);
					}
					if (typeof data.EventSystemLogFullURL != 'undefined') {
						$("#eventsystemtable #EventSystemLogFullURL").prop('checked', data.EventSystemLogFullURL == 1);
					}

					if (typeof data.FloorplanPopupDelay != 'undefined') {
						$("#floorplanoptionstable #FloorplanPopupDelay").val(data.FloorplanPopupDelay);
					}
					if (typeof data.FloorplanFullscreenMode != 'undefined') {
						$("#floorplanoptionstable #FloorplanFullscreenMode").prop('checked', data.FloorplanFullscreenMode == 1);
					}
					if (typeof data.FloorplanAnimateZoom != 'undefined') {
						$("#floorplanoptionstable #FloorplanAnimateZoom").prop('checked', data.FloorplanAnimateZoom == 1);
					}
					if (typeof data.FloorplanShowSensorValues != 'undefined') {
						$("#floorplandisplaytable #FloorplanShowSensorValues").prop('checked', data.FloorplanShowSensorValues == 1);
					}
					if (typeof data.FloorplanShowSwitchValues != 'undefined') {
						$("#floorplandisplaytable #FloorplanShowSwitchValues").prop('checked', data.FloorplanShowSwitchValues == 1);
					}
					if (typeof data.FloorplanShowSceneNames != 'undefined') {
						$("#floorplandisplaytable #FloorplanShowSceneNames").prop('checked', data.FloorplanShowSceneNames == 1);
					}
					if (typeof data.FloorplanRoomColour != 'undefined') {
						$("#floorplancolourtable #FloorplanRoomColour").val(data.FloorplanRoomColour);
					}
					if (typeof data.FloorplanActiveOpacity != 'undefined') {
						$("#floorplancolourtable #FloorplanActiveOpacity").val(data.FloorplanActiveOpacity);
					}
					if (typeof data.FloorplanInactiveOpacity != 'undefined') {
						$("#floorplancolourtable #FloorplanInactiveOpacity").val(data.FloorplanInactiveOpacity);
					}
					if (typeof data.SecOnDelay != 'undefined') {
						$("#sectable #SecOnDelay").val(data.SecOnDelay);
					}
					if (typeof data.cloudenabled != 'undefined') {
						if (!data.cloudenabled) {
							$("#MyDomoticzTab").css("display", "none");
						}
					}
					if (typeof data.MyDomoticzInstanceId != 'undefined') {
						$("#mydomoticztable #mydomoticzinstanceidid").text(data.MyDomoticzInstanceId);
					}
					if (typeof data.MyDomoticzUserId != 'undefined') {
						$("#mydomoticztable #MyDomoticzUserId").val(data.MyDomoticzUserId);
					}
					if (typeof data.MyDomoticzPassword != 'undefined') {
						$("#mydomoticztable #MyDomoticzPassword").val(data.MyDomoticzPassword);
					}
					if (typeof data.MyDomoticzSubsystems != 'undefined') {
						$("#mydomoticztable #SubsystemHttp").prop("checked", (data.MyDomoticzSubsystems & 1) > 0);
						$("#mydomoticztable #SubsystemShared").prop("checked", (data.MyDomoticzSubsystems & 2) > 0);
						$("#mydomoticztable #SubsystemApps").prop("checked", (data.MyDomoticzSubsystems & 4) > 0);
					}
					if (typeof data.SendErrorsAsNotification != 'undefined') {
						$("#emailtable #SendErrorsAsNotification").prop('checked', data.SendErrorsAsNotification == 1);
					}
					if (typeof data.IFTTTEnabled != 'undefined') {
						$("#ifttttable #IFTTTEnabled").prop('checked', data.IFTTTEnabled == 1);
					}
					if (typeof data.IFTTTAPI != 'undefined') {
						$("#ifttttable #IFTTTAPI").val(atob(data.IFTTTAPI));
					}

					if (typeof data.HourIdxElectricityDevice != 'undefined') {
						$("#dpricetable #comboDPElectricity").val(data.HourIdxElectricityDevice);
					}
					if (typeof data.HourIdxGasDevice != 'undefined') {
						$("#dpricetable #comboDPGas").val(data.HourIdxGasDevice);
					}
					if (typeof data.P1DisplayType != 'undefined') {
						$("#dpricetable #comboP1DisplayType").val(data.P1DisplayType);
					}
					if (typeof data.P1ReturnDisplay != 'undefined') {
						$("#dpricetable #comboP1ReturnDisplay").val(data.P1ReturnDisplay);
					}
					if (typeof data.PriceResolution != 'undefined') {
						$("#dpricetable #comboPriceResolution").val(data.PriceResolution);
					}

					if (typeof data.ESettings != 'undefined') {
						$("#comboEP1").val(data.ESettings.idP1);
						$("#comboEGas").val(data.ESettings.idGas);
						$("#comboEWater").val(data.ESettings.idWater);
						$("#comboESolar").val(data.ESettings.idSolar);
						$("#comboEBatteryWatt").val(data.ESettings.idBatteryWatt);
						$("#comboEBatterySoc").val(data.ESettings.idBatterySoc);
						if (typeof data.ESettings.idBatteryVolt != 'undefined') {
							$("#comboEBatteryVolt").val(data.ESettings.idBatteryVolt);
						}
						if (typeof data.ESettings.idBatteryEnergyIn != 'undefined') {
							$("#comboEBatteryEnergyIn").val(data.ESettings.idBatteryEnergyIn);
						}
						if (typeof data.ESettings.idBatteryEnergyOut != 'undefined') {
							$("#comboEBatteryEnergyOut").val(data.ESettings.idBatteryEnergyOut);
						}
						$("#comboETextSensor").val(data.ESettings.idTextSensor);
						$("#comboEExtra1").val(data.ESettings.idExtra1);
						$("#comboEExtra2").val(data.ESettings.idExtra2);
						$("#comboEExtra3").val(data.ESettings.idExtra3);
						$("#comboEExtra1Field").val(data.ESettings.Extra1Field);
						$("#comboEExtra2Field").val(data.ESettings.Extra2Field);
						$("#comboEExtra3Field").val(data.ESettings.Extra3Field);
						$("#comboEExtra1Icon").val(data.ESettings.Extra1Icon);
						$("#comboEExtra2Icon").val(data.ESettings.Extra2Icon);
						$("#comboEExtra3Icon").val(data.ESettings.Extra3Icon);
						$("#comboEOutsideTempSensor").val(data.ESettings.idOutsideTempSensor);
						if (Array.isArray(data.ESettings.idAirco)) {
							// the device list may have failed to load, then there is no list to fill
							if ($scope.SetAircoSelection) { $scope.SetAircoSelection(data.ESettings.idAirco); }
						}
						$("#EDegreeDaysWeighted").prop('checked', data.ESettings.DegreeDaysWeighted == 1);

						$("#EConvertWaterM3ToLiter").prop('checked', data.ESettings.ConvertWaterM3ToLiter == 1);
						$("#EDisplayTime").prop('checked', data.ESettings.DisplayTime == 1);
						if (typeof data.ESettings.DisplayOutsideTemp != 'undefined') {
							$("#EDisplayOutsideTemp").prop('checked', data.ESettings.DisplayOutsideTemp == 1);
						}
						if (typeof data.ESettings.DisplayFlowWithLines != 'undefined') {
							$("#EDisplayFlowWithLines").prop('checked', data.ESettings.DisplayFlowWithLines == 1);
						}
						if (typeof data.ESettings.UseCustomIcons != 'undefined') {
							$("#EUseCustomIcons").prop('checked', data.ESettings.UseCustomIcons == 1);
						}
					}
					// Read surface for themes (see Theming.wiki, Theme settings storage); the write path is the themesettings_set API.
					$scope.ThemeSettings = (typeof data.ThemeSettings != 'undefined') ? data.ThemeSettings : {};
				}
			});
		}

		$scope.StoreSettings = function (formname) {
			var Latitude = $("#locationtable #Latitude").val();
			var Longitude = $("#locationtable #Longitude").val();
			if (
				((Latitude == "") || (Longitude == "")) ||
				(isNaN(Latitude) || isNaN(Longitude))
			) {
				ShowNotify($.t('Invalid Location Settings...'), 2000, true);
				return;
			}
			
			var secpanel = $("#sectable #SecPassword").val();
			var switchprotection = $("#protectiontable #ProtectionPassword").val();

			// Apply Title
			sessionStorage.title = $("#settingscontent #Title").val();
			document.title = sessionStorage.title;

			//Check email settings
			var EmailServer = $("#emailtable #EmailServer").val();
			if (EmailServer != "") {
				var EmailPort = $("#emailtable #EmailPort").val();
				if (EmailPort == "") {
					ShowNotify($.t('Please enter an Email Port...'), 2000, true);
					return;
				}
				var EmailFrom = $("#emailtable #EmailFrom").val();
				var EmailTo = $("#emailtable #EmailTo").val();
				var EmailUsername = $("#emailtable #EmailUsername").val();
				var EmailPassword = $("#emailtable #EmailPassword").val();
				if ((EmailFrom == "") || (EmailTo == "")) {
					ShowNotify($.t('Invalid Email From/To Settings...'), 2000, true);
					return;
				}
				if ((EmailUsername != "") && (EmailPassword == "")) {
					ShowNotify($.t('Please enter an Email Password...'), 2000, true);
					return;
				}
			}

			var popupDelay = $("#floorplanoptionstable #FloorplanPopupDelay").val();
			if (popupDelay != "") {
				if (!$.isNumeric(popupDelay)) {
					ShowNotify($.t('Popup Delay can only contain numbers...'), 2000, true);
					return;
				}
			}

			// Check ShortLogInterval vs PriceResolution compatibility
			var priceRes = parseInt($("#dpricetable #comboPriceResolution").val());
			var shortLogInterval = $scope.ShortLogInterval || 5;
			if (!isNaN(priceRes) && !isNaN(shortLogInterval) && priceRes < 60 && shortLogInterval > priceRes) {
				ShowNotify($.t('Warning: ShortLog Interval is greater than the selected pricing resolution. For accurate pricing, the ShortLog Interval should be ' + priceRes + ' minutes or less.'), 5000, true);
			}

			var debugLevel = 0;
			if ($("#debugleveltable #DebugNormal").prop("checked")) debugLevel |= 0x01;
			if ($("#debugleveltable #DebugHardware").prop("checked")) debugLevel |= 0x02;
			if ($("#debugleveltable #DebugReceived").prop("checked")) debugLevel |= 0x04;
			if ($("#debugleveltable #DebugWebServer").prop("checked")) debugLevel |= 0x08;
			if ($("#debugleveltable #DebugEventSystem").prop("checked")) debugLevel |= 0x10;
			if ($("#debugleveltable #DebugPython").prop("checked")) debugLevel |= 0x20;
			if ($("#debugleveltable #DebugThreadIDs").prop("checked")) debugLevel |= 0x40;
			if ($("#debugleveltable #DebugSQL").prop("checked")) debugLevel |= 0x80;
			if ($("#debugleveltable #DebugAuth").prop("checked")) debugLevel |= 0x100;
			$("#settings #DebugLevel").val(debugLevel);

			var postSettings = function () {
				$http.post('json.htm?type=command&param=storesettings', new FormData(document.querySelector("#settings")), {
					transformRequest: angular.identity,
					headers: { 'Content-Type': undefined }
				}).then(function successCallback(response) {
				    var data = response.data;
				    if (data.status != "OK") {
				        HideNotify();
						ShowNotify($.t("Problem saving settings!"), 2000, true);
						return;
				    }
					$window.location = '/#Dashboard';
					$window.location.reload();
				}, function errorCallback(response) {
				    HideNotify();
					ShowNotify($.t("Problem saving settings!"), 2000, true);
					return;
				});
			};

			var corsOrigins = $("#webcorstable #WebAllowedCORSOrigins").val() || "";
			if (corsOrigins.indexOf('*') != -1) {
				bootbox.confirm($.t("Using '*' as allowed CORS origin lets every website read and control the API from a browser on your local networks. Are you sure?"), function (result) {
					if (result == true) {
						postSettings();
					}
				});
				return;
			}
			postSettings();
		}

		$scope.MakeScrollLink = function (nameclick, namescroll) {
			$(nameclick).click(function (e) {
				var position = $(namescroll).offset();
				scroll(0, position.top - 60);
				e.preventDefault();
			});
		}

		$scope.CleanupShortLog = function () {
			bootbox.confirm($.t("Are you sure to delete the Log?\n\nThis action can not be undone!"), function (result) {
				if (result == true) {
					$.ajax({
						url: "json.htm?type=command&param=clearshortlog&idx=" + $.devIdx,
						async: false,
						dataType: 'json',
						success: function (data) {
							$window.location = '/#Dashboard';
							$window.location.reload();
						},
						error: function () {
							HideNotify();
							ShowNotify($.t('Problem clearing the Log!'), 2500, true);
						}
					});
				}
			});
		}

		$scope.RefreshUnusedSensorStats = function () {
			$.ajax({
				url: "json.htm?type=command&param=getdbstats",
				dataType: 'json',
				success: function (data) {
					if (data.status == 'OK' && typeof data.unuseddevices === 'number' && data.unuseddevices > 0 && typeof data.unusedrecords === 'number') {
						$("#unused_sensor_stats_row").show();
						$("#unused_sensor_summary").text(
							data.unuseddevices + ' ' + $.t('unused sensors have') + ' ' + data.unusedrecords + ' ' + $.t('log records.')
						);
					} else {
						$("#unused_sensor_stats_row").hide();
					}
				},
				error: function () {
					$("#unused_sensor_stats_row").hide();
				}
			});
		};

		$scope.PruneUnusedSensorLogs = function () {
			bootbox.confirm($.t("Are you sure to prune log data for all unused sensors?\n\nThis action can not be undone!"), function (result) {
				if (result == true) {
					$.ajax({
						url: "json.htm?type=command&param=pruneunusedsensorlogs",
						async: false,
						dataType: 'json',
						success: function (data) {
							if (data.status == 'OK') {
								bootbox.alert(data.rowsdeleted + ' ' + $.t('log records pruned for') + ' ' + data.devicesaffected + ' ' + $.t('unused sensors.'), function () {
									$scope.VacuumDatabase();
								});
								$scope.RefreshUnusedSensorStats();
							} else {
								ShowNotify($.t('Problem pruning unused sensor logs!'), 2500, true);
							}
						},
						error: function () {
							HideNotify();
							ShowNotify($.t('Problem pruning unused sensor logs!'), 2500, true);
						}
					});
				}
			});
		};

		$scope.RefreshDbStats = function () {
			$.ajax({
				url: "json.htm?type=command&param=getdbstats",
				dataType: 'json',
				success: function (data) {
					if (data.status == 'OK') {
						if (typeof data.dbsize === 'number' && data.dbsize >= 0) {
							$("#dbsize_display").text('~' + formatBytes(data.dbsize));
						}
						if (typeof data.freesize === 'number' && data.freesize >= 0) {
							var freeText = formatBytes(data.freesize);
							if (data.freesize > 0) {
								freeText += ' (' + $.t('click Vacuum to free') + ')';
							}
							$("#dbfreesize_display").text(freeText);
						}
					}
				}
			});
		};

		$scope.VacuumDatabase = function () {
			bootbox.confirm($.t("Vacuum Database") + "?" + $.t("Are you sure you want to vacuum the database?\n\nThis will briefly pause all sensor updates and API responses while the database is rebuilt.").split("?")[1], function (result) {
				if (result == true) {
					ShowNotify($.t('Vacuuming database, please wait...'), 10000);
					$.ajax({
						url: "json.htm?type=command&param=vacuumdatabase",
						async: false,
						dataType: 'json',
						success: function (data) {
							HideNotify();
							bootbox.alert($.t('Database vacuum completed.'), function () {
								$scope.RefreshDbStats();
							});
						},
						error: function () {
							HideNotify();
							ShowNotify($.t('Problem vacuuming the database!'), 2500, true);
						}
					});
				}
			});
		};

		init();

		function init() {
			$scope.MakeGlobalConfig();
			$scope.MakeScrollLink("#idsystem", "#system");
			$scope.MakeScrollLink("#idloghistory", "#loghistory");
			$scope.MakeScrollLink("#idnotifications", "#notifications");
			$scope.MakeScrollLink("#idemailsetup", "#emailsetup");
			$scope.MakeScrollLink("#idmetercounters", "#metercounters");
			$scope.MakeScrollLink("#idfloorplans", "#floorplans");
			$scope.MakeScrollLink("#idothersettings", "#othersettings");
			$scope.MakeScrollLink("#idrestoredatabase", "#restoredatabase");
			$scope.RefreshDbStats();
			$scope.RefreshUnusedSensorStats();

			$("#dialog-findlatlong").dialog({
				autoOpen: false,
				width: 480,
				height: 280,
				modal: true,
				resizable: false,
				buttons: {
					"OK": function () {
						var lat = parseFloat($('#dialog-findlatlong #latitude').val());
						var lon = parseFloat($('#dialog-findlatlong #longitude').val());
						if (isNaN(lat) || isNaN(lon)) {
							bootbox.alert($.t('Please enter a Latitude and Longitude!...'));
						} else {
							$("#locationtable #Latitude").val(lat);
							$("#locationtable #Longitude").val(lon);
							$(this).dialog("close");
						}
					},
					Cancel: function () {
						$(this).dialog("close");
					}
				},
				open: function () {
					$('#getlatlong').off('click').on('click', function () {
						var address = $('#dialog-findlatlong #address').val();
						if (address == "") {
							bootbox.alert($.t('Please enter a Address to search for!...'));
							return false;
						}
						var url = "https://nominatim.openstreetmap.org/search?q=" + encodeURIComponent(address) + "&format=json&addressdetails=1";
						$http({
							url: url,
							async: true,
							dataType: 'json'
						}).then(function successCallback(response) {
							var data = response.data;
							if (data.length > 0) {
								var location = data[0];
								$('#dialog-findlatlong #latitude').val(location.lat);
								$('#dialog-findlatlong #longitude').val(location.lon);
							}
						}, function errorCallback(response) {
							bootbox.alert($.t('Geocode was not successful for the following reason') + ': ' + response.statusText);
						});
						return false;
					});
					if ('geolocation' in navigator) {
						$('#geodetect').off('click').on('click', function () {
							navigator.geolocation.getCurrentPosition(function (location) {
								$('#dialog-findlatlong #latitude').val(location.coords.latitude);
								$('#dialog-findlatlong #longitude').val(location.coords.longitude);
							});
						});
					} else {
						$('#georow').hide();
					}
				},
				close: function () {
					$(this).dialog("close");
				}
			});
			
			// Handle FCM Service Account JSON file upload
			$('#FCMServiceAccountJSONFile').on('change', function(event) {
				var file = event.target.files[0];
				if (file) {
					if (file.type !== 'application/json' && !file.name.endsWith('.json')) {
						ShowNotify($.t('Please select a valid JSON file'), 2500, true);
						return;
					}
					var reader = new FileReader();
					reader.onload = function(e) {
						try {
							// Parse JSON and extract required fields
							var jsonContent = e.target.result;
							var jsonObj = JSON.parse(jsonContent);
							if (!jsonObj.client_email || !jsonObj.private_key || !jsonObj.project_id) {
								ShowNotify($.t('Invalid Firebase JSON - missing required fields (client_email, private_key, project_id)'), 2500, true);
								return;
							}
							$('#gcmtable #FCMClientEmail').val(jsonObj.client_email);
							$('#gcmtable #FCMPrivateKey').val(jsonObj.private_key);
							$('#gcmtable #FCMProjectId').val(jsonObj.project_id);
						} catch (error) {
							ShowNotify($.t('Invalid JSON file format'), 2500, true);							
						}
					}
					reader.onerror = function() {
						ShowNotify($.t('Error reading file'), 2500, true);
					};
					reader.readAsText(file);
				}
			});
			
			$("#maindiv").i18n();
			$scope.ShowSettings();
		};
	}]);
});
