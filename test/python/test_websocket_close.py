#!/usr/bin/env python3
"""Verify how the server closes (and keeps open) its live WebSocket (/json).

A rejected client must receive the close status code and the connection must be
gone afterwards, while a well-behaved client must not notice anything:

  1008  refused Origin on a cookie login (only checked when 'Allowed CORS
        origins' has entries), or a message that is not JSON
  1009  oversize plugin_command (after the error ack)
  4401  the login session ended (logout, or the user was changed, disabled or
        deleted)
  1001  the server is stopping

Saving users must leave the other logins connected, and their sessions must
keep being renewed. A trusted network client holding a stale session cookie
must stay connected, and so must a plugin_command within the 64 KiB limit as it is sent.

It also checks the optional -wspongtimeout switch (drops a client that does not
answer pings; off by default) and that many upgrades reset right after the
request leave the server healthy, with every handler stopped and destroyed.

Everything is done with raw sockets, no third party packages are needed.

Usage
-----
    python test_websocket_close.py <path-to-domoticz.exe>

It starts its own Domoticz on a free port below 49151 with a throwaway database
and userdata folder, so it never touches an existing installation. Only one
Domoticz can run at a time on Windows. The run takes about two minutes, most of
it waiting for the 20 second server ping.

When an instance fails to start or one of its checks fails, its temporary folder
is kept and the end of its logs is printed. Otherwise the folder is removed.
"""
import base64
import collections
import json
import os
import random
import select
import shutil
import signal
import socket
import sqlite3
import struct
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.parse
import urllib.request

USER_B64 = "YWRtaW4="                                  # base64("admin")
PASSWORD_MD5 = "59515f6b193071e263f14bfa94bef645"      # md5("domoticz")

PONG_TIMEOUT = 5          # seconds, passed to -wspongtimeout
PING_INTERVAL = 20        # the server pings after this much silence
DEFAULT_KEEP_TIME = 35    # a silent client must outlive ping + PONG_TIMEOUT by a margin
RESET_COUNT = 200
LOG_TAIL_LINES = 30

OP_TEXT = 0x1
OP_CLOSE = 0x8
OP_PING = 0x9
OP_PONG = 0xA

CHECKS = 0
FAILURES = 0


def report(name, passed, detail=""):
    global CHECKS, FAILURES
    CHECKS += 1
    if not passed:
        FAILURES += 1
    print("  [%s] %s%s" % ("PASS" if passed else "FAIL", name, " -- " + detail if detail else ""), flush=True)


# ---------------------------------------------------------------------------
# Domoticz instance
# ---------------------------------------------------------------------------
def free_port():
    """A free port Domoticz accepts: it rejects -www values above 49151."""
    for _ in range(200):
        port = random.randint(20000, 40000)
        try:
            # also on the wildcard address: Windows allows a specific address to
            # be bound while another process listens on every address
            for address in ("0.0.0.0", "127.0.0.1"):
                with socket.socket() as s:
                    if os.name == "nt":
                        s.setsockopt(socket.SOL_SOCKET, socket.SO_EXCLUSIVEADDRUSE, 1)
                    s.bind((address, port))
        except OSError:
            continue
        return port
    raise RuntimeError("no free port found")


class WebServerNotStarted(RuntimeError):
    """The instance cannot be reached on its port; another port may work."""


START_ATTEMPTS = 3
START_TIMEOUT = 90        # seconds


class Domoticz:
    """One running instance. As a context manager it is stopped on exit, and its
    temporary folder is kept when the block raised or a check in it failed."""

    def __init__(self, exe, extra_args=()):
        self.failures_before = FAILURES
        for attempt in range(1, START_ATTEMPTS + 1):
            try:
                self._start(exe, extra_args)
                break
            except WebServerNotStarted as error:
                print("  start attempt %d failed: %s" % (attempt, error), flush=True)
                self.cleanup(keep=attempt == START_ATTEMPTS)
                if attempt == START_ATTEMPTS:
                    raise
                time.sleep(5)  # the single instance lock of the killed process
        try:
            self.http("type=command&param=setupwizardcreateadmin",
                      data={"username": "admin", "password": PASSWORD_MD5})
        except BaseException:
            self.cleanup(keep=True)
            raise

    def __enter__(self):
        return self

    def __exit__(self, exc_type, exc_value, traceback):
        self.cleanup(keep=exc_type is not None or FAILURES > self.failures_before)

    def _start(self, exe, extra_args):
        self.port = free_port()
        self.base = "http://127.0.0.1:%d" % self.port
        self.tmp = tempfile.mkdtemp(prefix="dz_wsclose_") + os.sep
        self.logfile = os.path.join(self.tmp, "domoticz.log")
        root = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
        args = [os.path.abspath(exe),
                "-www", str(self.port), "-wwwbind", "127.0.0.1", "-sslwww", "0",
                "-dbase", os.path.join(self.tmp, "domoticz.db"), "-userdata", self.tmp,
                "-wwwroot", os.path.join(root, "www"), "-nobrowser", "-noupdates",
                # the handler life cycle messages are checked in this file
                "-log", self.logfile, "-loglevel", "all", "-debuglevel", "webserver"]
        args += list(extra_args)
        self.proc = None
        self.console = open(os.path.join(self.tmp, "console.log"), "w")
        flags = subprocess.CREATE_NEW_PROCESS_GROUP if os.name == "nt" else 0
        try:
            self.proc = subprocess.Popen(args, cwd=root, stdout=self.console, stderr=subprocess.STDOUT,
                                         creationflags=flags)
            self._wait_ready()
        except WebServerNotStarted:
            raise
        except BaseException:
            self.cleanup(keep=True)
            raise

    def _wait_ready(self):
        """Wait until this instance, and nothing else on the port, answers.

        A port it cannot bind is not fatal to Domoticz: it tries other addresses,
        and when those fail too it waits in a message box on Windows."""
        end = time.monotonic() + START_TIMEOUT
        started = "WebServer(HTTP) started on address: 127.0.0.1 with port %d" % self.port
        while time.monotonic() < end:
            if self.proc.poll() is not None:
                raise RuntimeError("Domoticz exited with %s (is another instance running?), see %s"
                                   % (self.proc.returncode, self.tmp))
            log = self.read_log() if os.path.exists(self.logfile) else ""
            if "WebServer(HTTP) startup failed" in log:
                raise WebServerNotStarted("port %d cannot be bound" % self.port)
            if started in log:
                try:
                    urllib.request.urlopen(self.base + "/json.htm?type=command&param=getversion", timeout=2).close()
                    return
                except urllib.error.HTTPError:
                    return
                except OSError:
                    pass
            time.sleep(0.5)
        raise WebServerNotStarted("not ready on port %d after %d s" % (self.port, START_TIMEOUT))

    def http(self, query, data=None, cookie=None):
        """Return (headers, body) of a json.htm request."""
        body = urllib.parse.urlencode(data).encode() if data is not None else None
        req = urllib.request.Request(self.base + "/json.htm?" + query, data=body)
        if cookie:
            req.add_header("Cookie", cookie)
        with urllib.request.urlopen(req, timeout=30) as r:
            return r.headers, r.read()

    def login(self, username=None):
        """Return the session cookie of a fresh login, of the admin by default.
        Every user of this test has the same password."""
        name = base64.b64encode(username.encode()).decode() if username else USER_B64
        headers, _ = self.http("type=command&param=logincheck",
                               data={"username": name, "password": PASSWORD_MD5})
        for value in headers.get_all("Set-Cookie") or []:
            if value.startswith("DMZSID="):
                return value.split(";")[0]
        raise RuntimeError("login returned no session cookie")

    def request_stop(self):
        """Ask for a graceful shutdown; a killed process sends no close frames."""
        if os.name != "nt":
            self.proc.send_signal(signal.SIGTERM)
            return True
        import ctypes
        from ctypes import wintypes
        user32 = ctypes.windll.user32
        windows = []

        @ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
        def on_window(hwnd, _):
            pid = wintypes.DWORD()
            user32.GetWindowThreadProcessId(hwnd, ctypes.byref(pid))
            name = ctypes.create_unicode_buffer(64)
            user32.GetClassNameW(hwnd, name, 64)
            if pid.value == self.proc.pid and name.value == "DomoticzWindow":
                windows.append(hwnd)
            return True

        user32.EnumWindows(on_window, 0)
        for hwnd in windows:
            user32.PostMessageW(hwnd, 0x0010, 0, 0)  # WM_CLOSE
        return bool(windows)

    def read_log(self):
        with open(self.logfile, encoding="utf-8", errors="replace") as f:
            return f.read()

    def cleanup(self, keep=False):
        """Stop the process, then remove the temporary folder unless it is kept."""
        if self.proc is not None and self.proc.poll() is None:
            if self.request_stop():
                try:
                    self.proc.wait(60)
                except subprocess.TimeoutExpired:
                    pass
            if self.proc.poll() is None:
                self.proc.kill()
                self.proc.wait(30)
        self.console.close()
        if keep:
            self._print_logs()
        else:
            shutil.rmtree(self.tmp, ignore_errors=True)

    def _print_logs(self):
        print()
        print("Temporary folder kept: %s" % self.tmp)
        for name in ("domoticz.log", "console.log"):
            print("--- last %d lines of %s ---" % (LOG_TAIL_LINES, name))
            try:
                with open(os.path.join(self.tmp, name), encoding="utf-8", errors="replace") as f:
                    for line in collections.deque(f, LOG_TAIL_LINES):
                        # any console encoding must be able to print it
                        print(line.rstrip().encode("ascii", "backslashreplace").decode("ascii"))
            except OSError as error:
                print("not readable: %s" % error)
        print("--- end of logs ---", flush=True)


# ---------------------------------------------------------------------------
# Raw WebSocket client
# ---------------------------------------------------------------------------
def upgrade_request(host, origin, cookie):
    request = ("GET /json HTTP/1.1\r\nHost: %s\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
               "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n"
               "Sec-WebSocket-Protocol: domoticz\r\nOrigin: %s\r\n" % (host, origin))
    if cookie:
        request += "Cookie: %s\r\n" % cookie
    return (request + "\r\n").encode()


class WebSocket:
    """Client side of one connection. It never answers a close frame, so a
    closed connection proves the server drops the client on its own."""

    def __init__(self, port, cookie, origin=None, host=None):
        host = host or "127.0.0.1:%d" % port
        origin = origin or "http://" + host
        self.sock = socket.create_connection(("127.0.0.1", port), timeout=10)
        self.sock.sendall(upgrade_request(host, origin, cookie))
        self.buffer = b""
        self.texts = []
        self.close_code = None
        self.eof = False
        while b"\r\n\r\n" not in self.buffer:
            if not self._read():
                break
        head, _, self.buffer = self.buffer.partition(b"\r\n\r\n")
        self.status = head.split(b"\r\n")[0].decode(errors="replace")
        self._parse()

    @property
    def upgraded(self):
        return self.status.startswith("HTTP/1.1 101")

    @property
    def is_open(self):
        return self.upgraded and not self.eof and self.close_code is None

    def state(self):
        return "'%s' close=%s eof=%s" % (self.status, self.close_code, self.eof)

    def send(self, payload, opcode=OP_TEXT):
        if isinstance(payload, str):
            payload = payload.encode()
        length = len(payload)
        if length < 126:
            header = struct.pack("!BB", 0x80 | opcode, 0x80 | length)
        elif length < 65536:
            header = struct.pack("!BBH", 0x80 | opcode, 0x80 | 126, length)
        else:
            header = struct.pack("!BBQ", 0x80 | opcode, 0x80 | 127, length)
        mask = b"\x01\x02\x03\x04"
        masked = bytes(b ^ mask[i % 4] for i, b in enumerate(payload))
        self.sock.sendall(header + mask + masked)

    def _read(self):
        try:
            chunk = self.sock.recv(65536)
        except socket.timeout:
            return False
        except OSError:
            chunk = b""
        if not chunk:
            self.eof = True
            return False
        self.buffer += chunk
        return True

    def _parse(self, answer_ping=False):
        while len(self.buffer) >= 2:
            opcode = self.buffer[0] & 0x0F
            length = self.buffer[1] & 0x7F
            offset = 2
            if length == 126:
                offset = 4
                if len(self.buffer) < offset:
                    return
                length = struct.unpack("!H", self.buffer[2:4])[0]
            elif length == 127:
                offset = 10
                if len(self.buffer) < offset:
                    return
                length = struct.unpack("!Q", self.buffer[2:10])[0]
            if len(self.buffer) < offset + length:
                return
            payload = self.buffer[offset:offset + length]
            self.buffer = self.buffer[offset + length:]
            if opcode == OP_TEXT:
                # a data frame after the close frame is not delivered to a client
                if self.close_code is None:
                    self.texts.append(payload.decode(errors="replace"))
            elif opcode == OP_CLOSE:
                self.close_code = struct.unpack("!H", payload[:2])[0] if len(payload) >= 2 else 1005
            elif opcode == OP_PING and answer_ping:
                self.send(payload, OP_PONG)

    def pump(self, timeout, answer_ping=False):
        """Process whatever arrives within the timeout (one read at most)."""
        if self.eof:
            time.sleep(timeout)
            return
        if select.select([self.sock], [], [], timeout)[0]:
            self._read()
            self._parse(answer_ping)

    def wait_until(self, condition, timeout):
        end = time.monotonic() + timeout
        while not condition() and not self.eof and time.monotonic() < end:
            self.pump(0.2)
        return condition()

    def wait_close_code(self, timeout=5):
        self.wait_until(lambda: self.close_code is not None, timeout)
        return self.close_code

    def wait_gone(self, timeout=12):
        self.wait_until(lambda: self.eof, timeout)
        return self.eof

    def stays_open(self, seconds=1.5):
        self.wait_until(lambda: not self.is_open, seconds)
        return self.is_open

    def request_version(self, timeout=10):
        """True when a normal request over the socket is answered."""
        request_id = random.randint(1, 1000000)
        self.send(json.dumps({"event": "request", "requestid": request_id,
                              "query": "type=command&param=getversion"}))

        def answered():
            for text in self.texts:
                msg = json.loads(text)
                if msg.get("event") == "response" and msg.get("requestid") == request_id:
                    return json.loads(msg["data"]).get("status") == "OK"
            return False

        return self.wait_until(answered, timeout)

    def close(self):
        self.sock.close()


def check_rejected(name, ws, code):
    """The client gets the close code, and the server then closes the TCP
    connection while the client side is still open."""
    got = ws.wait_close_code()
    report("%s: close %d" % (name, code), got == code, ws.state())
    report("%s: server closes TCP, client still open" % name, ws.wait_gone(), ws.state())
    ws.close()


def check_accepted(name, ws):
    report("%s: stays open and answers" % name, ws.stays_open() and ws.request_version(), ws.state())
    ws.close()


# ---------------------------------------------------------------------------
# Origin policy for cookie logins
# ---------------------------------------------------------------------------
def store_settings(dz, cookie, **settings):
    # the same request the settings page sends; applies without a restart
    dz.http("type=command&param=storesettings", cookie=cookie, data=settings)


def check_origin_empty_list(dz, cookie):
    check_accepted("empty list: foreign origin", WebSocket(dz.port, cookie, origin="http://evil.example"))
    check_accepted("empty list: same host, other port",
                   WebSocket(dz.port, cookie, origin="http://127.0.0.1:%d" % (dz.port + 1)))
    store_settings(dz, cookie, WebCORSAllowTrustedNetworks="on")
    check_accepted("empty list with the trusted network CORS option: foreign origin",
                   WebSocket(dz.port, cookie, origin="http://evil.example"))
    store_settings(dz, cookie)


def check_origin_allowed_list(dz, cookie):
    origin = "https://proxy.example.org"
    store_settings(dz, cookie, WebAllowedCORSOrigins=origin + ";http://other.example.org")
    check_accepted("filled list: listed origin", WebSocket(dz.port, cookie, origin=origin))
    check_accepted("filled list: same origin, IPv4", WebSocket(dz.port, cookie))
    ipv6 = "[::1]:%d" % dz.port
    check_accepted("filled list: same origin, IPv6 literal",
                   WebSocket(dz.port, cookie, origin="http://" + ipv6, host=ipv6))
    # a reverse proxy that ends TLS and keeps the Host header
    check_accepted("filled list: proxy keeping Host, https origin",
                   WebSocket(dz.port, cookie, origin="https://domoticz.example.com",
                             host="domoticz.example.com"))
    check_rejected("filled list: foreign origin",
                   WebSocket(dz.port, cookie, origin="http://evil.example"), 1008)
    check_rejected("filled list: same host, other port",
                   WebSocket(dz.port, cookie, origin="http://127.0.0.1:%d" % (dz.port + 1)), 1008)


def check_trusted_network_stale_cookie(dz):
    """A browser on a trusted network that still sends the cookie of a session
    the server no longer has."""
    stale = dz.login()
    dz.http("type=command&param=dologout", cookie=stale)
    admin = dz.login()
    store_settings(dz, admin, WebLocalNetworks="127.0.0.1")
    ws = WebSocket(dz.port, stale)
    report("trusted network, stale cookie: stays open", ws.stays_open(4), ws.state())
    report("trusted network, stale cookie: request answered", ws.request_version(), ws.state())
    report("trusted network, stale cookie: still open afterwards", ws.stays_open(), ws.state())
    ws.close()
    store_settings(dz, admin)


# ---------------------------------------------------------------------------
# Other close reasons
# ---------------------------------------------------------------------------
def check_protocol_errors(dz, cookie):
    ws = WebSocket(dz.port, cookie)
    ws.send("this is not json")
    check_rejected("non-JSON message", ws, 1008)

    ws = WebSocket(dz.port, cookie)
    ws.send(json.dumps({"event": "plugin_command", "plugin": "x", "data": "A" * 70000}))
    ws.wait_close_code()
    # texts only holds frames that preceded the close frame
    report("oversize plugin_command: error ack before the close",
           any("Payload too large" in t for t in ws.texts), ws.state())
    check_rejected("oversize plugin_command", ws, 1009)


def plugin_command(data):
    """The frame the web UI sends: compact JSON, UTF-8."""
    return json.dumps({"event": "plugin_command", "plugin": "x", "data": data}, separators=(",", ":"))


def check_plugin_command_size(dz, cookie):
    # About 50 kB as sent, over 64 KiB once written out indented.
    # About 40 kB as sent, about 200 kB when the server writes the numbers out again.
    for name, data in (("array", [1] * 25000), ("fractions", [0.1] * 10000)):
        ws = WebSocket(dz.port, cookie)
        ws.send(plugin_command(data))
        ws.wait_until(lambda: any("plugin_command_ack" in t for t in ws.texts), 10)
        report("plugin_command within the limit (%s): accepted" % name,
               any("plugin_command_ack" in t and "Payload too large" not in t for t in ws.texts), ws.state())
        check_accepted("plugin_command within the limit (%s)" % name, ws)

    ws = WebSocket(dz.port, cookie)
    ws.send(plugin_command([1] * 40000))
    check_rejected("oversize plugin_command, non-string data", ws, 1009)


def check_logout(dz):
    cookie = dz.login()
    other = WebSocket(dz.port, dz.login())
    ws = WebSocket(dz.port, cookie)
    report("before logout: connection works", ws.request_version(), ws.state())
    dz.http("type=command&param=dologout", cookie=cookie)
    check_rejected("logout", ws, 4401)
    report("logout leaves another session connected", other.is_open and other.request_version(), other.state())
    other.close()


def save_user(dz, cookie, command, username, idx=None, password=PASSWORD_MD5, rights=0, enabled="true"):
    """The request of the users page: adduser, updateuser or deleteuser."""
    data = {"username": username, "password": password, "rights": rights, "enabled": enabled,
            "RemoteSharing": "false", "TabsEnabled": 31}
    if idx:
        data["idx"] = idx
    if command == "deleteuser":
        data = {"idx": idx}  # a user name would be refused as a duplicate
    _, body = dz.http("type=command&param=" + command, cookie=cookie, data=data)
    answer = json.loads(body)
    if answer.get("status") != "OK":
        raise RuntimeError("%s failed: %s" % (command, answer))


def user_idx(dz, cookie, username):
    _, body = dz.http("type=command&param=getusers", cookie=cookie)
    return next(u["idx"] for u in json.loads(body)["result"] if u["Username"] == username)


def check_user_save_keeps_sessions(dz):
    """Saving a user reloads the user list, which empties the server's in-memory
    sessions. The logins stay valid, so their connections must stay."""
    admin = dz.login()
    cookie = dz.login()
    ws = WebSocket(dz.port, cookie)
    report("before saving users: connection works", ws.request_version(), ws.state())
    save_user(dz, admin, "adduser", "saved1")
    save_user(dz, admin, "adduser", "saved2")
    report("after saving users: stays open", ws.stays_open(4), ws.state())
    report("after saving users: request answered", ws.request_version(), ws.state())
    # again, now that the connection has found its session in the store
    save_user(dz, admin, "deleteuser", "saved1", user_idx(dz, admin, "saved1"))
    save_user(dz, admin, "deleteuser", "saved2", user_idx(dz, admin, "saved2"))
    report("after removing other users: stays open and answers",
           ws.stays_open(4) and ws.request_version(), ws.state())
    # no HTTP request of this session since the reload: it is still not in memory
    dz.http("type=command&param=dologout", cookie=cookie)
    check_rejected("logout after saving users", ws, 4401)


def check_user_changes_close(dz):
    admin = dz.login()
    bystander = WebSocket(dz.port, dz.login())
    changes = (
        ("password change", "updateuser", {"password": "0" * 32}),
        ("user disabled", "updateuser", {"enabled": "false"}),
        ("user deleted", "deleteuser", {}),
    )
    for number, (name, command, values) in enumerate(changes):
        username = "changed%d" % number
        save_user(dz, admin, "adduser", username)
        ws = WebSocket(dz.port, dz.login(username))
        report("before %s: connection works" % name, ws.request_version(), ws.state())
        save_user(dz, admin, command, username, user_idx(dz, admin, username), **values)
        ws.wait_close_code(35)
        check_rejected(name, ws, 4401)

    # the own session survives such a change in the store, with the old rights
    save_user(dz, admin, "adduser", "demoted", rights=2)
    own = dz.login("demoted")
    ws = WebSocket(dz.port, own)
    report("before own rights change: connection works", ws.request_version(), ws.state())
    save_user(dz, own, "updateuser", "demoted", user_idx(dz, admin, "demoted"), rights=0)
    ws.wait_close_code(35)
    check_rejected("own rights changed", ws, 4401)

    report("user changes leave another user connected",
           bystander.is_open and bystander.request_version(), bystander.state())
    bystander.close()


SQL_TIME = "%Y-%m-%d %H:%M:%S"


def database(dz, sql, parameters=()):
    """Run one statement on the database of the instance, return its rows."""
    db = sqlite3.connect(os.path.join(dz.tmp, "domoticz.db"), timeout=30)
    try:
        with db:
            return db.execute(sql, parameters).fetchall()
    finally:
        db.close()


def set_stored_expiry(dz, cookie, seconds):
    expires = time.strftime(SQL_TIME, time.localtime(time.time() + seconds))
    session_id = cookie.partition("=")[2].partition("_")[0]
    database(dz, "UPDATE UserSessions SET ExpirationDate = ? WHERE SessionID = ?", (expires, session_id))


def stored_seconds_left(dz, cookie):
    session_id = cookie.partition("=")[2].partition("_")[0]
    rows = database(dz, "SELECT ExpirationDate FROM UserSessions WHERE SessionID = ?", (session_id,))
    return time.mktime(time.strptime(rows[0][0], SQL_TIME)) - time.time() if rows else None


def check_renewal_after_user_save(dz):
    """A session that a user save removed from memory is renewed in the store
    while its connection is open, as the library does for one in memory."""
    admin = dz.login()
    cookie = dz.login()
    ws = WebSocket(dz.port, cookie)
    report("before renewal: connection works", ws.request_version(), ws.state())
    save_user(dz, admin, "adduser", "renewal")

    set_stored_expiry(dz, cookie, 100)
    ws.stays_open(4)
    left = stored_seconds_left(dz, cookie)
    report("nearly expired session: renewed", left is not None and 500 < left <= 600, "%s s left" % left)
    report("nearly expired session: stays open and answers", ws.is_open and ws.request_version(), ws.state())

    set_stored_expiry(dz, cookie, 3000)
    ws.stays_open(4)
    left = stored_seconds_left(dz, cookie)
    report("long expiry: not shortened", left is not None and 2900 < left <= 3000, "%s s left" % left)

    set_stored_expiry(dz, cookie, -100)
    check_rejected("expired stored session", ws, 4401)
    left = stored_seconds_left(dz, cookie)
    report("expired stored session: not revived", left is None or left < 0, "%s s left" % left)


def check_raised_rights_keep_open(dz):
    """A connection with fewer rights than the database has, as the web server
    that did not handle a rights change opens them."""
    admin = dz.login()
    save_user(dz, admin, "adduser", "raised")
    ws = WebSocket(dz.port, dz.login("raised"))
    report("before rights raise: connection works", ws.request_version(), ws.state())
    # changed behind the server's back: the users page would end the session
    database(dz, "UPDATE Users SET Rights = 1 WHERE ID = ?", (user_idx(dz, admin, "raised"),))
    save_user(dz, admin, "adduser", "reload")
    report("rights raised: stays open and answers", ws.stays_open(4) and ws.request_version(), ws.state())
    ws.close()


def check_reset_during_upgrade(dz, cookie):
    created_before = dz.read_log().count("WebSocket: handler created")
    host = "127.0.0.1:%d" % dz.port
    for i in range(RESET_COUNT):
        origin = "http://" + host if i % 4 else "http://evil.example"
        sock = socket.create_connection(("127.0.0.1", dz.port), timeout=10)
        sock.sendall(upgrade_request(host, origin, cookie))
        # vary how far the server gets before the reset arrives
        time.sleep((i % 10) * 0.001)
        sock.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack("ii" if os.name != "nt" else "HH", 1, 0))
        sock.close()

    ws = WebSocket(dz.port, cookie)
    report("after %d resets: server still serves a WebSocket" % RESET_COUNT, ws.request_version(), ws.state())
    ws.close()

    # Every connection is closed now. A handler refused or reset before it was
    # started never logs started or stopped, so creation is matched to destruction.
    end = time.monotonic() + 20
    while True:
        log = dz.read_log()
        started = log.count("WebSocket: handler started")
        stopped = log.count("WebSocket: handler stopped")
        created = log.count("WebSocket: handler created")
        destroyed = log.count("WebSocket: handler destroyed")
        if (started == stopped and created == destroyed) or time.monotonic() > end:
            break
        time.sleep(1)
    report("after resets: handlers were actually created", created - created_before > 10,
           "created=%d" % (created - created_before))
    report("after resets: every created handler was destroyed", created == destroyed,
           "created=%d destroyed=%d" % (created, destroyed))
    report("after resets: every started handler was stopped", started == stopped,
           "started=%d stopped=%d" % (started, stopped))
    report("after resets: process still running", dz.proc.poll() is None, "rc=%s" % dz.proc.returncode)


def check_graceful_stop(dz):
    cookie = dz.login()
    clients = [WebSocket(dz.port, cookie) for _ in range(3)]
    report("before stop: clients connected", all(c.request_version() for c in clients))
    report("graceful stop requested", dz.request_stop())
    codes = [c.wait_close_code(30) for c in clients]
    report("server stop: close 1001 to every client", codes == [1001] * len(clients), "codes=%s" % codes)
    report("server stop: connections gone", all(c.wait_gone() for c in clients))
    for c in clients:
        c.close()
    try:
        dz.proc.wait(60)
    except subprocess.TimeoutExpired:
        pass
    report("server stop: process exited cleanly", dz.proc.poll() == 0, "rc=%s" % dz.proc.poll())


# ---------------------------------------------------------------------------
# Runs
# ---------------------------------------------------------------------------
def run_default_instance(exe):
    print("Default settings")
    with Domoticz(exe) as dz:
        # opened first and left alone while the other checks run
        silent = WebSocket(dz.port, dz.login())
        silent_since = time.monotonic()

        cookie = dz.login()
        check_origin_empty_list(dz, cookie)
        check_protocol_errors(dz, cookie)
        check_plugin_command_size(dz, cookie)
        check_logout(dz)
        check_user_save_keeps_sessions(dz)
        check_user_changes_close(dz)
        check_renewal_after_user_save(dz)
        check_raised_rights_keep_open(dz)

        time.sleep(max(0.0, DEFAULT_KEEP_TIME - (time.monotonic() - silent_since)))
        report("no pong timeout by default: silent client kept for %d s" % DEFAULT_KEEP_TIME,
               silent.stays_open() and silent.request_version(), silent.state())
        silent.close()

        # leaves the list filled, so the resets below mix refused and accepted upgrades
        check_origin_allowed_list(dz, dz.login())
        # needs every other connection closed: it compares started and stopped handlers
        check_reset_during_upgrade(dz, dz.login())
        check_trusted_network_stale_cookie(dz)
        check_graceful_stop(dz)


def run_pong_timeout_instance(exe):
    print("-wspongtimeout %d" % PONG_TIMEOUT)
    with Domoticz(exe, ["-wspongtimeout", str(PONG_TIMEOUT)]) as dz:
        cookie = dz.login()
        silent = WebSocket(dz.port, cookie)
        answering = WebSocket(dz.port, cookie)
        since = time.monotonic()
        dropped_after = None
        while time.monotonic() - since < PING_INTERVAL + PONG_TIMEOUT + 12:
            answering.pump(0.1, answer_ping=True)
            if dropped_after is None:
                # reads without answering the ping
                silent.pump(0.1)
                if silent.eof:
                    dropped_after = time.monotonic() - since
        report("pong timeout: silent client dropped after ping + timeout",
               dropped_after is not None and PING_INTERVAL < dropped_after < PING_INTERVAL + PONG_TIMEOUT + 8,
               "after %s s, %s" % ("%.1f" % dropped_after if dropped_after else "-", silent.state()))
        report("pong timeout: client that answers pings is kept",
               answering.is_open and answering.request_version(), answering.state())
        silent.close()
        answering.close()


def main():
    if len(sys.argv) != 2 or not os.path.isfile(sys.argv[1]):
        print(__doc__)
        return 2
    run_default_instance(sys.argv[1])
    time.sleep(5)  # the single instance lock is released shortly after the exit
    run_pong_timeout_instance(sys.argv[1])
    print("\n%d checks, %d failed" % (CHECKS, FAILURES))
    return 1 if FAILURES else 0


if __name__ == "__main__":
    sys.exit(main())
