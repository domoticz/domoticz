#!/usr/bin/env python3
"""Verify how MQTT Auto Discovery kWh totals survive counter resets.

A device that restarts (firmware update) can report 0, count from 0 for a while,
restore its old total, or publish one bogus value. None of these may end up as a
spike in the history. The test runs a real Domoticz against mini_mqtt_broker.py
with its own database and user data, and reads the stored totals from the
database.

    python test_mqtt_kwh_counter.py <path-to-domoticz> [--slow]

--slow also waits more than five minutes between the two readings that confirm
a reset. No other Domoticz instance may be running (see test/README.md).
"""
import json
import os
import sqlite3
import subprocess
import sys
import threading
import time
from datetime import datetime, timedelta

from mini_mqtt_broker import MiniMQTTBroker
from test_calibration import (add_mqtt_autodiscover_hardware, cmd, login, repo_root,
                              start_domoticz)

PREFIX = "kwhtest"
CHECKS = 0
FAILURES = 0


def check(name, expected, observed, tol=1.0):
    global CHECKS, FAILURES
    CHECKS += 1
    ok = observed is not None and abs(observed - expected) <= tol
    FAILURES += not ok
    print("  %s  %-66s expected %12.1f  observed %s"
          % ("PASS" if ok else "FAIL", name, expected,
             "-" if observed is None else "%12.1f" % observed))


class Bench:
    def __init__(self, domo, broker):
        self.domo = domo
        self.broker = broker

    def publish(self, topic, payload, retain=False):
        self.broker.publish("%s/%s" % (PREFIX, topic), str(payload).encode(), 0, retain, None)
        time.sleep(0.4)

    def discover(self, node, name, unit, device_class, state_class):
        config = {
            "name": name,
            "unique_id": name,
            "state_topic": "%s/%s/state" % (PREFIX, name),
            "unit_of_measurement": unit,
            "device_class": device_class,
            "device": {"identifiers": [node], "name": node},
        }
        if state_class:
            config["state_class"] = state_class
        self.publish("sensor/%s/%s/config" % (node, name), json.dumps(config), retain=True)

    def send(self, name, value, retain=False):
        self.publish("%s/state" % name, value, retain)

    def stored(self, name):
        """(idx, sValue) of the device of a sensor, or (None, None)"""
        con = sqlite3.connect(self.domo.db, timeout=20)
        try:
            row = con.execute("SELECT ID, sValue FROM DeviceStatus WHERE DeviceID=?", (name,)).fetchone()
        finally:
            con.close()
        return row if row else (None, None)

    def total(self, name):
        """Stored total in Wh"""
        svalue = self.stored(name)[1]
        return float(svalue.split(";")[1]) if svalue and ";" in svalue else None

    def expect(self, what, name, wh):
        deadline = time.time() + 4
        while time.time() < deadline:
            observed = self.total(name)
            if observed is not None and abs(observed - wh) <= 1.0:
                break
            time.sleep(0.25)
        check(what, wh, self.total(name))

    def stop_domoticz(self):
        self.args = self.domo.proc.args
        self.domo.stop()

    def start_domoticz(self):
        self.domo.log = open(os.path.join(self.domo.tmp, "domoticz.log"), "a",
                             encoding="utf-8", errors="replace")
        self.domo.proc = subprocess.Popen(self.args, stdout=self.domo.log,
                                          stderr=subprocess.STDOUT, cwd=self.cwd)
        self.domo._wait_ready()
        self.domo.cookie_header = login(self.domo)
        time.sleep(5)  # connect to the broker and read the retained discovery again


def run(bench, slow):
    print("\n=== Readings of other sensors of the device are no second kWh reading ===")
    bench.discover("aircon", "energy", "kWh", "energy", "total_increasing")
    bench.discover("aircon", "power", "W", "power", "measurement")
    bench.discover("aircon", "temperature", "C", "temperature", "measurement")
    bench.send("power", 100)
    bench.send("temperature", 20)
    bench.send("energy", 1000)
    bench.expect("first reading", "energy", 1000000)
    bench.send("energy", 3)
    bench.expect("one low reading is held back", "energy", 1000000)
    for value in (101, 102, 103):
        bench.send("power", value)
        bench.send("temperature", value - 80)
    bench.expect("power and temperature messages do not confirm it", "energy", 1000000)
    bench.send("energy", 1000.1)
    bench.expect("the real value is back: no upward spike", "energy", 1000100)

    print("\n=== Firmware update: 0, counting from 0, old total restored ===")
    bench.send("energy", 0)
    bench.expect("0 is ignored", "energy", 1000100)
    bench.send("energy", 0.2)
    bench.expect("first low reading is held back", "energy", 1000100)
    if slow:
        print("        waiting 310 seconds")
        time.sleep(310)
    bench.send("energy", 0.4)
    bench.expect("second low reading confirms the reset", "energy", 1000500)
    bench.send("power", 110)
    bench.expect("a power message does not add it again", "energy", 1000500)
    bench.send("energy", 1000.2)
    bench.expect("old total restored: no upward spike", "energy", 1000500)
    bench.send("energy", 1000.7)
    bench.expect("counting goes on from there", "energy", 1001000)

    print("\n=== A glitch that lasts two readings ===")
    bench.send("energy", 5)
    bench.send("energy", 5)
    bench.expect("taken for a reset", "energy", 1006000)
    bench.send("energy", 1000.8)
    bench.expect("real value back: no upward spike", "energy", 1006000)
    bench.send("energy", 1001.8)
    bench.expect("and counting goes on", "energy", 1007000)

    print("\n=== A counter that really starts again, reporting in Wh ===")
    bench.discover("meter", "energy_wh", "Wh", "energy", "total_increasing")
    bench.discover("meter", "power_wh", "W", "power", "measurement")
    bench.send("power_wh", 10)
    bench.send("energy_wh", 50000)
    bench.send("energy_wh", 100)
    bench.send("power_wh", 11)
    bench.expect("held back", "energy_wh", 50000)
    bench.send("energy_wh", 200)
    bench.expect("confirmed", "energy_wh", 50200)
    bench.send("energy_wh", 700)
    bench.expect("counting", "energy_wh", 50700)

    print("\n=== Meter without total_increasing ===")
    bench.discover("net", "energy_total", "kWh", "energy", "total")
    bench.send("energy_total", 500)
    bench.expect("first reading", "energy_total", 500000)
    bench.send("energy_total", 0)
    bench.expect("0 is ignored", "energy_total", 500000)
    bench.send("energy_total", 499)
    bench.expect("a net meter may go down", "energy_total", 499000)
    bench.send("energy_total", 400)
    bench.expect("also by much more", "energy_total", 400000)
    bench.send("energy_total", 499)
    bench.expect("and up again", "energy_total", 499000)

    print("\n=== An air conditioner with state_class total after a firmware update ===")
    bench.discover("clima", "consumption", "kWh", "energy", "total")
    bench.send("consumption", 19.0)
    bench.expect("before the update", "consumption", 19000)
    bench.send("consumption", 0)
    bench.expect("0 is ignored", "consumption", 19000)
    bench.send("consumption", 0.1)
    bench.expect("restarted: no downward spike", "consumption", 19100)
    bench.send("consumption", 0.4)
    bench.expect("counting from 0 is added", "consumption", 19400)
    bench.send("consumption", 1.4)
    bench.expect("counting goes on", "consumption", 20400)

    print("\n=== Switched off and on again: the counter starts at 0 every time ===")
    total = 20400
    for run_number, steps in enumerate(((0.25, 0.5, 0.75), (0.25, 0.5), (0.25, 0.5, 0.75, 1.0)), 1):
        bench.send("consumption", 0)
        for value in steps:
            bench.send("consumption", value)
        # the total grows by what this run used
        total += int(steps[-1] * 1000)
        bench.expect("run %d is added to the total" % run_number, "consumption", total)

    print("\n=== Domoticz restart, with a low value retained on the broker ===")
    bench.stop_domoticz()
    bench.send("energy", 7, retain=True)
    bench.send("energy_total", 0, retain=True)
    bench.start_domoticz()
    bench.expect("the replayed low value changes nothing", "energy", 1007000)
    bench.expect("replayed 0 changes nothing", "energy_total", 499000)
    bench.send("power", 120)
    bench.expect("a power message after it changes nothing", "energy", 1007000)
    bench.send("energy_total", 0)
    bench.expect("0 right after the restart is ignored", "energy_total", 499000)
    bench.send("energy", 7.5)
    bench.expect("the first live low reading is held back", "energy", 1007000)
    bench.send("energy", 1001.9)
    bench.expect("real value back", "energy", 1007100)

    print("\n=== Domoticz restart between the two low readings ===")
    bench.send("energy", 1)
    bench.stop_domoticz()
    bench.publish("energy/state", "", retain=True)  # clear the retained value
    bench.publish("energy_total/state", "", retain=True)
    bench.start_domoticz()
    bench.send("energy", 1.5)
    bench.expect("first reading after the restart is held back", "energy", 1007100)
    bench.send("energy", 2)
    bench.expect("the next one confirms", "energy", 1009100)
    bench.stop_domoticz()
    bench.start_domoticz()
    bench.send("energy", 3)
    bench.expect("offset survives a restart", "energy", 1010100)
    with open(os.path.join(bench.domo.tmp, "domoticz.log"), encoding="utf-8", errors="replace") as fh:
        check("no 'corrupted counter data' in the log", 0, fh.read().count("corrupted counter data"), 0)

    print("\n=== Repairing a stored spike is not undone by the next reading ===")
    bench.discover("spike", "energy_spike", "kWh", "energy", "total_increasing")
    bench.send("energy_spike", 100)
    bench.send("energy_spike", 2100)
    bench.expect("upward spike stored", "energy_spike", 2100000)
    idx = bench.stored("energy_spike")[0]
    con = sqlite3.connect(bench.domo.db, timeout=20)
    for minutes, value in ((10, 100000), (5, 2100000)):
        when = (datetime.now() - timedelta(minutes=minutes)).strftime("%Y-%m-%d %H:%M:%S")
        con.execute("INSERT INTO Meter (DeviceRowID, Value, Usage, Date) VALUES (?,?,0,?)", (idx, value, when))
    con.commit()
    con.close()
    bench.discover("spike", "power_spike", "W", "power", "measurement")
    bench.send("power_spike", 10)
    busy = threading.Event()

    def keep_sending():
        # each power message stores the kWh device again with the total the driver holds
        watt = 11
        while not busy.is_set():
            bench.broker.publish("%s/power_spike/state" % PREFIX, str(watt).encode(), 0, False, None)
            watt += 1
            time.sleep(0.01)

    sender = threading.Thread(target=keep_sending, daemon=True)
    sender.start()
    reply = cmd(bench.domo, "/json.htm?type=command&param=fixkwhcounterspikes&idx=%d" % idx, timeout=60)[1]
    time.sleep(1)
    busy.set()
    sender.join()
    check("the repair restarts the hardware", 1,
          int(any("restarted" in line for line in reply.get("result", []))), 0)
    bench.expect("spike removed", "energy_spike", 100000)
    time.sleep(5)
    bench.send("energy_spike", 101)
    bench.expect("next reading continues from the repaired total", "energy_spike", 101000)

    print("\n=== A higher value retained on the broker, then a reset ===")
    bench.stop_domoticz()
    bench.send("energy_spike", 105, retain=True)
    bench.start_domoticz()
    bench.send("power_spike", 12)
    bench.expect("the higher retained value is taken over", "energy_spike", 105000)
    bench.send("energy_spike", 0.2)
    bench.expect("the total does not go back down", "energy_spike", 105000)
    bench.send("energy_spike", 0.4)
    bench.expect("reset confirmed on top of it", "energy_spike", 105400)
    bench.send("energy_spike", 105.1)
    bench.expect("old total restored: no upward spike", "energy_spike", 105400)


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    if not args or not os.path.exists(args[0]):
        print(__doc__)
        return 2
    exe = args[0]
    root = repo_root(exe)
    if not root:
        print("could not locate the Domoticz checkout from %s" % exe)
        return 2

    broker = MiniMQTTBroker("127.0.0.1", 0)
    broker.start()
    try:
        with start_domoticz(exe, root, None) as domo:
            domo.cookie_header = login(domo)
            add_mqtt_autodiscover_hardware(domo, "kWhTest", broker.port, PREFIX)
            bench = Bench(domo, broker)
            bench.cwd = root
            time.sleep(5)
            run(bench, "--slow" in sys.argv)
    finally:
        broker.stop()

    print("\n%d checks, %d failure(s)" % (CHECKS, FAILURES))
    return 1 if FAILURES else 0


if __name__ == "__main__":
    sys.exit(main())
