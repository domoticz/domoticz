define(['lodash', 'Base', 'DomoticzBase', 'DataLoader', 'ChartLoader', 'ChartZoomer'], function (_, Base, DomoticzBase, DataLoader, ChartLoader, ChartZoomer) {

    // Server wall-clock minus browser clock, in chart coordinates (server time
    // strings parsed as if browser-local). Shared by all chart instances and
    // kept up to date from time_update events, so a chart created later starts
    // with the right offset even before its own first time_update.
    let sharedServerTimeOffsetMs = null;

    function RefreshingChart(
            baseParams, angularParams, domoticzParams, params,
            dataLoader = new DataLoader(),
            chartLoader = new ChartLoader(angularParams.location),
            chartZoomer = new ChartZoomer()) {
        DomoticzBase.call(this, baseParams, angularParams, domoticzParams);
        const self = this;
        self.consoledebug('device -> '
            + 'idx:' + params.device.idx
            + ', name:' + params.device.Name
            + ', type:' + params.device.Type
            + ', subtype:' + params.device.SubType
            + ', sensorType:' + params.sensorType);
        self.sensorType = params.sensorType;
        self.ctrl = params.ctrl;
        self.range = params.range;
        self.chartName = params.chartName;
        self.chartNameIsToggling = params.chartNameIsToggling;
        self.device = params.device;
        self.dataSupplier = params.dataSupplier;
        self.dataSupplier.device = params.device;
        self.extendDataRequest = params.dataSupplier.extendDataRequest || function (dataRequest) { return dataRequest; };
        self.synchronizeYaxes = params.synchronizeYaxes;
        const chartDefinition = createChartDefinition(params.highchartTemplate);
        chartDefinition.range = params.range;
        const containerEl = self.$element.find('.chartcontainer');
        if (params.device.idx !== undefined && params.device.idx !== null && params.range !== undefined) {
            containerEl.attr('id', 'chart-' + params.device.idx + '-' + params.range);
        }
        self.chart = containerEl.highcharts(chartDefinition).highcharts();
        // Disable the Highcharts Reset Zoom button
        self.chart.showResetZoom = function () {};
        self.autoRefreshIsEnabled = params.autoRefreshIsEnabled;
        self.refreshTimestamp = 0;

        // Chart timestamps are the server's wall-clock parsed as if browser-local
        // (GetLocalTimestampFromString), so "now" for axis windows must be the
        // server's wall-clock in those same coordinates. The browser's own clock
        // is only a fallback until the first time_update tells us the offset;
        // with a browser in another timezone it is hours off and would clip the
        // newest data (or show a bogus missing-data band).
        function serverNow() {
            return sharedServerTimeOffsetMs !== null
                ? Date.now() + sharedServerTimeOffsetMs
                : Date.now();
        }

        // "Now" in the coordinates of this chart's points: true epoch when the
        // data carried per-point epochs, the server's wall-clock otherwise.
        function chartNow() {
            return self._pointsAreEpoch ? Date.now() : serverNow();
        }

        self.isZoomLeftSticky = false;
        self.isZoomRightSticky = false;
        self.isZoomed = false;

        refreshChartData(function () {
            self.$scope.chartTitle = chartTitle();
            self.$scope.chartTitleToggling = chartTitleIsToggling();
            initialZoom();
        });
        // Slot comparison in the time_update handler is in server time; seeding
        // it from a browser clock ahead of the server would block auto-refresh
        // until the browser clock's slot is reached.
        self.refreshTimestamp = serverNow();
        configureZoomingAndPanning();
        configureSpikeContextMenu();

        // The exported image carries the heading shown above the chart (name plus period);
        // the heading may contain markup (Compare), the export title must be plain text
        self.$scope.$watch('chartTitle', function (title) {
            if (self.chart && typeof title === 'string' && title !== '') {
                self.chart.options.exporting.chartOptions.title.text = $('<div>').html(title).text().trim();
            }
        });

        self.$scope.$on('$routeChangeStart', function($event, next, current) {
            if (self.chart) {
                self.chart.tooltip.hide();
            }
        });

        // The log pages create a chart per range and never took them down: every visit left
        // its charts (SVG, pointer listeners, data) alive in Highcharts.charts. Destroy them
        // with the scope, and let a data refresh that was still in flight find nothing to do.
        self.$scope.$on('$destroy', function () {
            if (self.chart) {
                self.chart.destroy();
                self.chart = null;
            }
        });

        if (true) {
            refreshChartDataEveryTimeUpdate();
        } else {
            refreshChartDataEveryDeviceUpdate();
        }

        function refreshChartDataEveryTimeUpdate() {
            self.$scope.$on('time_update', function (event, update) {
                if (update.serverTime) {
                    const parsed = GetLocalTimestampFromString(update.serverTime);
                    if (isFinite(parsed)) {
                        sharedServerTimeOffsetMs = parsed - Date.now();
                        // refreshTimestamp is seeded from the browser clock when
                        // the offset is not yet known; a browser ahead of the
                        // server would leave it in a future slot and block
                        // auto-refresh, so clamp it to the server time.
                        if (self.refreshTimestamp > parsed) {
                            self.refreshTimestamp = parsed;
                        }
                        // The axis window was rendered with a materially different
                        // offset: browser clock fallback before the first
                        // time_update, or the offset itself moved (DST starts or
                        // ends in one timezone but not the other, or the browser
                        // changed timezone). Redo the render so the window tracks
                        // server "now".
                        const used = self._axisNowOffsetUsed;
                        if (used !== undefined
                            && Math.abs(sharedServerTimeOffsetMs - (used !== null ? used : 0)) > 300000) {
                            self._axisNowOffsetUsed = undefined;
                            refreshChartData();
                            self.refreshTimestamp = parsed;
                        }
                    }
                }
                if (self.autoRefreshIsEnabled()) {
                    const serverTime = GetLocalTimestampFromString(update.serverTime);
                    const secondsIntoCurrentSlot = Math.floor(serverTime % (300 * 1000) / 1000);
                    if (3 < secondsIntoCurrentSlot) {
                        const currentSlot = Math.floor(serverTime / (300 * 1000));
                        const refreshSlot = Math.floor(self.refreshTimestamp / (300 * 1000));
                        if (refreshSlot < currentSlot) {
                            refreshChartData();
                            self.refreshTimestamp = serverTime;
                        }
                    }
                } else {
                    self.refreshTimestamp = 0;
                }
            });
        }

        function refreshChartDataEveryDeviceUpdate() {
            self.$scope.$on('device_update', function (event, device) {
                if (params.autoRefreshIsEnabled() && device.idx === self.device.idx) {
                    refreshChartData();
                }
            });
        }

        // Phone widths: the rotated y-axis titles and the outer spacing took a third of a
        // 318px chart, leaving too little plot to pinch-zoom in. Below 500px the titles go
        // (the legend already names every series) and the spacing shrinks; both come back
        // when the chart is wide again. Done per axis rather than through a responsive
        // rule: a yAxis object in a responsive rule collapses a multi-axis chart to one axis.
        function applyNarrowLayout(chart) {
            if (chart.dzApplyingNarrow) {
                return;
            }
            const narrow = chart.chartWidth < 500;
            let changed = false;
            // axis.update() re-initialises the axis object, so the saved titles live on the chart
            const saved = chart.dzWideTitles || (chart.dzWideTitles = {});
            chart.yAxis.forEach(function (axis, index) {
                const current = (axis.options.title && axis.options.title.text) || '';
                if (narrow && current) {
                    saved[index] = current;
                    axis.update({ title: { text: null } }, false);
                    changed = true;
                } else if (!narrow && !current && saved[index]) {
                    axis.update({ title: { text: saved[index] } }, false);
                    delete saved[index];
                    changed = true;
                }
            });
            const spacing = narrow ? 2 : 10;
            if ((chart.options.chart.spacingLeft || 10) !== spacing) {
                chart.update({ chart: { spacingLeft: spacing, spacingRight: spacing } }, false);
                changed = true;
            }
            if (changed) {
                chart.dzApplyingNarrow = true;
                try {
                    chart.redraw();
                } finally {
                    chart.dzApplyingNarrow = false;
                }
            }
        }

        function createChartDefinition(template) {
            return _.merge({
                    chart: {
                        type: (self.dataSupplier.isShortLogChart) ? 'area' : 'spline',
                        zoomType: 'x',
                        marginTop: 45,
                        panning: true,
                        panKey: 'shift',
                        events: {
                            render: function () {
                                applyNarrowLayout(this);
                            }
                        }
                    },
                    xAxis: {
                        type: 'datetime',
                        gridLineColor: '#aaaaaa',
                        gridLineDashStyle: 'dot',
                        gridLineWidth: .5,
                        events: {
                            setExtremes: function (e) {
                                const xAxis = self.chart.xAxis[0];
                                self.consoledebug(function () {
                                    return 'xAxis.setExtremes():\n'
                                        + '    dataMin:' + Base.dateToString(xAxis.dataMin) + ', e.min:' + Base.dateToString(e.min) + '\n'
                                        + '    dataMax:' + Base.dateToString(xAxis.dataMax) + ', e.max:' + Base.dateToString(e.max);
                                });
                                if (e.min === null && e.max === null || e.min <= xAxis.dataMin && xAxis.dataMax <= e.max) {
                                    self.isZoomLeftSticky = false;
                                    self.isZoomRightSticky = false;
                                    self.isZoomed = false;
                                    self.consoledebug('Reset zoom ' + self + ': left-sticky:' + self.isZoomLeftSticky + ', right-sticky:' + self.isZoomRightSticky);
                                } else {
                                    const wasMouseDrag = self.mouseDownPosition !== self.mouseUpPosition;
                                    if (wasMouseDrag) {
                                        const wasMouseUpRightOfMouseDown = self.mouseDownPosition < self.mouseUpPosition;
                                        self.isZoomLeftSticky = wasMouseUpRightOfMouseDown ? self.wasCtrlMouseDown : self.wasCtrlMouseUp;
                                        self.isZoomRightSticky = wasMouseUpRightOfMouseDown ? self.wasCtrlMouseUp : self.wasCtrlMouseDown;
                                    }
                                    self.isZoomed = true;
                                    self.consoledebug('Set zoom ' + self + ': left-sticky:' + self.isZoomLeftSticky + ', right-sticky:' + self.isZoomRightSticky);
                                }
								if (self.seriesSuppliers !== undefined) {
									self.seriesSuppliers.forEach(function (seriesSupplier) {
										if (seriesSupplier.chartZoomLevelChanged !== undefined) {
											seriesSupplier.chartZoomLevelChanged(self.chart,
												e.min !== null ? e.min : xAxis.dataMin, e.max !== null ? e.max : xAxis.dataMax);
										}
									});
								}
                                if (self.isMouseDown) {
                                    self.isSynchronizeYaxesRequired = true;
                                } else {
                                    synchronizeYaxes(true);
                                }
                                self.$timeout(function () {
                                    self.$scope.zoomed = self.isZoomed;
                                }, 0, true);
                            }
                        }
                    },
                    yAxis: self.dataSupplier.yAxes.map(function (yAxis) {
                        return _.merge(
                            {
                                events: {
                                    setExtremes: function (e) {
                                        self.consoledebug(function () {
                                            return 'yAxis(' + yAxisToString(yAxis) + ').setExtremes():\n'
                                                + '    dataMin:' + yAxis.dataMin + ', e.min:' + e.min + '\n'
                                                + '    dataMax:' + yAxis.dataMax + ', e.max:' + e.max;
                                        });
                                    }
                                }
                            },
                            yAxis
                        );
                    }),
                    tooltip: {
                        className: 'chart-tooltip-container',
                        followTouchMove: self.$location.search().followTouchMove !== 'false',
                        outside: true,
                        crosshairs: true,
                        shared: true,
						//useHTML: true,
                        valueSuffix: self.dataSupplier.valueSuffix
                    },
                    plotOptions: {
                        series: {
                            point: {
                                events: {
                                    click: function (event) {
                                        self.consoledebug('Chart click: ' + event.point);
                                        self.chartPoint = event.point;
                                        self.chartPointPosition = self.touchStartPosition || self.mouseDownPosition;
                                        if (event.shiftKey === true) {
                                            if (deletePointIsSupported()) {
                                                self.domoticzDatapointApi.deletePoint(
                                                    self.device.idx,
                                                    event.point,
                                                    self.dataSupplier.isShortLogChart,
                                                    Intl.DateTimeFormat().resolvedOptions().timeZone
                                                ).then(function () {
                                                    self.$route.reload();
                                                });
                                            }
                                        }
                                    }
                                }
                            }
                        },
                        spline: {
                            lineWidth: 3,
                            states: {
                                hover: {
                                    lineWidth: 3
                                }
                            },
                            marker: {
                                enabled: false,
                                states: {
                                    hover: {
                                        enabled: true,
                                        symbol: 'circle',
                                        radius: 5,
                                        lineWidth: 1
                                    }
                                }
                            }
                        },
                        line: {
                            lineWidth: 3,
                            states: {
                                hover: {
                                    lineWidth: 3
                                }
                            },
                            marker: {
                                enabled: false,
                                states: {
                                    hover: {
                                        enabled: true,
                                        symbol: 'circle',
                                        radius: 5,
                                        lineWidth: 1
                                    }
                                }
                            }
                        },
                        area: {
							threshold: null,
                            lineWidth: 1.4,
                            marker: {
                                enabled: false
                            },
                            states: {
                                hover: {
                                    lineWidth: 2
                                }
                            },
							fillOpacity: 0.4
                        },
                        areasplinerange: {
                            marker: {
                                enabled: false
                            }
                        },
                        areaspline: {
                            lineWidth: 3,
                            marker: {
                                enabled: false
                            },
                            states: {
                                hover: {
                                    lineWidth: 3
                                }
                            }
                        },
                        column: {
                            pointPlacement: 0.5, // not 'between': see CounterLogParams (#6987)
                            borderWidth: 0,
                            minPointLength: 2,
                            pointPadding: 0.1,
                            groupPadding: 0,
                            dataLabels: {
                                enabled: false,
                                color: 'white'
                            }
                        }
                    },
                    title: { text: null },
                    exporting: {
                        chartOptions: {
                            title: {
                                text: typeof self.chartName === 'string' ? self.chartName : null
                            }
                        }
                    },
                    series: [],
                    legend: {
                        enabled: true
                    },
                    time: {
                        timezone: Intl.DateTimeFormat().resolvedOptions().timeZone
                    }
                },
                    template
                );
        }

        function refreshChartData(afterRefreshChartData) {
            const dataRequest = createDataRequest();
            const stopwatchDataRequest = stopwatch(function() { return 'sendRequest(' + JSON.stringify(dataRequest) + ')'; });
            self.domoticzApi
                .sendRequest(dataRequest)
                .then(function (data) {
                    if (!self.chart) {
                        return; // page left while the request was in flight
                    }
                    self.consoledebug(function () { return stopwatchDataRequest.log(); });
                    self.consoledebug(function () { return '[' + Base.dateToString(new Date()) + '] refreshing ' + self; });

                    const stopwatchCycle = stopwatch('cycle');
                    // Day graphs carry an exact epoch per point ('ts', added for
                    // the repeated hour at the end of DST) which DataLoader
                    // prefers over parsing the wall-clock string. Points with it
                    // are plotted at true epoch, so "now" for the axis window is
                    // the browser clock; points without it are plotted at the
                    // server's wall-clock, so "now" is serverNow().
                    self._pointsAreEpoch = !!(data.result && data.result.length
                        && typeof data.result[0].ts === 'number');
                    loadDataInChart(data);
                    prepareAxisRange();
                    synchronizeYaxes();
                    redrawChart();
                    addMissingDataPlotBand();
                    self.consoledebug(function () { return stopwatchCycle.log(); });
                    if (afterRefreshChartData !== undefined) {
                        afterRefreshChartData();
                    }

                    function loadDataInChart(data) {
                        const chartAnalysis = chartZoomer ? chartZoomer.analyseChart(self) : null;
                        dataLoader.prepareData(data, self);
                        dataLoader.loadData(data, self);
                        chartLoader.loadChart(self);
                        if (chartZoomer) {
                            chartZoomer.zoomChart(self, chartAnalysis);
                        }
                    }

                    function redrawChart() {
                        // Forces the legend to be redrawn as well
                        // self.chart.isDirtyLegend = true;
                        self.chart.redraw();
                    }

                    function prepareAxisRange() {
                        // Computes the window end (today) and updates the x-axis range before redraw.
                        // self._missingDataWindowEnd is used by zoom/reset buttons to end at today.
                        self._missingDataWindowEnd = null;
                        self._axisNowOffsetUsed = undefined;

                        if (self.range !== 'day' && self.range !== 'month' && self.range !== 'year' && self.range !== 'hour') {
                            return;
                        }

                        // Managed Counters can hold future-dated values; don't clamp the axis to today.
                        if (self.device && self.device.SubType === 'Managed Counter') {
                            return;
                        }
                        // For the hour chart, only apply when showing the last 24 hours ('1d' zoom)
                        if (self.range === 'hour' && self.$scope.zoomType !== '1d') {
                            return;
                        }

                        // Remember which offset this render used so a later,
                        // materially different offset triggers a re-render.
                        // Epoch-based points never consume the offset.
                        self._axisNowOffsetUsed = self._pointsAreEpoch ? undefined : sharedServerTimeOffsetMs;
                        var now = chartNow();
                        var windowEnd, windowStart = null;

                        if (self.range === 'hour') {
                            windowEnd = now;
                            windowStart = now - 24 * 3600 * 1000;
                        } else if (self.range === 'day') {
                            windowEnd = now;
                            var shortLogDays = (self.$scope.$root.config.FiveMinuteHistoryDays || 1);
                            windowStart = now - shortLogDays * 86400 * 1000;
                        } else { // month, year
                            // daily points sit on midnight and the chart adds half a day around bars,
                            // so ending later than today's point shows tomorrow
                            var d = new Date(now); d.setHours(0, 0, 0, 0);
                            windowEnd = d.getTime();
                        }

                        self._missingDataWindowEnd = windowEnd;

                        // Extend the axis to cover the current period (only when not user-zoomed)
                        if (!self.isZoomed) {
                            self.chart.xAxis[0].update({ min: windowStart, max: windowEnd }, false);
                        }
                    }

                    function addMissingDataPlotBand() {
                        // Called after redraw so the band renders on top of the chart.
                        var xAxis = self.chart.xAxis[0];
                        xAxis.removePlotBand('missing-data-indicator');

                        var windowEnd = self._missingDataWindowEnd;
                        if (!windowEnd) return;

                        var now = chartNow();
                        var dataMax = xAxis.dataMax;
                        if (!dataMax || !isFinite(dataMax)) return;

                        // Browser clock fallback in another timezone than the server:
                        // data can legitimately extend past the computed window end.
                        // Widen the window instead of clipping the newest points.
                        if (dataMax > windowEnd) {
                            self._missingDataWindowEnd = dataMax;
                            if (!self.isZoomed) {
                                xAxis.update({ max: dataMax }, true);
                            }
                            return;
                        }

                        var today = new Date(now); today.setHours(0, 0, 0, 0);
                        var lastDataDay = new Date(dataMax); lastDataDay.setHours(0, 0, 0, 0);

                        var hasMissingData = (self.range === 'hour')
                            ? (dataMax < now - 3600000)         // more than 1 hour gap for hour chart
                            : (self.range === 'day')
                            ? (dataMax < now - 300000)          // more than 5 min gap for short log
                            : (lastDataDay.getTime() < today.getTime()); // last entry before today

                        if (!hasMissingData) return;

                        // bars are centred on their day and take half a day on each side, lines do not
                        const hasBars = xAxis.series.some(function (series) { return series.type === 'column' && series.visible; });
                        const halfDay = hasBars && (self.range === 'month' || self.range === 'year') ? 12 * 3600 * 1000 : 0;

                        xAxis.addPlotBand({
                            id: 'missing-data-indicator',
                            from: dataMax + halfDay,
                            to: windowEnd + halfDay,
                            color: 'rgba(255, 80, 80, 0.15)',
                            zIndex: 3
                        });
                    }
                });

            function createDataRequest() {
                return self.extendDataRequest({
                    type: 'command',
                    param: 'graph',
                    sensor: self.sensorType,
                    range: self.range,
                    idx: self.device.idx
                });
            }
        }

        function synchronizeYaxes(redraw=false) {
            if (self.synchronizeYaxes) {
                const visibleSeries = self.chart.series.filter(function (s) { return s.visible; });
                const yAxes = visibleSeries.map(getYaxisForSeries).reduce(collectToSet, []);

                if (yAxes.length === 0) {
                    return;
                }

                yAxes.forEach(function (yAxis) {
                    yAxis.setExtremes(null, null, false);
                });
                self.chart.redraw();

                const iMin = yAxes.map(function (yAxis) { return yAxis.min; }).reduce(min, Infinity);
                const iMax = yAxes.map(function (yAxis) { return yAxis.max; }).reduce(max, -Infinity);

                const yAxisMinSynchronized = iMin === Infinity ? null : iMin;
                const yAxisMaxSynchronized = iMax === -Infinity ? null : iMax;

                if (isNaN(yAxisMinSynchronized) || isNaN(yAxisMaxSynchronized)) return;

                self.consoledebug('Synchronizing yAxes to extremes (' + yAxisMinSynchronized + ', ' + yAxisMaxSynchronized + '):');
                yAxes.forEach(function (yAxis) {
                    self.consoledebug('    yAxis:' + yAxisToString(yAxis));
                    yAxis.setExtremes(yAxisMinSynchronized, yAxisMaxSynchronized, redraw);
                });
            }

            function min(valueMin, value) {
                return Math.min(value, valueMin);
            }

            function max(valueMax, value) {
                return Math.max(value, valueMax);
            }

            function getYaxisForSeries(series) {
                return self.chart.yAxis[series.options.yAxis];
            }

            function collectToSet(set, item) {
                if (!set.includes(item)) {
                    set.push(item);
                }
                return set;
            }
        }

        function configureZoomingAndPanning() {
            const interTouchEndTouchStartPeriod = intParam('endDelay', 500);
            const touchStartPanningDelay = intParam('startPanningDelay', 400);
            const touchDeletePointDelay = intParam('deletePointDelay', 800);

            self.isMouseDown = false;

            self.chart.container.addEventListener('touchstart', function (e) {
                self.consoledebug('Touchstart at ' + e.touches[0].clientX + ' on ' + Math.round(e.timeStamp)
                    + (self.touchEndTimestamp === undefined ? '' : ', te:' + self.touchEndTimestamp));
                if (self.touchEndTimestamp === undefined || self.touchEndTimestamp + interTouchEndTouchStartPeriod < e.timeStamp) {
                    self.touchStartTimestamp = e.timeStamp;
                    self.touchStartPosition = e.touches[0].clientX;
                    self.touchEndTimestamp = undefined;
                    self.touchMoveTimestamp = undefined;
                }
            });
            self.chart.container.addEventListener('touchmove', function (e) {
                self.consoledebug('Touchmove at ' + e.touches[0].clientX + ' on ' + Math.round(e.timeStamp)
                    + (self.touchStartTimestamp === undefined ? '' : ', ts:' + self.touchStartTimestamp));
                if (self.touchMoveTimestamp === undefined) {
                    self.touchMoveTimestamp = e.timeStamp;
                    if (self.touchStartTimestamp + touchStartPanningDelay < e.timeStamp) {
                        self.chart.pointer.followTouchMove = false;
                        self.consoledebug('Start panning');
                    } else {
                        self.consoledebug('Start following tooltip');
                    }
                }
            });
            self.chart.container.addEventListener('touchend', function (e) {
                self.consoledebug('Touchend at ' + e.changedTouches[0].clientX + ' on ' + Math.round(e.timeStamp));
                if (self.touchMoveTimestamp !== undefined) {
                    if (!self.chart.pointer.followTouchMove) {
                        self.consoledebug('End panning');
                    } else {
                        self.consoledebug('End following tooltip');
                    }
                } else {
                    if (self.touchStartTimestamp + touchDeletePointDelay < e.timeStamp) {
                        if (self.chartPoint !== undefined && self.chartPointPosition === self.touchStartPosition) {
                            if (deletePointIsSupported()) {
                                self.consoledebug('Delete point ' + self.chartPoint + ' at ' + self.chartPointPosition);
                                self.domoticzDatapointApi
                                    .deletePoint(self.device.idx, self.chartPoint, self.dataSupplier.isShortLogChart, Intl.DateTimeFormat().resolvedOptions().timeZone)
                                    .then(function () {
                                        self.$route.reload();
                                    });
                            }
                        }
                    }
                }
                self.touchEndTimestamp = e.timeStamp;
                self.chart.pointer.followTouchMove = true;
            });
            self.chart.container.addEventListener('mousedown', function (e) {
                debugMouseAction('Mousedown', e);
                self.mouseDownTimestamp = e.timeStamp;
                self.wasCtrlMouseDown = e.ctrlKey;
                self.mouseDownPosition = e.clientX;
                self.isMouseDown = true;
            });
            self.chart.container.addEventListener('mouseup', function (e) {
                debugMouseAction('Mouseup', e);
                self.mouseUpTimestamp = e.timeStamp;
                self.wasCtrlMouseUp = e.ctrlKey;
                self.mouseUpPosition = e.clientX;
                self.isMouseDown = false;
                if (self.isSynchronizeYaxesRequired) {
                    synchronizeYaxes(true);
                    self.isSynchronizeYaxesRequired = false;
                }
            });
            self.chart.container.addEventListener('click', function (e) {
                const event = self.chart.pointer.normalize(e);
                const plotX = event.chartX - self.chart.plotLeft;
                const plotY = event.chartY - self.chart.plotTop;
                self.consoledebug('Click at '
                    + ' (' + e.clientX + ',' + e.clientY + ') -> (' + plotX + ',' + plotY + ')'
                    + ' ctrl:' + e.ctrlKey + ' shift:' + e.shiftKey + ' alt:' + e.altKey
                    + ' type:' + self.device.Type + ', subtype:' + self.device.SubType);
                self.chart.yAxis.forEach(function (x) {
                    self.consoledebug('yAxis => index:' + x.userOptions.index + ', title:' + x.userOptions.title.text + ', opposite:' + x.userOptions.opposite + ', left:' + x.left + ', right:' + x.right + ', offset:' + x.offset + ', labelOffset:' + x.labelOffset + ', dataMin:' + x.dataMin + ', dataMax:' + x.dataMax + ', dzZoom:' + x.dzZoom);
                });
                if (plotX < 0 || self.chart.plotWidth < plotX && self.chart.yAxis.some(function (axis) { return axis.userOptions.opposite; })) {
                    const axes = axesOrdered(self.chart.yAxis, plotX, self.chart.plotWidth);
                    const nextZoomValue = nextZoom(axes[0].dzZoom, e);
                    axes.splice(0, e.altKey ? axes.length : 1).forEach(function (axis) {
                        yAxisZoom(axis, nextZoomValue);
                    });
                    synchronizeYaxes(true);
                    // self.chart.redraw();
                }

                function axesOrdered(axes, plotX, plotWidth) {
                    const x = plotX < 0 ? -plotX : plotX - plotWidth;
                    const xSide = plotX < 0 ? -1 : 1;
                    return axes
                        .map(function (axis) {
                            const axisOffset = Math.abs(axis.offset);
                            const axisSide = axis.userOptions.opposite ? 1 : -1;
                            return {axis: axis, ordinal: (axisOffset < x ? axisOffset - x : 1000) + (axisSide === xSide ? 0 : 1000)};
                        }).sort(function (l, r) {
                            return l.ordinal - r.ordinal;
                        }).map(function (axisHolder) {
                            return axisHolder.axis;
                        });
                }

                function nextZoom(zoom, e) {
                    const c = e.ctrlKey;
                    const s = e.shiftKey;
                    const def = !c && !s;
                    const full = c && s;
                    if (zoom === undefined && (def || full)) {
                        return 'full';
                    } else if (zoom === 'full' && (def || full)) {
                        return 'default';
                    }
                    return 'default';
                }

                function yAxisZoom(yAxis, zoom) {
                    let axisMin, axisMax;
                    const t = self.device.Type;
                    const s = self.device.SubType;
                    if (['Percentage'].includes(s) || ['Temp', 'Setpoint', 'Humidity', 'Heating'].includes(t)) {
                        axisMin = 0;
                        axisMax = 100;
                    } else if (['Visibility'].includes(s)) {
                        axisMin = 0;
                        axisMax = 10;
                    } else if (['Lux'].includes(s)) {
                        axisMin = 0;
                        axisMax = 10000;
                    } else if (['Usage', 'Temp + Humidity + Baro'].includes(t)) {
                        axisMin = 0;
                        axisMax = yAxis.dataMax;
                    }
                    if (zoom === 'low') {
                        if (axisMin !== undefined) {
                            self.consoledebug('yAxis.setExtremes(axisMin [' + axisMin + '],null)');
                            yAxis.setExtremes(axisMin, null);
                        }
                        axisSetTitle(yAxis, bottom);
                        yAxis.dzZoom = 'low';
                    } else if (zoom === 'high') {
                        if (axisMax !== undefined) {
                            self.consoledebug('yAxis.setExtremes(null,axisMax [' + axisMax + '])');
                            yAxis.setExtremes(null, axisMax);
                        }
                        axisSetTitle(yAxis, top);
                        yAxis.dzZoom = 'high';
                    } else if (zoom === 'full') {
                        if (axisMin !== undefined && axisMax !== undefined) {
                            self.consoledebug('yAxis.setExtremes(axisMin [' + axisMin + '],axisMax [' + axisMax + '])');
                            yAxis.setExtremes(axisMin, axisMax);
                        }
                        axisSetTitle(yAxis, topbottom);
                        yAxis.dzZoom = 'full';
                    } else if (zoom === 'default') {
                        self.consoledebug('yAxis.setExtremes(null,null)');
                        yAxis.setExtremes(null, null);
                        axisSetTitle(yAxis, none);
                        yAxis.dzZoom = undefined;
                    }

                    function axisSetTitle(axis, newTitle) {
                        const raw = axis.userOptions.title && axis.userOptions.title.text;
                        if (!raw) {
                            return; // no title to decorate (hidden on narrow screens by the responsive rule)
                        }
                        const title = raw.replace(/^\[\u2004/, '').replace(/\u2004\]$/, '');
                        axis.setTitle({text: newTitle(axis, title)}, true);
                    }

                    function none(axis, title) {
                        return title;
                    }

                    function top(axis, title) {
                        return axis.userOptions.opposite ? '[\u2004' + title : title + '\u2004]';
                    }

                    function topbottom(axis, title) {
                        return '[\u2004' + title + '\u2004]';
                    }

                    function bottom(axis, title) {
                        return axis.userOptions.opposite ? title + '\u2004]' : '[\u2004' + title;
                    }
                }
            });

            function debugMouseAction(action, e) {
                self.consoledebug(action + (e.ctrlKey ? ' +ctrl' : '') + (e.shiftKey ? ' +shift' : '') + (e.altKey ? ' +alt' : '') + ' at (' + e.clientX + ',' + e.clientY + ') on ' + Math.round(e.timeStamp));
            }

            self.$scope.zoomed = false;
            self.$scope.activeZoom = null;

            self.$scope.shortLogHistoryMaxDays = self.$scope.$root.config.FiveMinuteHistoryDays;

            self.$scope.zoomLabel = function (label) {
                const matcher = label.match(/^(?<count>[0-9]+)(?<letter>[HdwM])$/);
                if (matcher !== null) {
                    const letter = matcher.groups.letter;
                    const duration =
                        letter === 'H' ? 'Hour' :
                            letter === 'd' ? 'Day' :
                                letter === 'w' ? 'Week' :
                                    letter === 'M' ? 'Month' : '';
                    return matcher.groups.count + $.t(duration).substring(0, 1).toLowerCase();
                }
                return $.t(label).toLowerCase();
            }

            self.$scope.zoomHours = function (hours) {
                self.$scope.activeZoom = hours + 'H';
                const xAxis = self.chart.xAxis[0];
                const right = self._missingDataWindowEnd || xAxis.dataMax;
				let cLabel = hours.toString() + ' ';
				if (hours == 1)
					cLabel = $.t('Hour');
				else
					cLabel += $.t('Hours');
                zoom(right - hours * 3600 * 1000, right, $.t('Last') + ' ' + cLabel);
            }

            self.$scope.zoomDays = function (days) {
                self.$scope.activeZoom = (days % 7 === 0) ? (days / 7) + 'w' : days + 'd';
                const xAxis = self.chart.xAxis[0];
                const right = self._missingDataWindowEnd || xAxis.dataMax;
				let cLabel = days.toString() + ' ';
				if (days == 1)
					cLabel = $.t('Day');
				else if (days == 7)
					cLabel = $.t('Week');
				else
					cLabel += $.t('Days');
                // month and year graphs hold one point a day: both ends of the window are a day shown
                const daily = self.range === 'month' || self.range === 'year';
                zoom(addDays(right, daily && days > 1 ? 1 - days : -days), right, $.t('Last') + ' ' + cLabel);

                function addDays(right, days) {
                    const leftDate = new Date(right);
                    leftDate.setDate(leftDate.getDate() + days);
                    return leftDate.getTime();
                }
            }

            self.$scope.zoomMonths = function (months) {
                self.$scope.activeZoom = months + 'M';
                const xAxis = self.chart.xAxis[0];
                const right = self._missingDataWindowEnd || xAxis.dataMax;
				let cLabel = months.toString() + ' ';
				if (months == 1)
					cLabel = $.t('Month');
				else
					cLabel += $.t('Months');
                zoom(addMonths(right, -months), right, $.t('Last') + ' ' + cLabel);

                function addMonths(right, months) {
                    const leftDate = new Date(right);
                    leftDate.setDate(leftDate.getDate() + 1);
                    leftDate.setMonth(leftDate.getMonth() + months);
                    // with one point a day both ends are a day shown, as in zoomDays
                    if (self.range !== 'month' && self.range !== 'year')
                        leftDate.setDate(leftDate.getDate() - 1);
                    return leftDate.getTime();
                }
            }
			
			self.$scope.zoomToday = function() {
				self.$scope.activeZoom = 'today';
				var dstart = new Date(chartNow());
				dstart.setHours(0,0,0,0);
				var dend = new Date(chartNow());
				dend.setHours(23,59,59,999);
				zoom(dstart.getTime(), dend.getTime(), $.t('Today'));
			}

            self.$scope.zoomreset = function () {
                self.$scope.activeZoom = null;
                const xAxis = self.chart.xAxis[0];
                zoom(xAxis.dataMin, self._missingDataWindowEnd || xAxis.dataMax, '');
            }

			self.$scope.changeCompTypeTemp = function() {
				self.ctrl.var_name = self.$scope.comptype;
				refreshChartData();
			}
			
			self.$scope.isTemp = function() {
				if (self.ctrl !== undefined) {
					if (self.ctrl.sensorType !== undefined) {
						let sensorType = self.ctrl.sensorType;
						if (sensorType == "hum") {
							return false;
						}
					}
				}
				return true;
			}

            self.$scope.groupByLabel = function (label) {
                const matcher = label.match(/^(?<letter>[yq])$/);
                if (matcher !== null) {
                    const letter = matcher.groups.letter;
                    const groupingBy =
                        letter === 'y' ? 'Year' :
                            letter === 'q' ? 'Quarter' :
                                letter === 'm' ? 'Month' : '';
                    return $.t(groupingBy).substring(0, 1).toLowerCase();
                }
                return $.t(label).toLowerCase();
            }

            if (self.ctrl && self.ctrl.groupingBy !== undefined) {
                self.$scope.groupingBy = self.ctrl.groupingBy;
            }

            self.$scope.groupBy = function (groupingBy) {
                self.ctrl.groupingBy = groupingBy;
                self.$scope.groupingBy = groupingBy;
                self.chart.update(
                    {
                        plotOptions: {
                            column: {
                                stacking: self.ctrl.groupingBy === 'year' ? 'normal' : undefined
                            }
                        }
                    }, false);
                refreshChartData();
            };

            self.$scope.priceResolution = (self.ctrl && self.ctrl.priceResolution) || 60;
            self.$scope.resolution = (self.ctrl && self.ctrl.resolution) || 60;

            self.$scope.zoomType = 'all';

            function applyZoomType(type) {
                if (type === 'today') {
                    self.$scope.zoomToday();
                } else if (type === '1d') {
                    self.$scope.zoomDays(1);
                } else {
                    self.$scope.zoomreset();
                }
            }

            function applyResolution(minutes) {
                var isSubHour = (minutes < 60);
                self.ctrl.resolution = minutes;
                self.$scope.resolution = minutes;
                self.chart.update({
                    xAxis: {
                        dateTimeLabelFormats: {
                            hour: isSubHour ? '%H:%M' : '%H:00',
                            day: isSubHour ? '%H:%M' : '%H:00'
                        },
                        tickInterval: isSubHour ? (minutes * 60 * 1000) : 3600000
                    }
                }, false);
                self.chartName = $.t('Usage') + ' / ' + (isSubHour ? minutes + ' ' + $.t('Minutes') : $.t('Hour'));
                self.$scope.chartTitle = chartTitle();
            }

            self.$scope.setResolution = function (minutes) {
                applyResolution(minutes);
                refreshChartData(function () {
                    applyZoomType(self.$scope.zoomType);
                });
            };

            self.$scope.setZoomType = function (type) {
                self.$scope.zoomType = type;
                refreshChartData(function () {
                    applyZoomType(type);
                });
            };

            self.$scope.resolutionLabel = function (minutes) {
                if (minutes >= 60) return '1' + $.t('Hour').substring(0, 1).toLowerCase();
                return minutes + $.t('Minute').substring(0, 1).toLowerCase();
            };

            self.$element.find('.chart-title-container').on('click', function (e) {
                debugMouseAction('Click on title', e);
                if (self.ctrl !== undefined && self.ctrl.toggleTitleState !== undefined) {
                    if (self.ctrl.toggleTitleState()) {
                        refreshChartData(function () {
                            self.$scope.chartTitle = chartTitle();
                            self.$scope.chartTitleToggling = chartTitleIsToggling();
                        });
                    }
                }
            });
            self.$element.find('.chartcontainer').on('refreshChartData', function (e) {
                refreshChartData();
            });
            self.$element.find('.chartcontainer').on('dblclick', function (e) {
                const event = self.chart.pointer.normalize(e);
                const plotX = event.chartX - self.chart.plotLeft;
                const plotWidth = self.chart.plotSizeX;
                const xAxis = self.chart.xAxis[0];
                const plotRange = xAxis.max - xAxis.min;
                const plotRangeNew = plotRange * .5;
                const plotRangeCut = plotRange - plotRangeNew;
                self.consoledebug('plotX:' + plotX + ', plotWidth:' + plotWidth);
                if (plotX <= 10) {
                    // keep left edge on same position
                    zoom(xAxis.min, -plotRangeCut + xAxis.max);
                } else if (0+10 < plotX && plotX < -10+plotWidth) {
                    // keep touchpoint on same position
                    const plotRangeCutLeft = plotRangeCut * (plotX/plotWidth);
                    const plotRangeCutRight = plotRangeCut * ((plotWidth-plotX)/plotWidth);
                    zoom(xAxis.min + plotRangeCutLeft, -plotRangeCutRight + xAxis.max);
                    // keep center on same position
                    // zoom(xAxis.min + plotRangeCut/2, -plotRangeCut/2 + xAxis.max);
                } else {
                    // keep right edge on same position
                    zoom(xAxis.min + plotRangeCut, xAxis.max);
                }
            });

            function intParam(parameterName, defaultValue) {
                const parameterValue = self.$location.search()[parameterName];
                if (parameterValue === undefined || !parameterValue.match(/^[0-9]+$/)) {
                    return defaultValue;
                }
                return parseInt(parameterValue);
            }
        }

        function initialZoom() {
            if (zoomValue('zoom') !== undefined) {
                zoomPreset(zoomValue('zoom'), /^(?<value>[0-9]+)d$/, self.$scope.zoomDays);
                zoomPreset(zoomValue('zoom'), /^(?<value>[0-9]+)h$/, self.$scope.zoomHours);
            }
            if (zoomValue('zoomleft') !== undefined || zoomValue('zoomright') !== undefined) {
                zoom(
                    zoomDateTimeEdge(zoomValue('zoomleft'), self.chart.xAxis[0].min),
                    zoomDateTimeEdge(zoomValue('zoomright'), self.chart.xAxis[0].max));
            }
            if (zoomValue('left-sticky') !== undefined) {
                self.isZoomLeftSticky = true;
            }
            if (zoomValue('right-sticky') !== undefined) {
                self.isZoomRightSticky = true;
            }

            function zoomDateTimeEdge(parameterValue, defaultValue=null) {
                if (parameterValue === undefined) {
                    return defaultValue;
                }
                return GetLocalDateTimeFromString(parameterValue);
            }

            function zoomPreset(zoomPresetValue, regex, zoomFunction) {
                const match = zoomPresetValue.match(regex);
                if (match) {
                    zoomFunction(parseInt(match.groups.value));
                }
            }

            function zoomValue(zoomParameter) {
                return self.$location.search()[self.range + '.' + zoomParameter];
            }
        }

        function zoom(min, max, period) {
			self.chart.xAxis[0].setExtremes(min, max);
            synchronizeYaxes();
			if (period == '') {
				self.$scope.chartTitle = chartTitle();
			} else {
                let chartName = fromInstanceOrFunction()(self.chartName);
				let title = '';
				if (chartName !== undefined) {
					title = chartName + ' ';
				}
				self.$scope.chartTitle= title + period;
			}
            self.chart.redraw();
            self.chart.tooltip.hide();
        }

        function chartTitle() {
            if (self.chartName !== undefined) {
                let chartName = fromInstanceOrFunction()(self.chartName);
                const periodInTitle = chartTitlePeriod();
                return chartName + (periodInTitle ? ' ' + periodInTitle : '');
            } else {
                return chartTitlePeriod();
            }

            function chartTitlePeriod() {
                return self.range === 'day' ? self.domoticzGlobals.Get5MinuteHistoryDaysGraphTitle()
                    : self.range === 'week' ? $.t('Last Week')
                        : self.range === 'month' ? $.t('Last Month')
                            : self.range === 'year' ? $.t('Last Year')
                                : '';
            }
        }

        function chartTitleIsToggling() {
            return typeof self.chartNameIsToggling === 'function' && self.chartNameIsToggling();
        }

        function yAxisToString(yAxis) {
            if (yAxis === undefined) {
                return 'undefined';
            }
            if (yAxis.title === undefined) {
                return 'yAxis.undefined';
            }
            if (yAxis.title.text === undefined) {
                return 'yAxis.title.undefined';
            }
            return yAxis.title.text;
        }

        function deletePointIsSupported() {
            return ['day', 'month', 'year'].includes(self.range);
        }

        function configureSpikeContextMenu() {
            if (!deletePointIsSupported()) return;

            var menu = document.createElement('div');
            menu.style.cssText = 'display:none;position:fixed;z-index:9999;background:#2a2a2a;border:1px solid #555;border-radius:4px;padding:4px 0;box-shadow:2px 6px 16px rgba(0,0,0,0.6);min-width:220px;';

            var spreadItem = document.createElement('div');
            spreadItem.setAttribute('data-spike-action', 'spread');
            spreadItem.style.cssText = 'padding:8px 16px;cursor:pointer;color:#ddd;white-space:nowrap;font-size:13px;';
            spreadItem.innerHTML = '<i class="fa fa-share-alt fa-fw" style="margin-right:8px;color:#aaa;"></i>' + $.t('Spread across previous empty days');

            var deleteItem = document.createElement('div');
            deleteItem.setAttribute('data-spike-action', 'delete');
            deleteItem.style.cssText = 'padding:8px 16px;cursor:pointer;color:#ddd;white-space:nowrap;font-size:13px;';
            deleteItem.innerHTML = '<i class="fa fa-trash fa-fw" style="margin-right:8px;color:#aaa;"></i>' + $.t('Delete this value');

            var dividerItem = document.createElement('div');
            dividerItem.style.cssText = 'margin:4px 0;border-top:1px solid #444;';

            var fixItem = document.createElement('div');
            fixItem.setAttribute('data-spike-action', 'fix');
            fixItem.style.cssText = 'padding:8px 16px;cursor:pointer;color:#ddd;white-space:nowrap;font-size:13px;';
            fixItem.innerHTML = '<i class="fa fa-wrench fa-fw" style="margin-right:8px;color:#aaa;"></i>' + $.t('Fix Counter/Price Spikes');

            [spreadItem, deleteItem, fixItem].forEach(function (item) {
                item.addEventListener('mouseenter', function () { item.style.background = '#3a3a3a'; });
                item.addEventListener('mouseleave', function () { item.style.background = ''; });
            });

            menu.appendChild(spreadItem);
            menu.appendChild(deleteItem);
            menu.appendChild(dividerItem);
            menu.appendChild(fixItem);
            document.body.appendChild(menu);

            function hideMenu() {
                menu.style.display = 'none';
                self._spikeMenuPoint = null;
            }

            function showMenu(clientX, clientY, point) {
                var hasPrevEmpty = false;
                var series = point.series;
                if (series && series.data) {
                    for (var i = Math.max(0, point.index - 14); i < point.index; i++) {
                        var p = series.data[i];
                        if (p && (p.y === 0 || p.y === null || p.y === undefined)) {
                            hasPrevEmpty = true;
                            break;
                        }
                    }
                }
                spreadItem.style.display = hasPrevEmpty ? 'block' : 'none';
                self._spikeMenuPoint = point;

                menu.style.left = clientX + 'px';
                menu.style.top = clientY + 'px';
                menu.style.display = 'block';

                setTimeout(function () {
                    var rect = menu.getBoundingClientRect();
                    if (rect.right > window.innerWidth) {
                        menu.style.left = (clientX - rect.width) + 'px';
                    }
                    if (rect.bottom > window.innerHeight) {
                        menu.style.top = (clientY - rect.height) + 'px';
                    }
                }, 0);
            }

            spreadItem.addEventListener('click', function () {
                var point = self._spikeMenuPoint;
                hideMenu();
                if (!point) return;
                self.domoticzDatapointApi.spreadPoint(
                    self.device.idx,
                    point,
                    Intl.DateTimeFormat().resolvedOptions().timeZone
                ).then(function () { self.$route.reload(); });
            });

            deleteItem.addEventListener('click', function () {
                var point = self._spikeMenuPoint;
                hideMenu();
                if (!point) return;
                self.domoticzDatapointApi.deletePoint(
                    self.device.idx,
                    point,
                    self.dataSupplier.isShortLogChart,
                    Intl.DateTimeFormat().resolvedOptions().timeZone
                ).then(function () { self.$route.reload(); });
            });

            fixItem.addEventListener('click', function () {
                hideMenu();
                bootbox.confirm($.t('Fix the Weekly Pattern by removing spike contamination?\n\nThis recalculates averages from valid data.'), function (result) {
                    if (!result) return;
                    $.ajax({ url: 'json.htm?type=command&param=fixcounterprices&idx=' + self.device.idx })
                        .then(function (data) {
                            var parts = [];
                            if (data && data.spikesFixed > 0) parts.push($.t('Fixed') + ' ' + data.spikesFixed + ' ' + $.t('counter spike(s).'));
                            if (data && data.kwhStatsFixed) parts.push($.t('Weekly pattern fixed.'));
                            if (data && data.pricesFixed > 0) parts.push($.t('Repaired') + ' ' + data.pricesFixed + ' ' + $.t('daily rows') + '.');
                            var msg = parts.length > 0 ? parts.join('\n') : $.t('No issues found.');
                            bootbox.alert(msg, function () { self.$route.reload(); });
                        });
                });
            });

            function onDocClick(e) {
                if (!menu.contains(e.target)) hideMenu();
            }
            function onKeyDown(e) {
                if (e.key === 'Escape') hideMenu();
            }
            document.addEventListener('click', onDocClick);
            document.addEventListener('keydown', onKeyDown);

            self.chart.container.addEventListener('contextmenu', function (e) {
                var hoverPoint = self.chart.hoverPoint;
                if (!hoverPoint || !hoverPoint.custom || !hoverPoint.custom.isSpike) return;
                e.preventDefault();
                e.stopPropagation();
                showMenu(e.clientX, e.clientY, hoverPoint);
            });

            self.$scope.$on('$routeChangeStart', function () {
                document.removeEventListener('click', onDocClick);
                document.removeEventListener('keydown', onKeyDown);
                if (menu.parentNode) menu.parentNode.removeChild(menu);
            });
        }
    }

    RefreshingChart.prototype = Object.create(DomoticzBase.prototype);
    RefreshingChart.prototype.constructor = RefreshingChart;

    RefreshingChart.prototype.toString = function () {
        return this.chartName + ' ' + this.range;
    };

    function stopwatch(label, f, indent='') {
        const timer = {
            label : label,
            indent: indent,
            startTime: Date.now(),
            stop: function() {
                this.endTime = Date.now();
            },
            lapsedMsecs: function () {
                if (this.endTime === undefined) {
                    return Date.now() - this.startTime;
                }
                return this.endTime - this.startTime;
            },
            log: function () {
                return this.indent
                    + fromInstanceOrFunction()(this.label)
                    + ': ' + this.lapsedMsecs() + 'msecs';
            },
            split: function (label) {
                return stopwatch(label, indent='    ');
            }
        };
        if (f !== undefined) {
            f();
            timer.stop();
        }
        return timer;
    }

    return RefreshingChart;
});
