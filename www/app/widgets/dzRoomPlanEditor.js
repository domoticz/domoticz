define(['app'], function (app) {
    'use strict';

    // Room plan rows for the device edit dialogs, the counterpart of the "Roomplan" section
    // on the edit page of a switch. Changes are applied immediately, not when the dialog is saved.
    app.factory('dzRoomPlanEditor', ['$q', '$rootScope', 'domoticzApi', 'dzApiHelper', 'deviceApi', function ($q, $rootScope, domoticzApi, dzApiHelper, deviceApi) {

        var DEVICE_TYPE = 0; // DevSceneType of a device, a scene/group is 1

        var rowsHtml =
            '<tr class="dz-roomplan-row">' +
                '<td align="right" valign="top"><label><span data-i18n="Roomplan">Roomplan</span>: </label></td>' +
                '<td class="dz-roomplan-list"></td>' +
            '</tr>' +
            '<tr class="dz-roomplan-row dz-roomplan-add">' +
                '<td align="right"><label><span data-i18n="Room Plans">Room Plans</span>: </label></td>' +
                '<td>' +
                    '<select style="width:200px" class="combobox ui-corner-all"></select> ' +
                    '<button type="button" class="btnstyle3" data-i18n="Add Plan">Add Plan</button>' +
                '</td>' +
            '</tr>';

        function getPlans() {
            return domoticzApi.sendCommand('getplans', { displayhidden: '1' }).then(function (response) {
                return response.result || [];
            });
        }

        // Always ask the server: with a room selected, the devices of a page only list that room in PlanIDs
        function getDevicePlanIds(deviceIdx) {
            return deviceApi.getDeviceInfo(deviceIdx).then(function (device) {
                return (device.PlanIDs || []).map(Number);
            });
        }

        function addDeviceToPlan(deviceIdx, planIdx) {
            return domoticzApi.sendCommand('addplanactivedevice', {
                idx: planIdx,
                activeidx: deviceIdx,
                activetype: DEVICE_TYPE
            });
        }

        function removeDeviceFromPlan(deviceIdx, planIdx) {
            return domoticzApi.sendCommand('getplandevices', { idx: planIdx }).then(function (response) {
                // A scene can have the same idx as the device
                var entries = (response.result || []).filter(function (entry) {
                    return Number(entry.type) === DEVICE_TYPE && Number(entry.devidx) === Number(deviceIdx);
                });
                return $q.all(entries.map(function (entry) {
                    return domoticzApi.sendCommand('deleteplandevice', { idx: entry.idx });
                }));
            });
        }

        // Reloads the rows of the dialog that was opened last
        var reload;

        // Adds the room plan rows for a device below the description in the form of an edit dialog
        function attach($form, deviceIdx) {
            // Dialogs of an earlier visit to the page stay in the document, the first one is opened
            $form = $form.first();
            $form.find('.dz-roomplan-row').remove();

            var $rows = $(rowsHtml).hide();
            var $list = $rows.find('.dz-roomplan-list');
            var $addRow = $rows.filter('.dz-roomplan-add');
            var $select = $addRow.find('select');

            $form.find('#devicedescription').closest('tr').after($rows);

            // Some dialogs press Update on Enter, here it has to press the focused button
            $rows.on('keydown', function (event) {
                if (event.keyCode === 13) {
                    event.stopPropagation();
                }
            });
            $addRow.find('button').on('click', function () {
                apply(addDeviceToPlan, $select.val());
            });

            var lastRequest = 0;
            reload = load;
            load().then(function () {
                // The dialog is already open, keep it centered now that it is higher
                var $dialog = $form.closest('.ui-dialog-content');
                if ($dialog.length) {
                    $dialog.dialog('option', 'position', $dialog.dialog('option', 'position'));
                }
            });

            function apply(change, planIdx) {
                // Shows its own message when the user has no admin rights
                dzApiHelper.checkAdminPermissions().then(function () {
                    return change(deviceIdx, planIdx).catch(function () {
                        showError('Problem updating Device!');
                    }).then(function () {
                        // With a room selected, the device can have to leave the page behind the dialog.
                        // Also after an error, the server can have saved the change before it.
                        $rootScope.$broadcast('device_plans_changed');
                        // The dialog can have been opened again in the meantime
                        return reload();
                    });
                }, angular.noop);
            }

            function load() {
                var request = ++lastRequest;
                return $q.all([getPlans(), getDevicePlanIds(deviceIdx)]).then(function (data) {
                    // A slow answer must not replace a newer one
                    if (request === lastRequest) {
                        render(data[0], data[1]);
                    }
                }, function () {
                    showError('Failed to load data');
                });
            }

            function showError(message) {
                HideNotify();
                ShowNotify($.t(message), 2500, true);
            }

            function render(plans, devicePlanIds) {
                var isAssigned = function (plan) { return devicePlanIds.indexOf(Number(plan.idx)) !== -1; };
                var assigned = plans.filter(isAssigned);
                var available = plans.filter(function (plan) { return !isAssigned(plan); });

                $list.empty();
                assigned.forEach(function (plan) {
                    $('<div></div>')
                        .append($('<span></span>').text(plan.Name + ' '))
                        .append($('<button type="button" class="btn btn-icon" style="text-shadow: none"><i class="fa-solid fa-trash-can dz-chrome-icon dz-act-danger"></i></button>')
                            .attr('title', $.t('Delete'))
                            .on('click', function () {
                                apply(removeDeviceFromPlan, plan.idx);
                            }))
                        .appendTo($list);
                });
                if (!assigned.length) {
                    $list.text($.t('No roomplan assigned'));
                }

                $select.empty();
                available.forEach(function (plan) {
                    $('<option></option>').attr('value', plan.idx).text(plan.Name).appendTo($select);
                });

                $rows.show();
                $addRow.toggle(available.length > 0);
            }
        }

        return {
            attach: attach
        };
    }]);
});
