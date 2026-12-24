define(['app'], function (app) {
	app.controller('RestoreDatabaseController', ['$scope', '$rootScope', '$window', '$location', '$http', '$interval', function ($scope, $rootScope, $window, $location, $http, $interval) {

		$scope.selected_file = "";
		$scope.uploading = false;
		$scope.restoring = false;
		$scope.uploadProgress = 0;
		$scope.errorMessage = "";
		$scope.isDragOver = false;

		var pollTimer = null;
		var destroyed = false;

		init();

		$scope.uploadFile = function () {
			$scope.uploading = true;
			$scope.restoring = false;
			$scope.uploadProgress = 0;
			$scope.errorMessage = "";

			var formData = new FormData();
			formData.append('dbasefile', $scope.file);

			$http({
				method: 'POST',
				url: 'restoredatabase.webem',
				data: formData,
				headers: { 'Content-Type': undefined },
				uploadEventHandlers: {
					progress: function (e) {
						if (e.lengthComputable) {
							$scope.uploadProgress = Math.round(100 * e.loaded / e.total);
							if ($scope.uploadProgress >= 100 && !$scope.restoring) {
								// Upload complete, the response follows when the server
								// has finished restoring and restarting the hardware.
								$scope.restoring = true;
							}
						}
					}
				}
				// No timeout: a large database over a slow link takes long
			}).then(function successCallback(response) {
				if (response.data && response.data.status === 'OK') {
					handleRestoreComplete();
				} else {
					showError($.t('Database restore failed. Please check the Domoticz log for details.'));
				}
			}, function errorCallback(response) {
				if (response.status === 413) {
					showError($.t('Database file is too large.'));
				} else if (response.status > 0) {
					showError($.t('Database restore failed. Please check the Domoticz log for details.'));
				} else if ($scope.restoring && !destroyed) {
					// The file was uploaded but the response got lost
					startServerPoll();
				} else {
					showError($.t('Connection lost during restore. Please wait and check the system.'));
				}
			});
		};

		function handleRestoreComplete() {
			$scope.uploading = false;
			$scope.restoring = false;
			bootbox.alert($.t('Database restored successfully. The system will now reload.'), function () {
				$window.location = '/#Dashboard';
			});
		}

		function showError(message) {
			$scope.uploading = false;
			$scope.restoring = false;
			$scope.errorMessage = message;
		}

		function cancelPoll() {
			if (pollTimer) {
				$interval.cancel(pollTimer);
				pollTimer = null;
			}
		}

		function startServerPoll() {
			var checkCount = 0;
			pollTimer = $interval(function () {
				checkCount++;
				// Timeout after 2 minutes
				if (checkCount > 60) {
					cancelPoll();
					showError($.t('Server did not respond in time. Please check the system and reload the page.'));
					return;
				}
				$http.get('json.htm?type=command&param=getversion', { timeout: 3000 })
					.then(function (resp) {
						if (pollTimer && resp.data && resp.data.status === 'OK') {
							// A reachable server says nothing about the restore itself
							cancelPoll();
							showError($.t('The server is back, but the result of the restore is unknown. Please check the Domoticz log.'));
						}
					}, function () {
						// Server not ready yet, keep polling
					});
			}, 2000);
		}

		$scope.onSubmit = function () {
			if (!$scope.file) {
				return;
			}
			bootbox.confirm($.t('Are you sure you want to restore this database? Current data will be overwritten.'), function (result) {
				if (result) {
					$scope.$apply(function () {
						$scope.uploadFile();
					});
				}
			});
		};

		$scope.$on('$destroy', function () {
			destroyed = true;
			cancelPoll();
		});

		function init() {
			$('#restorecontent').i18n();

			var dropZone = document.getElementById('drop-zone');
			if (dropZone) {
				dropZone.addEventListener('dragover', function (e) {
					e.preventDefault();
					e.stopPropagation();
					$scope.$apply(function () { $scope.isDragOver = true; });
				});
				dropZone.addEventListener('dragleave', function (e) {
					e.preventDefault();
					e.stopPropagation();
					$scope.$apply(function () { $scope.isDragOver = false; });
				});
				dropZone.addEventListener('drop', function (e) {
					e.preventDefault();
					e.stopPropagation();
					$scope.$apply(function () {
						$scope.isDragOver = false;
						var files = e.dataTransfer.files;
						if (files && files.length > 0) {
							$scope.file = files[0];
							$scope.selected_file = files[0].name;
						}
					});
				});
			}
		};
	}]);
});
