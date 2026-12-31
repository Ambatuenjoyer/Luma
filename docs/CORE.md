# Luma Core v1

## Scope and ownership

The installer starts Core and Agent at interactive sign-in under the installing user's limited token. They stay up when the shell closes. They stop at logout. There is no pre-login service in Session 0. One Windows account and one active session per machine are supported. Core owns the loopback socket, command policy, event stream, routines and SQLite database. Agent owns Win32, foreground observation, application handles, power prompts and lighting hardware. No additional launcher is needed.

Search for **Luma Lighting** on Desktop to open the advanced lighting panel. Search signals one fixed action using an auto-reset Windows event. Core dispatches lighting.settings through its registry. An older lighting instance or Agent can still answer directly while Core restarts. Session and automation workers run under separate supervisors. A failed worker is restarted after five seconds.

The shell, menu, key helper and wallpaper stay native C++. Luma Agent targets .NET Framework 4.8 and compiles the MIT lighting sources directly. The old LightControl.v1 pipe now terminates in Agent. The shell's existing worker thread, scene editor, effects and settings format stay compatible. Core reads the same hub and applies scenes through Agent. The separate Light Control project remains buildable for compatibility. Avoid running its old installer alongside Luma. Setup pauses the recognized Light Control Autostart task and restores it on removal. Unrecognized third-party startup mechanisms can still compete for the lighting mutex. Existing optional OmniLED and SteelSeries protection dependencies are not installed by Luma.

## Build and verification

On Windows 11 x64 install recent stable Rust MSVC, the .NET SDK, Visual Studio C++ Build Tools, and Python for tests. From a developer PowerShell at the repository root run

```powershell
install\build-services.ps1 -Test
shell\build.cmd
menu\build.cmd
wallpaper\build.cmd
keys\build.cmd
```

The services script builds with Cargo.lock, runs Rust tests and exercises the Agent's lighting pipe with simulated devices. The CI-only installer suite changes the live taskbar, installs tasks and tests rollback on a disposable runner. Do not run that suite on your workstation. The normal installer preserves %LOCALAPPDATA%\Luma\core and %LOCALAPPDATA%\GoveeDreamView. These contain personal history, credentials and settings. Uninstall leaves them in place.

## Local access

Core listens only on 127.0.0.1 port 17643. There is no LAN listener, browser CORS, token query parameter, shell endpoint or external data upload. Do not proxy this API onto a network. Same-user native applications are trusted. A compromise of this Windows user also compromises local controls. Device tokens grant a subset of access to trusted native clients. Network pairing, certificate trust and TLS belong together in a future release before adding a non-loopback listener.

Use Windows PowerShell under the installing account. This example keeps the owner credential in memory. Do not paste it into logs or browser code.

```powershell
Add-Type -AssemblyName System.Security
$root = "$env:LOCALAPPDATA\Luma\core"
$blob = [IO.File]::ReadAllBytes("$root\owner.dpapi")
$bytes = [Security.Cryptography.ProtectedData]::Unprotect($blob,$null,'CurrentUser')
$headers = @{ Authorization = 'Bearer ' + [Text.Encoding]::UTF8.GetString($bytes) }
$url = 'http://127.0.0.1:17643/v1'
Invoke-RestMethod "$url/state" -Headers $headers
Invoke-RestMethod "$url/commands" -Headers $headers
Invoke-RestMethod "$url/commands" -Headers $headers -Method Post -ContentType application/json -Body '{"op":"lighting.settings"}'
```

Use the Authorization header with a Bearer token on every route, including the WebSocket upgrade. Requests with Origin are refused. Limit JSON to 16 KiB. Device IDs and app keys are 1 to 64 ASCII letters, digits, hyphens or underscores.

| Method and path under /v1 | Access | Result |
| --- | --- | --- |
| GET /state | read | Snapshot with revision, observation time, modules, applications, lighting, game and subscribers |
| GET /events | read | WebSocket, initial snapshot followed by revisioned events |
| GET /modules | read | Current health by module |
| GET /commands | read | Commands, required scope, ID, timeout and confirmation |
| POST /commands | command scope | Execution result or explicit failure |
| GET /activity | read | Latest 100 foreground or game session rows and latest 100 performance samples |
| POST /devices | owner | Create a scoped client and return its random bearer token once |
| DELETE /devices/{id} | owner | Revoke client |
| GET or POST /routines | owner | List or upsert routine |
| DELETE /routines/{id} | owner | Delete definition |
| POST /routines/{id}/run or /cancel | owner | Start or request cancellation |

For a local read-only client, POST to /devices with `{"id":"desk","scopes":["read"]}`. The response has the form `{"token":"<random 64 hex characters>"}`. Core stores only its SHA-256 digest. The owner credential is protected using Windows DPAPI. Delete the client before replacing a token. The read scope includes usage history.

## Commands and state

Create apps.json beside core.sqlite with a map such as `{"editor":"C:\\Windows\\System32\\notepad.exe"}`. Only local absolute executable paths are accepted. Approve trusted binaries only. No user arguments, scripts, URIs or working directory overrides are accepted. Use the same keys for games with a direct executable. Launcher-mediated games may require their own launcher integration.

| Scope | Example POST /commands | Meaning |
| --- | --- | --- |
| apps | `{"op":"app.launch","id":"editor"}` | Start an approved executable |
| apps | `{"op":"app.close","id":"editor","confirm":true}` | Ask a still-owned main window to close. No forced kill |
| lighting | `{"op":"lighting.apply","id":"f8a94b32"}` | Use a real ID from state.lighting.scenes |
| lighting | `{"op":"lighting.settings"}` | Open advanced lighting settings in Agent |
| media | `{"op":"media.toggle"}` | System media key. Also media.previous and media.next |
| power | `{"op":"system.sleep","confirm":true}` | Also system.restart and system.shutdown. Agent requires local approval and defaults to Cancel |

Example results are `{"status":"ok","result":{"pid":1234}}`, `{"status":"failed","error":"not_approved"}` and `{"status":"timeout","error":"outcome_unknown"}`. A successful request to close, send a key or change power reports dispatch only. Never retry a timeout automatically. Missing authorization returns HTTP 401, insufficient scope returns 403, validation errors return 400 or 422.

Example WebSocket payloads with abbreviated state

```json
{"event":"snapshot","revision":12,"state":{"quality":"confirmed","game":null,"requested":null}}
{"event":"game.started","revision":14,"data":"ExampleGame","state":{"quality":"confirmed","game":"ExampleGame"}}
```

Replace local state on every snapshot. Events carry current state too. Reconnect with bounded backoff on disconnect and reset the revision on the next snapshot. A slow owner receives a new snapshot on queue overflow. Scoped clients reconnect to reauthenticate. Requested changes are separate from observed values. Agent disconnection marks old observations stale, or unavailable before the first sample. A confirmed lighting scene means hub configuration, not physical acknowledgement by every bulb. Unimplemented providers are unavailable and do not invent readings.

## Automation

POST a routine such as

```json
{"id":"game-lights","trigger":"game.started","game":"ExampleGame","steps":[{"op":"lighting.apply","id":"f8a94b32"}]}
```

Triggers are manual, game.started, game.ended and system.resume. Optional game and scene filters match current observations. Each run has 1–16 sequential steps, stops on failure, and can be cancelled between steps. No nested routines, power, close or settings steps. An active ID cannot overlap itself. Automatic triggers have a 30 second cooldown per routine. Inspect routine.finished and command.finished events. SQLite retains the last 500 routine outcomes. A disconnected Agent does not cause automatic command replay.

## Activity and future providers

The foreground hook records executable names and PIDs. A game in a recognized store directory remains active after focus moves. CPU is process time divided by wall time and logical processor count. Bytes are working set. Samples target the game or foreground process about every ten seconds. Session ends are checkpointed, so an abrupt exit may lose the last interval. A bounded Agent buffer holds 512 records while Core reconnects. Old samples and sessions are pruned on startup after seven and ninety days respectively. There is no window title, keystroke or document logging. The SQLite database is local to the Windows profile and is not separately encrypted.

The original Nexus pipe remains optional for legacy Games menu users. The collector does not require Nexus. There are no FPS, GPU temperature or hardware sensor readings yet. Future Monarch work should call the fork's existing profile operation and observe the resulting configuration independently. Never infer success from the requested profile or clear a missing monitor preference. No display control, audio switching, custom scripts, remote clients, Unraid sync or Android implementation is advertised in this version.
