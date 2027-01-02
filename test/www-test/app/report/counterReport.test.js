const { test } = require('node:test');
const assert = require('node:assert/strict');
const fs = require('fs');
const path = require('path');
const vm = require('vm');

test('a custom period shows the daily readings across the month boundary', async () => {
    let helpers, factory, controller;
    const app = {
        factory(name, fn) { factory = fn; },
        controller(name, fn) { controller = fn; },
        component() {}
    };
    for (const name of ['helpers', 'CounterReport', 'DeviceReport']) {
        const file = path.resolve(__dirname, '../../../../www/app/report', name + '.js');
        vm.runInNewContext(fs.readFileSync(file, 'utf8'), {
            define(deps, fn) {
                if (!fn) helpers = deps();
                else fn(app, helpers);
            },
            localStorage: { setItem() {} },
            $: { t: text => text }
        });
    }
    const device = { idx: 1, Name: 'Gas', Type: 'P1 Smart Meter', SubType: 'Gas', SwitchTypeVal: 1 };
    const page = {};
    controller.call(page, {}, { id: 1, year: 'custom-2025-03-15', month: '3' }, {},
        { getDeviceInfo: async () => device });
    const readings = Array.from({ length: 33 }, (_, i) => ({
        d: new Date(Date.UTC(2025, 4, 14 + i)).toISOString().slice(0, 10),
        v: '2', c: String(2 * i)
    }));
    const api = {
        async sendCommand(command, params) {
            if (command === 'getcosts') return { CostGas: 5000 };
            return { result: params.actstart === '2025-03-15' ? readings : [] };
        }
    };
    const report = factory(Promise, api);
    const data = await report.fetch(device, page.selectedYear, page.selectedMonth, page.customStartDate);
    assert.equal(data.items.length, 31);
    assert.equal(data.usage, 62);
    assert.equal(data.cost, 31);
    assert.equal(data.counter, 62);
    assert.equal(data.items[0].date, Date.UTC(2025, 4, 15));
    assert.equal(data.items[30].date, Date.UTC(2025, 5, 14));
    assert.equal(page.pageName, 'Gas, May 15 – Jun 14 2025');
    const year = await report.fetch(device, 'custom', undefined, page.customStartDate);
    assert.equal(year.items.length, 12);
    assert.equal(year.usage, 66);
    assert.equal(await report.fetch(device, 'custom', 1, page.customStartDate), null);

    // A period that starts today with a reading shows that reading, not last year's estimate.
    const now = new Date();
    const iso = year => [year, now.getMonth() + 1, now.getDate()].map(n => String(n).padStart(2, '0')).join('-');
    const today = iso(now.getFullYear());
    const firstDay = factory(Promise, {
        async sendCommand(command, params) {
            if (command === 'getcosts') return { CostGas: 5000 };
            return { result: [params.actstart === today ? { d: today, v: '2', c: '2' }
                : { d: params.actstart, v: '40', c: '40' }] };
        }
    });
    const month = await firstDay.fetch(device, 'custom', 1, today);
    assert.equal(month.items.length, 1);
    assert.equal(month.usage, 2);
    assert.equal(month.cost, 1);
});
