define(['app'], function (app) {
	app.controller('FloorplanEditController', ['$scope', '$rootScope', '$location', '$http', '$interval', '$compile', 'permissions', function ($scope, $rootScope, $location, $http, $interval, $compile, permissions) {

		$scope.MouseX = 0;
		$scope.MouseY = 0;

		ImageLoaded = function () {
			if ((typeof $("#floorplanimagesize") != 'undefined') && (typeof $("#floorplanimagesize")[0] != 'undefined') && ($("#floorplanimagesize")[0].naturalWidth != 'undefined')) {
				$('#helptext').attr("title", 'Image width is: ' + $("#floorplanimagesize")[0].naturalWidth + ", Height is: " + $("#floorplanimagesize")[0].naturalHeight);
				$("#svgcontainer")[0].setAttribute("viewBox", "0 0 " + $("#floorplanimagesize")[0].naturalWidth + " " + $("#floorplanimagesize")[0].naturalHeight);
				Device.xImageSize = $("#floorplanimagesize")[0].naturalWidth;
				Device.yImageSize = $("#floorplanimagesize")[0].naturalHeight;
				$("#svgcontainer").show();
				$scope.SVGContainerResize();
			}
		}

		$scope.PolyClick = function (event) {
			if ($("#floorplangroup")[0].getAttribute("zoomed") == "true") {
				$("#floorplangroup")[0].setAttribute("transform", "translate(0,0) scale(1)");
				$("#DeviceContainer")[0].setAttribute("transform", "translate(0,0) scale(1)");
				$("#floorplangroup")[0].setAttribute("zoomed", "false");
			}
			else {
				var borderRect = event.target.getBBox(); // polygon bounding box
				var margin = 0.1;  // 10% margin around polygon
				var marginX = borderRect.width * margin;
				var marginY = borderRect.height * margin;
				var scaleX = Device.xImageSize / (borderRect.width + (marginX * 2));
				var scaleY = Device.yImageSize / (borderRect.height + (marginY * 2));
				var scale = ((scaleX > scaleY) ? scaleY : scaleX);
				var attr = 'scale(' + scale + ')' + ' translate(' + (borderRect.x - marginX) * -1 + ',' + (borderRect.y - marginY) * -1 + ')';

				// this actually needs to centre in the direction its not scaling but close enough for v1.0
				$("#floorplangroup")[0].setAttribute("transform", attr);
				$("#DeviceContainer")[0].setAttribute("transform", attr);
				$("#floorplangroup")[0].setAttribute("zoomed", "true");
			}
			window.myglobals.LastUpdate = 0;
			RefreshDevices(); // force redraw to change 'moveability' of icons
		}

		$scope.FloorplanClick = function (event) {
			// make sure we aren't zoomed in.
			if ($("#floorplangroup")[0].getAttribute("zoomed") != "true") {
				if ($("#roompolyarea").attr("title") != "") {
					var Scale = Device.xImageSize / $("#floorplaneditor").width();
					var offset = $("#floorplanimage").offset();
					var points = $("#roompolyarea").attr("points");
					var xPoint = Math.round((event.pageX - offset.left) * Scale);
					var yPoint = Math.round((event.pageY - offset.top) * Scale);
					if (points != "") {
						points = points + ",";
					} else {
						$("#floorplangroup")[0].appendChild(makeSVGnode('circle', { id: "firstclick", cx: xPoint, cy: yPoint, r: 2, class: 'hoverable' }, ''));
						$(".hoverable").css({
							'fill': $.myglobals.RoomColour,
							'fill-opacity': $.myglobals.ActiveRoomOpacity / 100,
							'stroke': $.myglobals.RoomColour,
							'stroke-opacity': 90
						});
					}
					points = points + xPoint + "," + yPoint;
					$("#roompolyarea").attr("points", points);
					$('#floorplaneditcontent #delclractive #activeplanupdate').attr("class", "btnstyle3");
				}
				else ShowNotify('Select a Floorplan and Room first.', 2500, true);
			}
			else {
				$scope.PolyClick(event);
			}
		}

		SetButtonStates = function () {
			$('#updelclr #floorplanedit').attr("class", "btnstyle3-dis");
			$('#updelclr #floorplandelete').attr("class", "btnstyle3-dis");
			$('#floorplaneditcontent #delclractive #activeplanadd').attr("class", "btnstyle3-dis");
			$('#floorplaneditcontent #delclractive #activeplanclear').attr("class", "btnstyle3-dis");
			$('#floorplaneditcontent #delclractive #activeplandelete').attr("class", "btnstyle3-dis");
			$('#floorplaneditcontent #delclractive #activeplanupdate').attr("class", "btnstyle3-dis");

			var anSelected = fnGetSelected($('#floorplantable').DataTable());
			if (anSelected.length !== 0) {
				$('#updelclr #floorplanedit').attr("class", "btnstyle3");
				$('#updelclr #floorplandelete').attr("class", "btnstyle3");

				if ($("#floorplaneditcontent #comboactiveplan").children().length > 0) {
					$('#floorplaneditcontent #delclractive #activeplanadd').attr("class", "btnstyle3");
				}

				anSelected = fnGetSelected($('#plantable2').DataTable());
				if (anSelected.length !== 0) {
					$('#floorplaneditcontent #delclractive #activeplandelete').attr("class", "btnstyle3");
					var data = $('#plantable2').DataTable().row(anSelected[0]).data();
					if (data["Area"].length != 0) {
						$('#floorplaneditcontent #delclractive #activeplanclear').attr("class", "btnstyle3");
					}
				}
			}
		}

		ChangeFloorplanOrder = function (order, floorplanid) {

			if (!permissions.hasPermission("Admin")) {
				HideNotify();
				ShowNotify($.t('You do not have permission to do that!'), 2500, true);
				return;
			}
			$.ajax({
				url: "json.htm?type=command&param=changefloorplanorder&idx=" + floorplanid + "&way=" + order,
				async: false,
				dataType: 'json',
				success: function (data) {
					RefreshFloorPlanTable();
				}
			});
		}

		AddNewFloorplan = function () {
			DeselectFloorplan();
			$("#dialog-add-edit-floorplan #floorplanname").val('');
			$("#dialog-add-edit-floorplan #scalefactor").val('1.0');
			$("#dialog-add-edit-floorplan #imagefile").val('');
			$("#dialog-add-edit-floorplan #imagerow").show();
			$("#dialog-add-edit-floorplan").dialog({
				modal: true,
				width: '500',
				height: 'auto',
				resizable: false,
				title: 'Add New Floorplan',
				buttons: {
					"Cancel": function () {
						$(this).dialog("close");
					},
					"Add": function () {
						var csettings = GetFloorplanSettings(true);
						if (typeof csettings == 'undefined') {
							return;
						}
						$(this).dialog("close");
						AddFloorplan();
					}
				},
				close: function () {
					$(this).dialog("close");
				}
			});
		}

		EditFloorplan = function (idx) {
			$("#dialog-add-edit-floorplan #imagerow").hide();
			$("#dialog-add-edit-floorplan").dialog({
				modal: true,
				width: 'auto',
				height: 'auto',
				resizable: false,
				title: 'Edit Floorplan',
				buttons: {
					"Cancel": function () {
						$(this).dialog("close");
					},
					"Update": function () {
						var csettings = GetFloorplanSettings(false);
						if (typeof csettings == 'undefined') {
							return;
						}
						$(this).dialog("close");
						UpdateFloorplan(idx);
					}
				},
				close: function () {
					$(this).dialog("close");
				}
			});
		}

		DeleteFloorplan = function (idx) {
			bootbox.confirm($.t("Are you sure you want to delete this Floorplan?"), function (result) {
				if (result == true) {
					$.ajax({
						url: "json.htm?type=command&param=deletefloorplan&idx=" + idx,
						async: false,
						dataType: 'json',
						error: function () {
							HideNotify();
							ShowNotify('Problem deleting Floorplan!', 2500, true);
						}
					});

					RefreshUnusedDevicesComboArray();
					RefreshFloorPlanTable();
				}
			});
		}

		GetFloorplanSettings = function (isNew) {
			var csettings = {};

			csettings.name = $("#dialog-add-edit-floorplan #floorplanname").val();
			if (csettings.name == "") {
				ShowNotify('Please enter a Name!', 2500, true);
				return;
			}
			csettings.scalefactor = $("#dialog-add-edit-floorplan #scalefactor").val();
			if (!$.isNumeric(csettings.scalefactor)) {
				ShowNotify($.t('Icon Scale can only contain numbers...'), 2000, true);
				return;
			}
			if (isNew) {
				if ($("#dialog-add-edit-floorplan #imagefile").val() == '') {
					ShowNotify('Please choose an image filename!', 2500, true);
					return;
				}
			}
			return csettings;
		}

		AddFloorplan = function () {
			var csettings = GetFloorplanSettings(true);
			if (typeof csettings == 'undefined') {
				return;
			}
			$http({
				method: 'POST',
				url: 'uploadfloorplanimage.webem',
				headers: {
					'Content-Type': 'multipart/form-data'
				},
				data: {
					planname: csettings.name,
					scalefactor: csettings.scalefactor,
					imagefile: $scope.file
				},
				transformRequest: function (data, headersGetter) {
					var formData = new FormData();
					angular.forEach(data, function (value, key) {
						formData.append(key, value);
					});

					var headers = headersGetter();
					delete headers['Content-Type'];
					return formData;
				}
			}).then(function successCallback(response) {
				RefreshFloorPlanTable();
			}, function errorCallback(response) {
				ShowNotify('Problem adding Floorplan!', 2500, true);
			});
		}

		UpdateFloorplan = function (idx) {
			var csettings = GetFloorplanSettings(false);
			if (typeof csettings == 'undefined') {
				return;
			}

			$.ajax({
				url: "json.htm?type=command&param=updatefloorplan&idx=" + idx + "&name=" + encodeURIComponent(csettings.name) + "&scalefactor=" + csettings.scalefactor,
				async: false,
				dataType: 'json',
				success: function (data) {
					RefreshFloorPlanTable();
				},
				error: function () {
					ShowNotify('Problem updating Plan settings!', 2500, true);
				}
			});
		}

		DeselectFloorplan = function() {
			$("#dialog-add-edit-floorplan #floorplanname").val("");
			$("#dialog-add-edit-floorplan #scalefactor").val("1.0");
			$("#floorplangroup").attr("scalefactor", "1.0");
			RefreshPlanTable(-1);
			$("#floorplanimage").attr("xlink:href", "");
			$("#floorplanimagesize").attr("src", "");
			if ((typeof $("#floorplaneditor") != 'undefined') && (typeof $("#floorplanimagesize") != 'undefined') && (typeof $("#floorplanimagesize")[0] != 'undefined') && ($("#floorplanimagesize")[0].naturalWidth != 'undefined')) {
				$("#floorplaneditor")[0].setAttribute('naturalWidth', 1);
				$("#floorplaneditor")[0].setAttribute('naturalHeight', 1);
				$("#floorplaneditor")[0].setAttribute('svgwidth', 1);
				$("#floorplaneditor").height(1);
			}
			
		}

		RefreshFloorPlanTable = function () {
			$('#modal').show();

			$.devIdx = -1;

			$("#roomplangroup").empty();
			$("#floorplanimage").attr("xlink:href", "");
			$("#floorplanimagesize").attr("src", "");
			if (typeof $scope.mytimer != 'undefined') {
				$interval.cancel($scope.mytimer);
				$scope.mytimer = undefined;
			}
			Device.initialise();

			var oTable = $('#floorplaneditcontent #plantable2').DataTable();
			oTable.clear().draw();
			oTable = $('#floorplantable').DataTable();
			oTable.clear().draw();

			$.ajax({
				url: "json.htm?type=command&param=getfloorplans",
				async: false,
				dataType: 'json',
				success: function (data) {

					if (typeof data.result != 'undefined') {
						var totalItems = data.result.length;
						$.each(data.result, function (i, item) {
							var updownImg = "";
							if (i != totalItems - 1) {
								//Add Down Image
								if (updownImg != "") {
									updownImg += "&nbsp;";
								}
								updownImg += '<i class="fa-solid fa-arrow-down dz-chrome-icon dz-act-edit lcursor" onclick="ChangeFloorplanOrder(1,' + item.idx + ');"></i>';
							}
							else {
								updownImg += '<img src="images/empty16.png" width="16" height="16"></img>';
							}
							if (i != 0) {
								//Add Up image
								if (updownImg != "") {
									updownImg += "&nbsp;";
								}
								updownImg += '<i class="fa-solid fa-arrow-up dz-chrome-icon dz-act-edit lcursor" onclick="ChangeFloorplanOrder(0,' + item.idx + ');"></i>';
							}

							var imgsrc = item.Image + "&dtime=" + Math.round(+new Date() / 1000);
							var previewimg = '<img src="' + imgsrc + '" height="40"> ';

							oTable.row.add({
								"DT_RowId": item.idx,
								"Name": item.Name,
								"Image": item.Image,
								"ScaleFactor": item.ScaleFactor,
								"Order": item.Order,
								"Plans": item.Plans,
								"0": previewimg,
								"1": $('<div/>').text(item.Name).html(),
								"2": (item.Plans>0)?item.Plans:"-",
								"3": item.ScaleFactor,
								"4": updownImg
							}).draw();
						});
						// handle settings
						if (typeof data.RoomColour != 'undefined') {
							$.myglobals.RoomColour = data.RoomColour;
						}
						if (typeof data.ActiveRoomOpacity != 'undefined') {
							$.myglobals.ActiveRoomOpacity = data.ActiveRoomOpacity;
							$(".hoverable").css({
								'fill': $.myglobals.RoomColour,
								'fill-opacity': $.myglobals.ActiveRoomOpacity / 100,
								'stroke': $.myglobals.RoomColour,
								'stroke-opacity': 90
							});
						}
						if (typeof data.InactiveRoomOpacity != 'undefined') {
							$.myglobals.InactiveRoomOpacity = data.InactiveRoomOpacity;
						}
						if (typeof data.PopupDelay != 'undefined') {
							Device.popupDelay = data.PopupDelay;
						}
						if (typeof data.ShowSensorValues != 'undefined') {
							Device.showSensorValues = (data.ShowSensorValues == 1);
						}
						if (typeof data.ShowSwitchValues != 'undefined') {
							Device.showSwitchValues = (data.ShowSwitchValues == 1);
						}
						if (typeof data.ShowSceneNames != 'undefined') {
							Device.showSceneNames = (data.ShowSceneNames == 1);
						}
						/* Add a click handler to the rows - this could be used as a callback */
						$('#floorplantable tbody').off()
							.on('click', 'tr', function () {
								$.devIdx = -1;
								ConfirmNoUpdate(this, function (param) {
									if ($(param).hasClass('row_selected')) {
										$(param).removeClass('row_selected');
										DeselectFloorplan();
									}
									else {
										oTable.$('tr.row_selected').removeClass('row_selected');
										$(param).addClass('row_selected');
										var anSelected = fnGetSelected(oTable);
										if (anSelected.length !== 0) {
											var data = oTable.row(anSelected[0]).data();
											var idx = data["DT_RowId"];
											$.devIdx = idx;
											$("#updelclr #floorplanedit").attr("href", "javascript:EditFloorplan(" + idx + ")");
											$("#updelclr #floorplandelete").attr("href", "javascript:DeleteFloorplan(" + idx + ")");
											$("#dialog-add-edit-floorplan #floorplanname").val(data["Name"]);
											$("#dialog-add-edit-floorplan #scalefactor").val(data["ScaleFactor"]);
											$("#floorplangroup").attr("scalefactor", data["ScaleFactor"]);
											RefreshPlanTable(idx);
											$("#floorplanimage").attr("xlink:href", data["Image"]);
											$("#floorplanimagesize").attr("src", data["Image"]);
											$scope.SVGContainerResize();
										}
									}
									SetButtonStates();
								});
							});
					}
				}
			});

			SetButtonStates();
			$('#modal').hide();
		}

		RefreshUnusedDevicesComboArray = function () {
			$.UnusedDevices = [];
			$("#floorplaneditcontent #comboactiveplan").empty();
			$.ajax({
				url: "json.htm?type=command&param=getunusedfloorplanplans&unique=false",
				async: false,
				dataType: 'json',
				success: function (data) {
					if (typeof data.result != 'undefined') {
						$.each(data.result, function (i, item) {
							$.UnusedDevices.push({
								idx: item.idx,
								name: item.Name
							});
						});
						$.each($.UnusedDevices, function (i, item) {
							var option = $('<option />');
							option.attr('value', item.idx).text(item.name);
							$("#floorplaneditcontent #comboactiveplan").append(option);
						});
					}
				}
			});
		}

		ShowFloorplans = function () {
			var oTable;

			$('#modal').show();

			Device.useSVGtags = true;
			Device.backFunction = 'ShowFloorplans';
			Device.switchFunction = function() { RefreshDevices(); };
			Device.contentTag = 'floorplaneditcontent';

			var htmlcontent = "";
			htmlcontent += $('#floorplaneditmain').html();
			$('#floorplaneditcontent').html($compile(htmlcontent)($scope));
			$('#floorplaneditcontent').i18n();

			oTable = $('#floorplantable').dataTable({
				"sDom": '<"H"lfr>t<"F"ip>',
				"bSort": false,
				"bProcessing": true,
				"bStateSave": true,
				"bJQueryUI": true,
				"aLengthMenu": [[10, 25, 100, -1], [10, 25, 100, "All"]],
				"iDisplayLength": 5,
				"sPaginationType": "full_numbers",
				language: $.DataTableLanguage
			});

			oTable = $('#plantable2').dataTable({
				"sDom": '<"H"lfr>t<"F"ip>',
				"bSort": false,
				"bProcessing": true,
				"bStateSave": false,
				"bJQueryUI": true,
				"aLengthMenu": [[5, 10, 25, 100, -1], [5, 10, 25, 100, "All"]],
				"iDisplayLength": 10,
			});

			oTable = $('#imagetable').dataTable({
				"sDom": '<"H"lfr>t<"F"ip>',
				"bSort": true,
				"bProcessing": true,
				"bStateSave": false,
				"bJQueryUI": true,
				"bFilter": false,
				"bLengthChange": false,
				language: $.DataTableLanguage,
				"iDisplayLength": 5
			});

			RefreshUnusedDevicesComboArray();

			RefreshFloorPlanTable();
			SetButtonStates();
			$('#modal').hide();
		}

		RefreshPlanTable = function (idx) {
			$.LastPlan = idx;
			$('#modal').show();

			// if we are zoomed in, zoom out before changing rooms by faking a click in the polygon
			if ($("#floorplangroup")[0].getAttribute("zoomed") == "true") {
				$scope.PolyClick();
			}
			$("#roomplangroup").empty();
			$("#roompolyarea").attr("title", "");
			$("#roompolyarea").attr("points", "");
			$("#firstclick").remove();

			if (typeof $scope.mytimer != 'undefined') {
				$interval.cancel($scope.mytimer);
				$scope.mytimer = undefined;
			}
			var oTable = $('#floorplaneditcontent #plantable2').DataTable();
			oTable.clear().draw();
			Device.initialise();

			$.ajax({
				url: "json.htm?type=command&param=getfloorplanplans&idx=" + idx,
				async: false,
				dataType: 'json',
				success: function (data) {
					if (typeof data.result != 'undefined') {
						var totalItems = data.result.length;
						var planGroup = $("#roomplangroup")[0];
						$.each(data.result, function (i, item) {
							oTable.row.add({
								"DT_RowId": item.idx,
								"Area": item.Area,
								"Name": item.Name,
								"0": $('<div/>').text(item.Name).html(),
								"1": ((item.Area.length == 0) ? '<i class="fa-solid fa-circle-xmark dz-chrome-icon dz-act-danger"></i>' : '<i class="fa-solid fa-circle-check dz-chrome-icon dz-act-add"></i>'),
								"2": item.Area
							}).draw();
							var el = makeSVGnode('polygon', { id: item.Name + "_Room", 'class': "nothoverable", points: item.Area }, '');
							el.appendChild(makeSVGnode('title', null, item.Name));
							planGroup.appendChild(el);
						});
						if ((typeof $.myglobals.RoomColour != 'undefined') &&
							(typeof $.myglobals.InactiveRoomOpacity != 'undefined')) {
							$(".nothoverable").css({
								'fill': $.myglobals.RoomColour,
								'fill-opacity': $.myglobals.InactiveRoomOpacity / 100,
								'stroke': $.myglobals.RoomColour,
								'stroke-opacity': 90
							});
						}
						/* Add a click handler to the rows - this could be used as a callback */
						$("#plantable2 tbody").off()
							.on('click', 'tr', function () {
								ConfirmNoUpdate(this, function (param) {
									// if we are zoomed in, zoom out before changing rooms by faking a click in the polygon
									if ($("#floorplangroup")[0].getAttribute("zoomed") == "true") {
										$scope.PolyClick();
									}
									if ($(param).hasClass('row_selected')) {
										$(param).removeClass('row_selected');
										Device.initialise();
										$("#roompolyarea").attr("title", "");
										$("#roompolyarea").attr("points", "");
										$("#firstclick").remove();
										$("#floorplangroup").attr("planidx", "");
										$('#floorplanimage').css('cursor', 'auto');
									}
									else {
										oTable.$('tr.row_selected').removeClass('row_selected');
										$(param).addClass('row_selected');
										Device.initialise();
										var anSelected = fnGetSelected(oTable);
										if (anSelected.length !== 0) {
											var data = oTable.row(anSelected[0]).data();
											var idx = data["DT_RowId"];
											$("#floorplaneditcontent #delclractive #activeplandelete").attr("href", "javascript:DeleteFloorplanPlan(" + idx + ")");
											$("#floorplaneditcontent #delclractive #activeplanupdate").attr("href", "javascript:UpdateFloorplanPlan(" + idx + ",false)");
											$("#floorplaneditcontent #delclractive #activeplanclear").attr("href", "javascript:UpdateFloorplanPlan(" + idx + ",true)");
											$("#roompolyarea").attr("title", data["Name"]);
											$("#roompolyarea").attr("points", data["2"]);
											$("#floorplangroup").attr("planidx", idx);
											$('#floorplanimage').css('cursor', 'crosshair');
											ShowDevices(idx);
										}
									}
									SetButtonStates();
								});
							});
					}
				}
			});

			SetButtonStates();
			$('#modal').hide();
		}

		AddUnusedPlan = function () {
			if ($.devIdx == -1) {
				return;
			}

			var PlanIdx = $("#floorplaneditcontent #comboactiveplan option:selected").val();
			if (typeof PlanIdx == 'undefined') {
				return;
			}
			$.ajax({
				url: "json.htm?type=command&param=addfloorplanplan&idx=" + $.devIdx +
				"&planidx=" + PlanIdx,
				async: false,
				dataType: 'json',
				success: function (data) {
					if (data.status == 'OK') {
						RefreshPlanTable($.devIdx);
						RefreshUnusedDevicesComboArray();
					}
					else {
						ShowNotify('Problem adding Plan!', 2500, true);
					}
				},
				error: function () {
					HideNotify();
					ShowNotify('Problem adding Plan!', 2500, true);
				}
			});

			SetButtonStates();
		}

		UpdateFloorplanPlan = function (planidx, clear) {
			var PlanArea = '';
			if (clear != true) {
				PlanArea = $("#roompolyarea").attr("points");
			}
			$.ajax({
				url: "json.htm?type=command&param=updatefloorplanplan&planidx=" + planidx +
				"&area=" + PlanArea,
				async: false,
				dataType: 'json',
				success: function (data) {
					if (data.status == 'OK') {
						//				RefreshPlanTable($.devIdx);
					}
					else {
						ShowNotify('Problem updating Plan!', 2500, true);
					}
				},
				error: function () {
					HideNotify();
					ShowNotify('Problem updating Plan!', 2500, true);
				}
			});
			var deviceParent = $("#DeviceIcons")[0];
			for (var i = 0; i < deviceParent.childNodes.length; i++) {
				if (deviceParent.childNodes[i].getAttribute('onfloorplan') != 'false') {
					$.ajax({
						url: "json.htm?type=command&param=setplandevicecoords" +
						"&idx=" + deviceParent.childNodes[i].getAttribute('idx') +
						"&planidx=" + planidx +
						"&xoffset=" + deviceParent.childNodes[i].getAttribute('xoffset') +
						"&yoffset=" + deviceParent.childNodes[i].getAttribute('yoffset') +
						"&DevSceneType=" + deviceParent.childNodes[i].getAttribute('devscenetype'),
						async: false,
						dataType: 'json',
						success: function (data) {
							if (data.status == 'OK') {
								//						RefreshPlanTable($.devIdx);
							}
							else {
								ShowNotify('Problem udating Device Coordinates!', 2500, true);
							}
						},
						error: function () {
							HideNotify();
							ShowNotify('Problem updating Device Coordinates!', 2500, true);
						}
					});
				}
			}

			RefreshPlanTable($.devIdx);
		}

		ConfirmNoUpdate = function (param, yesFunc) {
			if ($('#floorplaneditcontent #delclractive #activeplanupdate').attr("class") == "btnstyle3") {
				bootbox.confirm($.t("You have unsaved changes, do you want to continue?"),
					function (result) {
						if (result == true) {
							yesFunc(param);
						}
					});
			} else {
				yesFunc(param);
			}
		}

		DeleteFloorplanPlan = function (planidx) {
			bootbox.confirm($.t("Are you sure to delete this Plan from the Floorplan?"), function (result) {

				if (result == true) {
					$.ajax({
						url: "json.htm?type=command&param=deletefloorplanplan&idx=" + planidx,
						async: false,
						dataType: 'json',
						success: function (data) {
							RefreshUnusedDevicesComboArray();
							RefreshPlanTable($.devIdx);
						},
						error: function () {
							HideNotify();
							ShowNotify('Problem deleting Plan!', 2500, true);
						}
					});
				}
			});
		}

		RefreshDevices = function () {
			if ((typeof $("#floorplangroup") != 'undefined') &&
				(typeof $("#floorplangroup")[0] != 'undefined')) {

				if (typeof $scope.mytimer != 'undefined') {
					$interval.cancel($scope.mytimer);
					$scope.mytimer = undefined;
				}

				if ($("#floorplangroup")[0].getAttribute("planidx") != "") {
					Device.useSVGtags = true;
					$http({
						url: "json.htm?type=command&param=getdevices&filter=all&used=true&order=Name&plan=" + $("#floorplangroup")[0].getAttribute("planidx") + "&lastupdate=" + window.myglobals.LastUpdate
					}).then(function successCallback(response) {
						var data = response.data;
						if (typeof data.ActTime != 'undefined') {
							window.myglobals.LastUpdate = data.ActTime;
						}
						// insert devices into the document
						if (typeof data.result != 'undefined') {
							$.each(data.result, function (i, item) {
								item.Scale = $("#floorplangroup")[0].getAttribute("scalefactor");
								var dev = Device.create(item);
								dev.setDraggable($("#floorplangroup")[0].getAttribute("zoomed") == "false");
								dev.htmlMinimum($("#roomplandevices")[0]);
							});
						}
						// Add Drag and Drop handler
						$('.DeviceIcon').draggable().off('.floorplanedit')
							.bind('drag.floorplanedit', function (event, ui) {
								// update coordinates manually, since top/left style props don't work on SVG
								var parent = event.target.parentNode;
								if (parent) {
									if (parent.getAttribute("onfloorplan") == 'false') {
										parent.setAttribute("onfloorplan", 'true');
										parent.setAttribute("opacity", '');
									}
									var Scale = Device.xImageSize / $("#floorplaneditor").width();
									var offset = $("#floorplanimage").offset();
									if (!offset) return;
									var xoffset = Math.round((event.pageX - offset.left - (Device.iconSize / 2)) * Scale);
									var yoffset = Math.round((event.pageY - offset.top - (Device.iconSize / 2)) * Scale);
									if (isNaN(xoffset) || isNaN(yoffset)) return;
									if (xoffset < 0) xoffset = 0;
									if (yoffset < 0) yoffset = 0;
									if (xoffset > (Device.xImageSize - Device.iconSize)) xoffset = Device.xImageSize - Device.iconSize;
									if (yoffset > (Device.yImageSize - Device.iconSize)) yoffset = Device.yImageSize - Device.iconSize;
									parent.setAttribute("xoffset", xoffset);
									parent.setAttribute("yoffset", yoffset);
									parent.setAttribute("transform", 'translate(' + xoffset + ',' + yoffset + ') scale(' + $("#floorplangroup").attr("scalefactor") + ')');
									var objData = document.querySelector('#DeviceDetails').querySelector('[id="' + event.target.parentNode.id + '"]');
									if (objData != undefined) {
										objData.setAttribute("xoffset", xoffset);
										objData.setAttribute("yoffset", yoffset);
										objData.setAttribute("transform", 'translate(' + xoffset + ',' + yoffset + ') scale(' + $("#floorplangroup").attr("scalefactor") + ')');
									}
									$('#floorplaneditcontent #delclractive #activeplanupdate').attr("class", "btnstyle3");
/*									
									if ($.browser.mozilla) // nasty hack for FireFox.  FireFox forgets to display the icon once you start dragging so we need to remind it
									{
										(event.target.style.display == "inline") ? event.target.style.display = "none" : event.target.style.display = "inline";
									}
*/									
								}
							})
							.bind('dragstop.floorplanedit', function (event, ui) {
								event.target.style.display = "inline";
							});

						$interval.cancel($scope.mytimer);
						$scope.mytimer = $interval(function () {
							RefreshDevices();
						}, 10000);
					}, function errorCallback(response) {
						$interval.cancel($scope.mytimer);
						$scope.mytimer = $interval(function () {
							RefreshDevices();
						}, 10000);
					});
				}
			}
		}

		ShowDevices = function (idx) {
			if (typeof $("#floorplangroup") != 'undefined') {
				Device.useSVGtags = true;
				Device.initialise();
				$("#roomplandevices").empty();
				$("#floorplangroup")[0].setAttribute("planidx", idx);
				window.myglobals.LastUpdate = 0;
				RefreshDevices();
			}
		}

		$scope.SVGContainerMouseLeave = function() {
			$("#guidelines").empty();
		}
		
		$scope.SVGContainerMouseMove = function(event) {
			var Scale = Device.xImageSize / $("#floorplaneditor").width();
			var offset = $("#floorplanimage").offset();
			var xoffset = Math.round((event.pageX - offset.left) * Scale);
			var yoffset = Math.round((event.pageY - offset.top) * Scale);

			if (xoffset < 0) return;
			if (yoffset < 0) return;
			
			$scope.MouseX = xoffset;
			$scope.MouseY = yoffset;
			if ($("#floorplangroup").attr("zoomed") == "false") {
				if ($("#guidelines").children().length == 0) {
					$("#guidelines").append(makeSVGnode('line', { id:"vertLine", x1:xoffset, y1:"0", x2:xoffset, y2:5000, style:"cursor:crosshair; stroke:rgb(255,0,0);stroke-width:2" }, '', ''));
					$("#guidelines").append(makeSVGnode('line', { id:"horiLine", x1:"0", y1:yoffset, x2:5000, y2:yoffset, style:"cursor:crosshair; stroke:rgb(255,0,0);stroke-width:2" }, '', ''));
				} else {
					$('#vertLine').attr("x1", xoffset);
					$('#vertLine').attr("x2", xoffset);
					$('#horiLine').attr("y1", yoffset);
					$('#horiLine').attr("y2", yoffset);
				}
			}  else {
				$("#guidelines").empty();
			}
		}
		
		$scope.SVGContainerResize = function () {
			if ((typeof $("#floorplaneditor") != 'undefined') && (typeof $("#floorplanimagesize") != 'undefined') && (typeof $("#floorplanimagesize")[0] != 'undefined') && ($("#floorplanimagesize")[0].naturalWidth != 'undefined')) {
				$("#floorplaneditor")[0].setAttribute('naturalWidth', $("#floorplanimagesize")[0].naturalWidth);
				$("#floorplaneditor")[0].setAttribute('naturalHeight', $("#floorplanimagesize")[0].naturalHeight);
				$("#floorplaneditor")[0].setAttribute('svgwidth', $("#svgcontainer").width());
				var ratio = $("#floorplanimagesize")[0].naturalWidth / $("#floorplanimagesize")[0].naturalHeight;
				$("#floorplaneditor")[0].setAttribute('ratio', ratio);
				var svgHeight = $("#floorplaneditor").width() / ratio;
				$("#floorplaneditor").height(svgHeight);
			}
		}
		
		
		init();

		function init() {
			Device.initialise();
			$scope.MakeGlobalConfig();
			ShowFloorplans();
			$("#svgcontainer").resize(function () { $scope.SVGContainerResize(); });
		};
		$scope.$on('$destroy', function () {
			if (typeof $scope.mytimer != 'undefined') {
				$interval.cancel($scope.mytimer);
				$scope.mytimer = undefined;
			}
			$("#floorplanimage").off();
			$("#roompolyarea").off();
			$("#svgcontainer").off();
		});
	}]);
});