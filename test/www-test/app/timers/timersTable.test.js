const { test } = require('node:test');
const assert = require('node:assert/strict');
const fs = require('fs');
const path = require('path');
const vm = require('vm');

test('selecting a yearly timer restores its month', () => {
    let controller, select;
    const app = {
        component(name, options) {
            if (name === 'timersTable') controller = options.controller;
        }
    };
    const file = path.resolve(__dirname, '../../../../www/app/timers/components.js');
    vm.runInNewContext(fs.readFileSync(file, 'utf8'), {
        define: (_, factory) => factory(app),
        $: { t: text => text }
    });
    const table = {
        api: () => ({ column: () => ({ visible() {} }) }),
        on(event, handler) {
            if (event === 'select.dt') select = handler;
        }
    };
    const element = { find: () => ({ dataTable: () => table }) };
    const ctrl = { timerSettings: { month: 1 } };
    controller.call(ctrl, { $apply() {} }, element, {}, {});
    ctrl.$onInit();

    for (const [Type, Month] of [[12, 12], [13, 5]]) {
        const timer = { Type, Month, MDay: 25, Time: '18:00', Date: '', Days: 1 };
        select(null, { rows: () => ({ data: () => [timer] }) });
        assert.equal(ctrl.timerSettings.month, Month);
    }
});
