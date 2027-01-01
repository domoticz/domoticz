const { test } = require('node:test');
const assert = require('node:assert/strict');
const fs = require('fs');
const path = require('path');
const vm = require('vm');

async function render(chartType, windsign, windscale, speed) {
    const widget = chartType === 'custom' ? 'ddCustomChart' : 'ddWindChart';
    const file = path.resolve(__dirname, '../../../../www/app/dashboardDynamic/widgets', widget + '.widget.js');
    let controller, options;
    const app = {
        directive(name, deps) {
            controller = deps.at(-1)().controller.at(-1);
        }
    };
    vm.runInNewContext(fs.readFileSync(file, 'utf8'), {
        define: (_, factory) => factory(app, { register() {} }),
        $: { myglobals: { windsign, windscale } },
        document: { getElementById: () => ({}) },
        getComputedStyle: () => ({ getPropertyValue: () => '' }),
        window: { Highcharts: { chart(id, opts) { options = opts; } } }
    });
    const http = {
        async get(url) {
            const row = url.includes('getdevices')
                ? { Type: 'Wind', Name: 'Wind' }
                : { d: '2026-12-17 14:00', sp: speed, gu: speed };
            return { data: { result: [row] } };
        }
    };
    const ctrl = { widgetDef: { config: { deviceIdx: 1, device1: 1, chartType } } };
    controller.call(ctrl, { $on() {}, $watch() {} }, http, fn => fn(),
        { defer: () => ({}), all: list => Promise.all(list) });
    ctrl.$onInit();
    await new Promise(resolve => setImmediate(resolve));
    return options;
}

for (const [unit, scale, value] of [['km/h', 3.6, 18], ['mph', 2.236936, 11.2], ['kn', 1.943844, 9.7], ['bf', 10, 3], ['m/s', 1, 5]]) {
    test('wind tooltip in ' + unit, async () => {
        const chart = await render('shortlog', unit, scale, value);
        const y = chart.series[0].data[0][1];
        const series = { name: 'Speed', chart: { time: { dateFormat: () => '' } } };
        const text = chart.tooltip.formatter.call({ points: [{ series, y }] });
        assert.ok(text.includes(value.toFixed(1) + ' ' + unit + '</b> (Bft 3'), text);
        assert.equal(chart.yAxis.title.text, unit);
    });
}

test('custom chart uses the configured wind unit', async () => {
    const chart = await render('custom', 'km/h', 3.6, 18);
    assert.equal(chart.yAxis[0].title.text, 'km/h');
});

test('frequency and monthly charts use the wind unit', async () => {
    const frequency = await render('frequency', 'km/h', 3.6, 18);
    assert.equal(frequency.xAxis.title.text, 'Wind Speed (km/h)');
    const month = await render('month', 'km/h', 3.6, 18);
    assert.equal(month.yAxis.title.text, 'km/h');
    assert.equal(month.tooltip.valueSuffix, ' km/h');
});
