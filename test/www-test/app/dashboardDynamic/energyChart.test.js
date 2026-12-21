const { describe, it } = require('node:test');
const assert = require('node:assert/strict');
const fs = require('fs');
const path = require('path');
const vm = require('vm');

function render(switchType, chartType, value) {
    const file = path.resolve(__dirname, '../../../../www/app/dashboardDynamic/widgets/ddEnergyChart.widget.js');
    let controller, options;
    const app = {
        directive(name, deps) {
            controller = deps[deps.length - 1]().controller.slice(-1)[0];
        }
    };
    vm.runInNewContext(fs.readFileSync(file, 'utf8'), {
        define: (_, factory) => factory(app, { register() {} }),
        document: { getElementById: () => ({}) },
        getComputedStyle: () => ({ getPropertyValue: () => '' }),
        window: { Highcharts: { chart(id, opts) { options = opts; } } }
    });
    const http = {
        get(url) {
            const query = new URL(url, 'http://localhost/').searchParams;
            const device = query.get('param') === 'getdevices';
            if (!device) {
                assert.equal(query.get('param'), 'graph');
                assert.equal(query.get('sensor'), 'counter');
                assert.equal(query.get('range'), chartType);
                assert.equal(query.get('idx'), '1');
            }
            const row = device
                ? { SwitchTypeVal: switchType, Name: 'Meter' }
                : { d: '2026-12-17 14:00', v: value };
            return { then(fn) { fn({ data: { result: [row] } }); return this; }, catch() {} };
        }
    };
    const ctrl = { widgetDef: { config: { deviceIdx: 1, chartType } } };
    controller.call(ctrl, { $on() {}, $watch() {} }, http, fn => fn(), { defer: () => ({}) });
    ctrl.$onInit();
    return options;
}

describe('Dynamic dashboard counter units', function () {
    for (const [type, range, raw, expected, unit] of [
        [4, 'day', '800.000', 800, 'Wh'],
        [0, 'day', '250.000', 250, 'Wh'],
        [4, 'month', '4.100', 4.1, 'kWh'],
        [0, 'week', '5.125', 5.125, 'kWh'],
        [4, 'year', '120.500', 120.5, 'kWh'],
        [2, 'day', '0.125', 125, 'L']
    ]) {
        it('displays ' + expected + ' ' + unit + ' for ' + range, function () {
            const chart = render(type, range, raw);
            assert.strictEqual(chart.series[0].data[0][1], expected);
            assert.strictEqual(chart.yAxis.title.text, unit);
            assert.strictEqual(chart.tooltip.valueSuffix, ' ' + unit);
        });
    }
});
