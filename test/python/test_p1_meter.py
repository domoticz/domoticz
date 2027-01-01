#!/usr/bin/env python3
"""Verify that a P1 smart meter shows the same energy totals as the meter itself.

Purpose
-------
A telegram can hold the energy counters in different ways:

  - The Netherlands and Belgium send one counter per tariff (1-0:1.8.1 and
    1-0:1.8.2).
  - Luxembourg sends only the total of all tariffs (1-0:1.8.0).
  - Hungary and Lithuania send the total and up to four tariff counters.
  - Austria (Sagemcom T210-D-r) sends the total and two tariff counters, in Wh and W
    instead of kWh and kW.
  - Switzerland sends the energy counters on OBIS channel 1 (1-1:1.8.1).

It also checks how the telegrams are received (several in one block, after an
oversized one), the M-Bus meters behind a heat meter, and encrypted telegrams
after a damaged frame (Austria, Luxembourg). The encrypted case is skipped when
the 'cryptography' package is not installed.

Domoticz stores two usage and two delivery counters and shows their sum. This
script plays telegrams of each kind to the "P1 Smart Meter with LAN interface"
hardware and checks the stored counters and the shown totals, for a first and
for a later reading. Taking both the total and the tariff counters counts the
second tariff twice.

Usage
-----
    python test_p1_meter.py <path-to-domoticz.exe>

It starts its own Domoticz on a free port with a throwaway database and
userdata folder, so it never touches an existing installation. Domoticz takes
a single-instance mutex, so no other instance may be running (see
test/README.md). The run takes less than a minute.
"""
import os
import socket
import sys
import threading
import time
import urllib.parse

from test_calibration import (EarlyExit, cmd, get_device, login, repo_root, start_domoticz)

try:
    from cryptography.hazmat.primitives.ciphers.aead import AESGCM
except ImportError:
    AESGCM = None

HTYPE_P1_LAN = 5
TYPE_P1_POWER = "P1 Smart Meter"
KEY = "AA" * 16

# The other lines of an E.ON Hungary meter (Sanxing SX631). It fills an empty text
# message with 1024 bytes 0xFF, the whole telegram has more than 2200 characters.
HUNGARY_FULL = [
    "0-0:1.0.0(210511102330S)", "0-0:42.0.0(AUX1030300000000)", "0-0:96.1.0(9900000000)", "0-0:96.14.0(0001)",
    "0-0:96.50.68(ON)", "0-0:17.0.0(90.000*kW)", "1-0:1.8.3(000000.000*kWh)", "1-0:1.8.4(000000.000*kWh)",
    "1-0:2.8.3(000000.000*kWh)", "1-0:2.8.4(000000.000*kWh)", "1-0:3.8.0(000002.626*kvarh)", "1-0:4.8.0(000143.011*kvarh)",
    "1-0:5.8.0(000002.247*kvarh)", "1-0:6.8.0(000000.379*kvarh)", "1-0:7.8.0(000075.324*kvarh)",
    "1-0:8.8.0(000067.687*kvarh)", "1-0:15.8.0(000755.250*kWh)", "1-0:32.7.0(237.2*V)", "1-0:52.7.0(235.5*V)",
    "1-0:72.7.0(237.1*V)", "1-0:31.7.0(008*A)", "1-0:51.7.0(008*A)", "1-0:71.7.0(008*A)", "1-0:13.7.0(0.996)",
    "1-0:33.7.0(0.996)", "1-0:53.7.0(0.995)", "1-0:73.7.0(0.997)", "1-0:14.7.0(50.00*Hz)", "1-0:5.7.0(00.000*kvar)",
    "1-0:6.7.0(00.000*kvar)", "1-0:7.7.0(00.473*kvar)", "1-0:8.7.0(00.000*kvar)",
    "0-0:98.1.0(210501000000S)" + "(000041.191*kWh)" * 6 + "(000001.034*kvarh)" * 6 + "(000315.899*kWh)" + "(03.644*kW)" * 6,
    "0-0:96.13.0(" + "\xff" * 1024 + ")",
]

# (label, header lines, [(energy lines, expected "usage1;usage2;deliv1;deliv2" in Wh), ...])
# With lines for the current power, the expected values also have "usage;delivery" in W
CASES = [
    ("Netherlands, two tariffs", ["1-3:0.2.8(50)"], [
        (["1-0:1.8.1(002130.115*kWh)", "1-0:1.8.2(000245.467*kWh)",
          "1-0:2.8.1(000100.001*kWh)", "1-0:2.8.2(000200.002*kWh)"], (2130115, 245467, 100001, 200002)),
        (["1-0:1.8.1(002130.116*kWh)", "1-0:1.8.2(000245.717*kWh)",
          "1-0:2.8.1(000100.001*kWh)", "1-0:2.8.2(000201.502*kWh)"], (2130116, 245717, 100001, 201502)),
    ]),
    ("Netherlands, high counters", ["1-3:0.2.8(50)"], [
        (["1-0:1.8.1(020183.681*kWh)", "1-0:1.8.2(034567.891*kWh)",
          "1-0:2.8.1(000000.000*kWh)", "1-0:2.8.2(000000.000*kWh)"], (20183681, 34567891, 0, 0)),
        (["1-0:1.8.1(020183.683*kWh)", "1-0:1.8.2(034567.893*kWh)",
          "1-0:2.8.1(000000.000*kWh)", "1-0:2.8.2(000000.000*kWh)"], (20183683, 34567893, 0, 0)),
    ]),
    ("Luxembourg, total only", ["1-3:0.2.8(42)"], [
        (["1-0:1.8.0(000273.764*kWh)", "1-0:2.8.0(012743.030*kWh)"], (273764, 0, 12743030, 0)),
        (["1-0:1.8.0(000274.264*kWh)", "1-0:2.8.0(012744.030*kWh)"], (274264, 0, 12744030, 0)),
    ]),
    ("Hungary, total and tariffs", ["0-0:96.14.0(0001)"], [
        (["1-0:1.8.0(000173.640*kWh)", "1-0:1.8.1(000047.719*kWh)", "1-0:1.8.2(000125.921*kWh)",
          "1-0:1.8.3(000000.000*kWh)", "1-0:1.8.4(000000.000*kWh)",
          "1-0:2.8.0(000627.177*kWh)", "1-0:2.8.1(000401.829*kWh)", "1-0:2.8.2(000225.348*kWh)",
          "1-0:2.8.3(000000.000*kWh)", "1-0:2.8.4(000000.000*kWh)"], (47719, 125921, 401829, 225348)),
        (["1-0:1.8.0(000175.140*kWh)", "1-0:1.8.1(000047.969*kWh)", "1-0:1.8.2(000127.171*kWh)",
          "1-0:1.8.3(000000.000*kWh)", "1-0:1.8.4(000000.000*kWh)",
          "1-0:2.8.0(000627.677*kWh)", "1-0:2.8.1(000402.329*kWh)", "1-0:2.8.2(000225.348*kWh)",
          "1-0:2.8.3(000000.000*kWh)", "1-0:2.8.4(000000.000*kWh)"], (47969, 127171, 402329, 225348)),
    ]),
    ("Hungary, telegram with text", HUNGARY_FULL, [
        (["1-0:1.8.0(000101.821*kWh)", "1-0:1.8.1(000040.496*kWh)", "1-0:1.8.2(000061.325*kWh)",
          "1-0:2.8.0(000653.426*kWh)", "1-0:2.8.1(000398.181*kWh)", "1-0:2.8.2(000255.245*kWh)"],
         (40496, 61325, 398181, 255245)),
        (["1-0:1.8.0(000102.321*kWh)", "1-0:1.8.1(000040.996*kWh)", "1-0:1.8.2(000061.325*kWh)",
          "1-0:2.8.0(000654.426*kWh)", "1-0:2.8.1(000399.181*kWh)", "1-0:2.8.2(000255.245*kWh)"],
         (40996, 61325, 399181, 255245)),
    ]),
    ("Lithuania, no delivery tariffs", [], [
        (["1-0:1.8.0(000721.825*kWh)", "1-0:1.8.1(000398.656*kWh)", "1-0:1.8.2(000323.169*kWh)",
          "1-0:1.8.3(000000.000*kWh)", "1-0:1.8.4(000000.000*kWh)",
          "1-0:2.8.0(000010.500*kWh)"], (398656, 323169, 10500, 0)),
        (["1-0:1.8.0(000722.325*kWh)", "1-0:1.8.1(000398.656*kWh)", "1-0:1.8.2(000323.669*kWh)",
          "1-0:1.8.3(000000.000*kWh)", "1-0:1.8.4(000000.000*kWh)",
          "1-0:2.8.0(000010.750*kWh)"], (398656, 323669, 10750, 0)),
    ]),
    ("Austria, Wh and W", ["1-3:0.2.8(50)"], [
        (["1-0:1.8.0(000201282*Wh)", "1-0:1.8.1(000134904*Wh)", "1-0:1.8.2(000066378*Wh)", "1-0:1.7.0(000000274*W)",
          "1-0:2.8.0(000320908*Wh)", "1-0:2.8.1(000317131*Wh)", "1-0:2.8.2(000003777*Wh)", "1-0:2.7.0(000000000*W)"],
         (134904, 66378, 317131, 3777, 274, 0)),
        (["1-0:1.8.0(000201283*Wh)", "1-0:1.8.1(000134905*Wh)", "1-0:1.8.2(000066378*Wh)", "1-0:1.7.0(000000000*W)",
          "1-0:2.8.0(000321158*Wh)", "1-0:2.8.1(000317381*Wh)", "1-0:2.8.2(000003777*Wh)", "1-0:2.7.0(000003996*W)"],
         (134905, 66378, 317381, 3777, 0, 3996)),
    ]),
    ("Switzerland, channel 1", ["0-0:96.1.4(50220)"], [
        (["1-1:1.8.1(000025.600*kWh)", "1-1:1.8.2(000020.655*kWh)", "1-1:2.8.1(000465.932*kWh)",
          "1-1:2.8.2(000003.609*kWh)", "1-1:1.7.0(00.000*kW)", "1-1:2.7.0(00.006*kW)"],
         (25600, 20655, 465932, 3609, 0, 6)),
        (["1-1:1.8.1(000025.700*kWh)", "1-1:1.8.2(000020.655*kWh)", "1-1:2.8.1(000465.932*kWh)",
          "1-1:2.8.2(000003.709*kWh)", "1-1:1.7.0(00.120*kW)", "1-1:2.7.0(00.000*kW)"],
         (25700, 20655, 465932, 3709, 120, 0)),
    ]),
    # Domoticz has two counters: everything that is not tariff 2 is in the first one
    ("Lithuania, four tariffs", [], [
        (["1-0:1.8.0(002000.000*kWh)", "1-0:1.8.1(000800.000*kWh)", "1-0:1.8.2(000500.000*kWh)",
          "1-0:1.8.3(000400.000*kWh)", "1-0:1.8.4(000300.000*kWh)",
          "1-0:2.8.0(000000.000*kWh)"], (1500000, 500000, 0, 0)),
        (["1-0:1.8.0(002001.000*kWh)", "1-0:1.8.1(000800.000*kWh)", "1-0:1.8.2(000500.000*kWh)",
          "1-0:1.8.3(000401.000*kWh)", "1-0:1.8.4(000300.000*kWh)",
          "1-0:2.8.0(000000.000*kWh)"], (1501000, 500000, 0, 0)),
    ]),
    ("Four tariffs, total comes last", [], [
        (["1-0:1.8.1(000800.000*kWh)", "1-0:1.8.2(000500.000*kWh)", "1-0:1.8.3(000400.000*kWh)",
          "1-0:1.8.4(000300.000*kWh)", "1-0:1.8.0(002000.000*kWh)",
          "1-0:2.8.1(000100.000*kWh)", "1-0:2.8.2(000200.000*kWh)", "1-0:2.8.3(000300.000*kWh)",
          "1-0:2.8.0(000600.000*kWh)"], (1500000, 500000, 400000, 200000)),
        (["1-0:1.8.1(000800.500*kWh)", "1-0:1.8.2(000500.000*kWh)", "1-0:1.8.3(000401.000*kWh)",
          "1-0:1.8.4(000300.000*kWh)", "1-0:1.8.0(002001.500*kWh)",
          "1-0:2.8.1(000100.000*kWh)", "1-0:2.8.2(000200.000*kWh)", "1-0:2.8.3(000301.000*kWh)",
          "1-0:2.8.0(000601.000*kWh)"], (1501500, 500000, 401000, 200000)),
    ]),
    # The total of an earlier telegram must not be used again
    ("Total missing in a later one", [], [
        (["1-0:1.8.0(001000.000*kWh)", "1-0:1.8.1(000800.000*kWh)", "1-0:1.8.2(000200.000*kWh)",
          "1-0:2.8.0(000300.000*kWh)", "1-0:2.8.1(000200.000*kWh)", "1-0:2.8.2(000100.000*kWh)"],
         (800000, 200000, 200000, 100000)),
        (["1-0:1.8.1(000801.000*kWh)", "1-0:1.8.2(000200.000*kWh)",
          "1-0:2.8.1(000201.000*kWh)", "1-0:2.8.2(000100.000*kWh)"], (801000, 200000, 201000, 100000)),
    ]),
]

CHECKS = 0
FAILURES = 0


def check(label, what, expected, observed):
    global CHECKS, FAILURES
    CHECKS += 1
    ok = expected == observed
    if not ok:
        FAILURES += 1
    print("  %-4s  %-31s %-22s expected=%s observed=%s" % ("PASS" if ok else "FAIL", label, what, expected, observed))


def crc16(data):
    crc = 0
    for byte in data:
        crc ^= byte
        for _ in range(8):
            crc = (crc >> 1) ^ 0xA001 if crc & 1 else crc >> 1
    return crc


def telegram(header, energy):
    lines = ["/TST5DOMOTICZ-TEST", ""] + header + energy
    if not any(line[3:].startswith(":1.7.0") for line in lines):
        lines += ["1-0:1.7.0(00.500*kW)", "1-0:2.7.0(00.000*kW)"]
    lines.append("!")
    data = "\r\n".join(lines).encode("latin-1")
    return data + b"%04X\r\n" % crc16(data)


class Meter:
    """A P1 LAN adapter: sends the current telegram to the connected client every second."""

    def __init__(self, data):
        self.data = data
        self.running = True
        self.server = socket.create_server(("127.0.0.1", 0))
        self.server.settimeout(1)
        self.port = self.server.getsockname()[1]
        self.thread = threading.Thread(target=self.run, daemon=True)
        self.thread.start()

    def run(self):
        while self.running:
            try:
                client, _ = self.server.accept()
            except OSError:
                continue
            with client:
                try:
                    while self.running:
                        if isinstance(self.data, list):  # one packet per item, as a serial port does
                            client.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
                            for piece in self.data:
                                client.sendall(piece)
                                time.sleep(0.005)
                        else:
                            client.sendall(self.data)
                        time.sleep(1)
                except OSError:
                    pass

    def stop(self):
        self.running = False
        self.thread.join(5)
        self.server.close()


def encrypted(plain):
    """The DLMS ciphered frame of the Austrian and Luxembourg meters."""
    title = b"SYSTEMID"
    counter = (1).to_bytes(4, "big")
    sealed = AESGCM(bytes.fromhex(KEY)).encrypt(title + counter, plain, b"\x30" + bytes(16))
    body = sealed[:-16] + sealed[-16:-4]
    return b"\xdb\x08" + title + b"\x82" + (len(body) + 5).to_bytes(2, "big") + b"\x30" + counter + body


def reception_cases():
    """(label, bytes the meter keeps sending, decryption key, {(type, subtype): expected data})"""
    energy = ["1-0:1.8.1(000100.000*kWh)", "1-0:1.8.2(000200.000*kWh)",
              "1-0:2.8.1(000003.000*kWh)", "1-0:2.8.2(000004.000*kWh)"]
    good = telegram(["1-3:0.2.8(50)"], energy)
    # a CRC error must not leave a higher tariff 2 behind, a counter never goes back
    wrong_crc = good.replace(b"000200.000", b"000290.000")
    power = {(TYPE_P1_POWER, "Energy"): "100000;200000;3000;4000;500;0"}
    heat = ["0-1:24.1.0(004)", "0-1:24.2.1(260101115500W)(240.860*GJ)"]
    oversized = telegram(["0-0:96.13.0(" + "41" * 60 + ")"] * 40, energy)

    cases = [
        ("CRC error, then a good one", wrong_crc + good, "", power),
        ("Hex version, jump of 150 kWh", telegram(["0-0:96.1.4(3231313130)"], energy[:1] + [
            "1-0:1.8.2(000050.000*kWh)"] + energy[2:]) + good, "", power),
        ("One byte at a time, '/' in text", [bytes([b]) for b in telegram(
            ["1-3:0.2.8(50)"], ["0-0:96.13.0(a/b)"] + energy)], "", power),
        ("Jump seen 12 times", [good] + [telegram(["1-3:0.2.8(50)"], [
            "1-0:1.8.1(000400.000*kWh)"] + energy[1:])] * 12, "",
         {(TYPE_P1_POWER, "Energy"): "400000;200000;3000;4000;500;0"}),
        ("Jump seen 5 times", [good] + [telegram(["1-3:0.2.8(50)"], [
            "1-0:1.8.1(000400.000*kWh)"] + energy[1:])] * 5, "", power),
        ("Capacity tariff", telegram(["0-0:96.1.4(50221)"], energy + [
            "1-0:1.4.0(02.351*kW)", "1-0:1.6.0(200509134558S)(02.589*kW)"]), "",
         {("Name", "Quarter hour demand"): "2351 Watt", ("Name", "Peak demand this month"): "2589 Watt"}),
        ("Peak without parentheses", telegram(["0-0:96.1.4(50221)"], energy + ["1-0:1.6.0 02.589*kW"]), "", power),
        ("Packet starts in a telegram", good[60:] + good[:60], "", power),
        ("Oversized, then a good one", oversized + good, "", power),
        ("End line lost, then a good one", good[:good.rindex(b"!")] + good, "", power),
        ("Truncated line after a long one", telegram(["1-3:0.2.8(50)"], [
            "0-0:96.13.0(" + "41" * 100 + ")", "1-0:1.8.1"]) + good, "", power),
        ("Heat meter, then water", telegram(["1-3:0.2.8(50)"], energy + heat + [
            "0-2:24.1.0(007)", "0-2:24.2.1(260101115500W)(00008.579*m3)"]), "",
         {("Name", "Water"): "8.579 m3", ("Name", "Heat"): "240.86 GJ"}),
        ("Heat meter, then gas", telegram(["1-3:0.2.8(50)"], energy + heat + [
            "0-2:24.1.0(003)", "0-2:24.2.1(260101115500W)(99999.999*m3)"]), "",
         {(TYPE_P1_POWER, "Gas"): "99999.999"}),
    ]
    if AESGCM is None:
        print("  SKIP  encrypted telegrams, the cryptography package is not installed")
    else:
        # a payload length below the minimum once stopped Domoticz
        damaged = b"\xdb\x08SYSTEMID\x82\x00\x05\x30\x00\x00\x00\x01" + bytes(32)
        cases.append(("Encrypted, after a damaged one", damaged + encrypted(good), KEY, power))
        long_one = telegram(["0-0:96.13.0(" + "41" * 1024 + ")"], energy)
        cases.append(("Encrypted, long text message", encrypted(long_one), KEY, power))
    return cases


def wait_for_values(domo, hw_idx, expected, timeout=12):
    """Return {(type, subtype): data} of the devices of the hardware, once it holds the expected values."""
    deadline = time.time() + timeout
    while True:
        code, data = cmd(domo, "/json.htm?type=command&param=getdevices&filter=all&used=all&displayhidden=1")
        found = {}
        for d in data.get("result") or []:
            if d.get("HardwareID") == hw_idx:
                found[(d.get("Type"), d.get("SubType"))] = d.get("Data")
                found[("Name", d.get("Name"))] = d.get("Data")
        if all(found.get(k) == v for k, v in expected.items()) or time.time() > deadline:
            return found
        time.sleep(0.5)


def add_p1_hardware(domo, name, port, key=""):
    code, data = cmd(domo, "/json.htm?type=command&param=addhardware&htype=%d&name=%s&enabled=true&port=%d"
                     "&address=127.0.0.1&username=&password=%s&extra=&datatimeout=0&Mode2=0&Mode3=1"
                     % (HTYPE_P1_LAN, urllib.parse.quote(name), port, key))
    if data.get("status") != "OK" or "idx" not in data:
        raise RuntimeError("addhardware (P1 LAN) failed: %r" % data)
    return int(data["idx"])


def find_p1_device(domo, hw_idx):
    code, data = cmd(domo, "/json.htm?type=command&param=getdevices&filter=all&used=all&displayhidden=1")
    for dev in data.get("result") or []:
        if dev.get("HardwareID") == hw_idx and dev.get("Type") == TYPE_P1_POWER and dev.get("SubType") == "Energy":
            return int(dev["idx"])
    return None


def wait_for_counters(domo, hw_idx, expected, timeout=12):
    """Return the device once it has the expected counters, or as it is after the timeout."""
    deadline = time.time() + timeout
    dev = None
    while time.time() < deadline:
        idx = find_p1_device(domo, hw_idx)
        dev = get_device(domo, idx) if idx is not None else None
        if dev and dev.get("Data", "").split(";")[:len(expected)] == [str(v) for v in expected]:
            break
        time.sleep(0.5)
    return dev or {}


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    if not args:
        print(__doc__)
        return 2
    exe = args[0]
    root = repo_root(exe) if os.path.exists(exe) else None
    if not root:
        print("domoticz executable or checkout not found: %s" % exe)
        return 2
    print("testing: %s" % os.path.abspath(exe))

    try:
        domo = start_domoticz(exe, root, None)
    except EarlyExit as e:
        print("could not start domoticz: %s" % e)
        return 2

    meters = []
    with domo:
        domo.cookie_header = login(domo)
        if not domo.cookie_header:
            print("could not create/log in as an admin user")
            return 2

        for label, header, readings in CASES:
            meter = Meter(telegram(header, readings[0][0]))
            meters.append((meter, add_p1_hardware(domo, label, meter.port)))

        for step, name in enumerate(("first reading", "later reading")):
            for (label, header, readings), (meter, hw_idx) in zip(CASES, meters):
                meter.data = telegram(header, readings[step][0])
            for (label, header, readings), (meter, hw_idx) in zip(CASES, meters):
                expected = readings[step][1]
                dev = wait_for_counters(domo, hw_idx, expected)
                usage1, usage2, deliv1, deliv2 = expected[:4]
                check(label, name + ", counters", ";".join(str(v) for v in expected),
                      ";".join(dev.get("Data", "").split(";")[:len(expected)]))
                check(label, name + ", usage", "%.3f" % ((usage1 + usage2) / 1000), dev.get("Counter"))
                check(label, name + ", delivery", "%.3f" % ((deliv1 + deliv2) / 1000), dev.get("CounterDeliv"))

        for label, data, key, expected in reception_cases():
            meter = Meter(data)
            meters.append((meter, add_p1_hardware(domo, label, meter.port, key)))
            found = wait_for_values(domo, meters[-1][1], expected)
            for device, value in expected.items():
                check(label, device[1], value, found.get(device))

        # Tariff 1 is the low tariff of a Dutch meter and the high tariff of a Belgian one. The name is
        # reported for the first P1 hardware only, so there can be just one at a time.
        for meter, hw_idx in meters:
            cmd(domo, "/json.htm?type=command&param=deletehardware&idx=%s" % hw_idx)
            meter.stop()
        meters.clear()
        tariffs = [("Tariff 1, Dutch meter", "1-3:0.2.8(50)", "1-0", "Low"),
                   ("Tariff 1, Belgian meter", "0-0:96.1.4(50221)", "1-0", "High"),
                   ("Tariff 1, Swiss meter", "0-0:96.1.4(50220)", "1-1", "Low")]
        for label, version, channel, expected_name in tariffs:
            meter = Meter(telegram([version], ["%s:1.8.1(000100.000*kWh)" % channel, "0-0:96.14.0(0001)"]))
            hw_idx = add_p1_hardware(domo, label, meter.port)
            wait_for_values(domo, hw_idx, {(TYPE_P1_POWER, "Energy"): "100000;0;0;0;500;0"})
            code, data = cmd(domo, "/json.htm?type=command&param=getcosts&idx=0")
            check(label, "name", expected_name, data.get("P1_Tariff"))
            cmd(domo, "/json.htm?type=command&param=deletehardware&idx=%s" % hw_idx)
            meter.stop()

        for meter, _ in meters:
            meter.stop()

    print("\n%d checks, %d failure(s)" % (CHECKS, FAILURES))
    return 0 if FAILURES == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
