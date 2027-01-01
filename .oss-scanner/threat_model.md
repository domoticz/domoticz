# Domoticz threat model (for the OSS Scanner)

## What Domoticz is

Domoticz is a multi-platform home automation server. A C++17 daemon (the `main/`,
`hardware/`, `webserver/`, `push/` and `notifications/` trees) exposes an AngularJS web
UI and a JSON API, stores its state in a SQLite database, and talks to a large number of
devices and cloud services through the drivers in `hardware/`. It also runs user
automation: Lua/dzVents event scripts and Python plugins.

## Deployment and trust model (read this before rating anything)

Domoticz is normally run on a home LAN. Many users expose it to the Internet through a
reverse proxy or port forward, so treat the web server and JSON API as reachable by a
remote, unauthenticated attacker unless a finding says otherwise.

Two behaviours are intentional bypasses and are **not** vulnerabilities:

- **Trusted "Local Networks"** (Setup > Local Networks): requests from a configured
  trusted subnet skip login by design. A finding that only works from a trusted network
  is not in scope.
- **`-nowwwpwd`**: a command-line flag that disables the web password on purpose; with no
  users defined it runs as a temporary admin. Findings that assume this flag are not in
  scope.
- The **default credentials** `admin/domoticz` are documented and the user is expected to
  change them. "Default password" is not a finding on its own.

### Authentication and authorization

- Users live in the `Users` table and carry a rights level: **Viewer**, **User** or
  **Admin** (plus OAuth2 client identities). Browser sessions are tracked in the
  `UserSessions` table and verified on every request; deleting the row logs the session
  out.
- OAuth2 / IAM (`iamserver/`) issues stateless JWT access tokens and DB-backed refresh
  tokens. Long-lived `AccessTokens` are checked for existence and expiry on every command.
- Every JSON command is registered with a minimum rights level and an explicit
  "bypass authentication" flag (`RegisterCommandCode` in `main/WebServer.cpp`). The
  **default is Viewer**, so a state-changing command that forgets to raise its required
  rights is reachable by any logged-in user: that is a real access-control finding.

## Where untrusted input enters

- **JSON API `/json.htm`** (the primary attack surface) and the WebSocket endpoint
  `/livesocket.js`: query/body parameters reach command handlers in `main/WebServer*.cpp`
  and the database through `main/SQLHelper.cpp`.
- **Hardware drivers** in `hardware/`: bytes arriving over the network, serial lines and
  USB from devices are fully untrusted. Parsing bugs here (buffer overflows, integer
  overflow, out-of-bounds reads) are in scope.
- **MQTT** (`hardware/MQTT*.cpp`, `push/`): topic names and payloads from a broker, including
  the Auto Discovery path, are attacker-influenced.
- **Python plugins** (`plugins/`) and **dzVents/Lua** (`dzVents/`): these run user-authored
  code. The relevant risk is a plugin or script escaping its intended limits or a remote
  input causing one to run commands it should not.
- **Notifications and HTTP push** (`notifications/`, `push/`): outbound integrations that
  also parse remote responses.

## Highest-value components

1. `main/WebServer.cpp` / `WebServerCmds.cpp` and `extern/libwebem` (session/auth, request
   handling). libwebem is enrolled separately; findings in its code should be reported
   there, but how Domoticz *uses* it belongs here.
2. `main/SQLHelper.cpp` (SQL built for the JSON API; injection).
3. The `hardware/` parsers that consume network/serial/USB data (memory safety).
4. WebSocket handling (async lifetime / lambda-capture use-after-free has a history here).
5. Command injection and path traversal anywhere user input reaches `system()`/`popen()`,
   script execution, or file paths (icons, themes, custom pages, backups, log paths).

## Severity guidance

- **Critical**: unauthenticated remote code execution, authentication bypass, or SQL
  injection reachable from the network by a user who is *not* on a trusted network and not
  logged in.
- **High**: memory-corruption in a remotely reachable parser without a demonstrated
  exploit; a privilege escalation from Viewer/User to Admin; a SQLi or path traversal that
  requires a low-privilege (Viewer) authenticated session.
- **Medium**: issues that require an already-authenticated Admin (Admin is a trusted,
  highly privileged role, so Admin-only "RCE" such as the scripting features working as
  designed is usually not a finding); stored/reflected XSS that needs Admin; information
  leaks of non-secret data.
- **Low / informational**: hardening gaps, defense-in-depth, and issues gated behind the
  intended bypasses described above.

Memory-safety findings should state whether attacker-controlled input actually reaches the
sink and over which interface; a theoretical overflow with no reachable path should be
dropped rather than reported.

## Out of scope

- The bundled third-party libraries themselves (`extern/jsoncpp`, `extern/minizip`,
  `extern/jwtcpp`, `extern/sqlite-amalgamation`) and OpenZWave: report those upstream.
  libwebem is scanned under its own enrollment.
- The default `admin/domoticz` credentials and the intended `-nowwwpwd` / trusted-network
  bypasses (see above).
- Attacks that require a malicious physical device on a serial/USB bus the user already
  trusts, unless the same path is reachable over the network.

## Build and test notes

The Dockerfile builds the `development` branch on Ubuntu 24.04 (RelWithDebInfo, frame
pointers) with Python support on, mirroring the Linux CI, and installs OpenZWave so the
Z-Wave integration is compiled. The resulting `domoticz` binary and the pytest-bdd suite
under `test/` can be used as offline reproducers; run the binary with
`-www <port> -dbase <tmp.db> -userdata <tmpdir>` against an empty database, never a real
one, and avoid commands that drive real hardware or the host.
