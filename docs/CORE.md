# Luma Core v1

## Scope and ownership

The installer starts Core and Agent at interactive sign-in under the installing user's limited token. They stay up when the shell closes. They stop at logout. There is no pre-login service in Session 0. One Windows account and one active session per machine are supported. Core owns the loopback socket, command policy, event stream, routines and SQLite database. Agent owns Win32, foreground observation, application handles, power prompts and lighting hardware. No additional launcher is needed.

The gear in the top bar, or a search for **Luma settings**, opens Luma's settings; **Lighting** there leads to those of the lights, **Displays** to monitor profiles and sound output. They are pages the lighting engine in Agent describes over the LightControl.v1 pipe. `lighting.settings` asks Agent, which tells the running shell to open those pages. Session and automation workers run under separate supervisors. A failed worker is restarted after five seconds.

A screen that is not always there, such as a drawing tablet, can be marked under **Displays, Monitors** to be on with every profile. Every profile then turns it on while it is connected and leaves it out otherwise; new profiles get it too. It takes the place it had when it was marked, or the nearest free one beside the other screens. Core keeps the marked screens in `core/displays/always.json`. A connected screen that the profile does not know is never turned off by `keep_profile`, only when somebody picks the profile.

The Displays page shows which screens are on now and which profile that is. They can be dragged right there: **Use this arrangement** moves the real screens (`display.move`), and with a profile in use changes that profile too. **Arrange the screens** under a profile shows the screens of that profile to scale. Dragging one moves it to the nearest place where all screens touch and none covers another. Saving keeps the shortcut and the sound output, and moves the real screens at once if the profile is in use. If Windows refuses, the profile stays as it was. **Save how the screens are now in it** takes over an arrangement made in Windows' settings, with resolution, main screen and rotation. `keep_profile` applies a profile again only after a screen was connected, switched on or off, so a change made in Windows stays.

**Turn the monitors off** on the Displays page, Ctrl+Alt+End or `display.sleep` from a device with the `display` right sends the monitors to sleep. The PC keeps running and is not locked; a key or the mouse wakes them. Agent first waits until no key is held and the mouse lies still, because that would wake them at once. Other keys, or none, are chosen under **Displays, Shortcuts** and kept in `core/monitors-off.txt`. While the screens are dark, and for 20 seconds after, `keep_profile` applies nothing: a sleeping monitor can look like an unplugged one.

While the separate Monarch program runs, it is the one that switches, and Core only passes the name on. `monarch_stuck` means that Monarch could neither finish nor undo a switch and now refuses all others until it is closed; `monarch_failed` is any other refusal. The reason is in `core.log`. `switch_unfinished` is the same for a switch by Luma itself. Core keeps trying to undo it, and picking a profile meanwhile goes there instead.

The shell, menu, key helper and wallpaper stay native C++. Luma Agent targets .NET Framework 4.8 and compiles the MIT lighting sources directly. The old LightControl.v1 pipe now terminates in Agent. The shell's existing worker thread, scene editor, effects and settings format stay compatible. Core reads the same hub and applies scenes through Agent. The separate Light Control project remains buildable for compatibility. Avoid running its old installer alongside Luma. Setup pauses the recognized Light Control Autostart task and restores it on removal. Unrecognized third-party startup mechanisms can still compete for the lighting mutex. The optional SteelSeries protection dependency is not installed by Luma. OmniLED, which used to draw on the keyboard's screen, is no longer used.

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

Core listens on 127.0.0.1 port 17643. Access from the network is separate, off by default and described below. There is no browser CORS, token query parameter or open shell endpoint: a paired device can only run what [Luma AI](#luma-ai) has just written for it. Nothing is sent anywhere, unless you connect a server of your own as described under [Luma Server](#luma-server). Do not proxy this local port onto a network. Same-user native applications are trusted. A compromise of this Windows user also compromises local controls. Tokens made with POST /devices grant a subset of access to native clients on this PC. They do not work from the network.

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
| GET /games | read | Installed Steam games with their IDs |
| GET /assistant | assistant | [Luma AI](#luma-ai): whether it is there, its download, and whether a game keeps it off |
| POST, PUT or DELETE /assistant | owner | Download it, choose another model with `{"model":"C:\\x.gguf"}` (`null` for Luma's own), or remove the download |
| POST /assistant/ask | assistant | Turn `{"text":"…"}` into a command. Nothing runs |
| POST /assistant/run | assistant | Run `{"command":"…","confirmed":false}` |
| GET /scripts | read | IDs of approved scripts |
| GET /activity | read | Latest 100 foreground or game session rows and latest 100 rows of load |
| GET /activity/report | read | Load, time, games, frame rates and what is unusual. See Activity below |
| GET /activity/unusual | read | Only what is unusual |
| GET /activity/timeline | read | Sessions, updates, crashes and unusual things, newest first. See Timeline |
| GET /activity/recap | read | One week in short |
| GET /activity/history | read | Months and years, from Luma Server. See below |
| GET, PUT or DELETE /server | owner | Connection to Luma Server: state, connect with `{"address":"192.168.1.5","code":"…"}`, or disconnect |
| POST /server/send | owner | Send now instead of within five minutes |
| GET /server/tablets | owner | Tablets that Luma Server manages for this PC. See [below](#tablets-the-server-manages) |
| GET, POST or DELETE /server/tablets/{id} | owner | One of them with its apps and settings, change something there, or stop managing it |
| POST /server/tablets/{id}/app | owner | Install an app file of this PC there, `{"path":"C:\\app.apk"}`. 202, and GET /server/sending tells whether it reached the server |
| GET or POST /setup | owner | Copies of the setup on Luma Server, or make one now. See below |
| GET /setup/{id} | owner | What is in a copy |
| POST /setup/{id}/restore | owner | Put it back, `{"programs":false}` |
| POST /pass | read, paired devices only | Access of its own to Luma Server, for the time in which the PC is away. See below |
| POST /devices | owner | Create a scoped client and return its random bearer token once |
| GET /wallpaper | read | Background of the desktop |
| GET /art/{game}/{kind} | read | Picture of a Steam game, `wide` or `tall` |
| GET /lights/effects | read | What a lamp can show apart from a colour: `id`, `name` and `favorite` |
| GET /lights/{id}/effect | read | What can be set about the effect this lamp shows now: `effect`, `name`, `own` (false while an HTML effect has the settings all lamps share), `error`, `missing`, and `settings` with `key`, `label`, `type` (`number`, `hue`, `boolean`, `color`, `combobox`, `palette` or `textfield`), `min`, `max`, `values` and `value` |
| GET /icon/{name} | read | Icon of the program in front or of the running game |
| DELETE /self | any device | Remove itself |
| DELETE /devices/{id} | owner | Revoke client, local or paired, and cut its connection |
| GET or PUT /remote | owner | Network access: state, adapters and paired devices, or turn on or off |
| POST or DELETE /remote/pairing | owner | Make or withdraw a pairing code |
| GET or POST /routines | owner | List or upsert routine |
| DELETE /routines/{id} | owner | Delete definition |
| GET /routines/history | owner | Last 100 routine outcomes |
| POST /routines/{id}/run or /cancel | owner | Start or request cancellation |

For a local read-only client, POST to /devices with `{"id":"desk","scopes":["read"]}`. The response has the form `{"token":"<random 64 hex characters>"}`. Core stores only its SHA-256 digest. The owner credential is protected using Windows DPAPI. Delete the client before replacing a token. The read scope includes usage history.

## Access from the network

Open Luma's settings with the gear in the top bar and choose **Tablet and phone**. Choose the network, turn access on and press *Connect* on the device: the PC asks whether to allow it. *Pair with a code* is the other way, and the only one that can also give the right to run scripts. The code stays valid when the panel closes, for its five minutes; *Withdraw the code* ends it earlier. The page also lists paired devices and the programs they may open.

- Core then listens on port 17644 of that adapter only, with TLS 1.2 or 1.3. It follows the adapter when its address changes. Only private IPv4 addresses are offered and only private callers are accepted.
- The certificate is self-signed and lasts until 2075. Its key lies in `network.dpapi`, protected like the owner credential. Clients pin it.
- The owner credential and local tokens are refused there. Paired devices never reach settings, routines, devices or pairing. The power scope cannot be granted, because Agent asks for approval at the PC. The sleep scope can: it allows system.sleep and nothing else, without a question at the PC.
- An installation in Program Files adds a firewall rule for this program and port, for the local subnet on private networks. Elsewhere Windows asks when access is first turned on. On a network that Windows treats as public the firewall keeps devices out, and the page says so, with a button to that Windows setting. Luma changes neither the network nor the firewall by itself.

### Pairing with a click

1. The device chooses a nonce of 32 random bytes as hex and sends `POST /v1/pair/request` with `{"name":"Tablet","commitment":"<SHA-256 of the nonce's hex text>"}`. The reply is `{"request":"<64 hex>","nonce":"<64 hex>"}`.
2. It sends `POST /v1/pair/confirm` with `{"request":"…","nonce":"<its own nonce>"}`. Agent now asks on the PC whether to allow it, with six digits. The device computes the same digits and shows them.
3. It sends `POST /v1/pair/result` with `{"request":"…"}` about once a second. The reply is `{"status":"waiting"}`, then once `{"status":"ok","id":"tablet-…","token":"<64 hex>","scopes":[…]}`, or 403 `declined`. `POST /v1/pair/cancel` takes the question back.

The digits are the first 32 bits of an HMAC-SHA256, modulo 1000000, with leading zeros. The key is the device's nonce. The message is `luma-pair-number-v1`, F, Core's nonce and the name, joined with line feeds. F is the certificate's SHA-256 as below, and the device accepts no other certificate from step 2 on. For checking an implementation: key `bb`, F `aa`, Core's nonce `cc` and name `Tablet` give `609829`.

Equal digits mean that nobody sits between the two. The device has settled its nonce before it sees Core's, so somebody in between cannot try until the digits fit. The question stays for 90 seconds, one at a time. After a no, or no answer, the next one has to wait 30 seconds, then 60, up to an hour, with 429 `ask_later` and `retry_in`. Allow gives every scope except scripts and power.

`DELETE /v1/self` removes the device that sends it.

### Pairing with a code

The owner sends `POST /v1/remote/pairing` with `{"scopes":["read","media"]}` and receives `{"code":"7K3M-Q2ZD-81VX","expires_in":300}`. The code has 60 random bits, works once, and ends after five wrong tries. The device then

1. connects with TLS without checking the certificate, and computes `F`, the SHA-256 of the certificate in DER form as lower-case hex,
2. chooses a nonce of 32 random bytes as hex, and its own name,
3. sends `POST /v1/pair` with `{"name":"Tablet","nonce":"<64 hex>","proof":"<64 hex>"}`,
4. checks the `proof` in the reply `{"id":"tablet-…","token":"<64 hex>","proof":"<64 hex>","scopes":["read","media"]}`, and only then stores the token and `F`.

Both proofs are HMAC-SHA256 as lower-case hex. The key is the code in upper case without hyphens. The message is lines joined with a line feed, without one at the end:

```text
device: luma-pair-device-v1, F, nonce, name
Core:   luma-pair-core-v1, F, nonce, token
```

Somebody between the two shows the device another certificate, so neither proof fits. From then on the device accepts only the certificate `F`, on whatever address the PC has. For checking an implementation: code `0123456789AB`, F `aa`, nonce `bb` and name `Tablet` give the device proof `5912fc7c981e714f5ab870570feff60781737d53fe3b963d8e65d218e3b599db`. `tests/remote.py` is a complete client using only Python. The tablet app is described in [TABLET.md](TABLET.md).

`state.host` has the PC's name, the API version and, while access is on, `wake` with the hardware and broadcast addresses for Wake-on-LAN. A device keeps those for when Core is not there.

While access is on, Core also sends `luma-core 1 F` to the broadcast address on UDP port 17644 every ten seconds. Some network cards wake a sleeping PC for any connection attempt, so a device that has heard this should stop trying when it no longer does, and wait for the next one. The message proves nothing. Only the certificate does.

`GET /v1/icon/{name}` returns `{"name":"…","png":"<base64>"}`, the icon of the program in front or of the running game, by its name in `state.foreground` or `state.game`. Nothing else can be asked for.

`GET /v1/wallpaper` returns `{"id":"…","jpg":"<base64>"}`, the desktop's background at most 3840 x 1600 large, and only the main monitor's part of a picture that spans several. `state.wallpaper` has the id of the current one, null without a picture, so a device asks only when that changes. `GET /v1/art/steam-440/wide` or `tall` returns `{"jpg":"<base64>"}` from the pictures Steam keeps on this PC.

## Commands and state

Create apps.json beside core.sqlite with a map such as `{"editor":"C:\\Windows\\System32\\notepad.exe"}`. Only local absolute executable paths are accepted. Approve trusted binaries only. No user arguments, scripts, URIs or working directory overrides are accepted. Use the same keys for games with a direct executable. Launcher-mediated games may require their own launcher integration.

| Scope | Example POST /commands | Meaning |
| --- | --- | --- |
| apps | `{"op":"app.launch","id":"editor"}` | Start an approved executable |
| apps | `{"op":"app.close","id":"editor","confirm":true}` | Ask a still-owned main window to close. No forced kill |
| apps | `{"op":"game.launch","id":"steam-440"}` | Start an installed Steam game through Steam |
| apps | `{"op":"hotkey.press","id":"Ctrl-Shift-M"}` | Press a saved key combination in the program in front. See below |
| scripts | `{"op":"script.run","id":"backup"}` | Run an entry of scripts.json and wait for it |
| audio | `{"op":"volume.set","value":40}` | Also volume.up, volume.down and volume.mute. Returns the volume Windows reports |
| lighting | `{"op":"lighting.apply","id":"f8a94b32"}` | Use a real ID from state.lighting.scenes |
| lighting | `{"op":"lighting.set","id":"1F:80:C5:32:32:36:72:4E","light":{"color":"#FF8000","brightness":70}}` | Changes one lamp of state.lighting.lights. `light` takes `on`, `brightness` (1 to 100), `color`, `kelvin` (2000 to 9000), `effect` (an id of GET /lights/effects, or empty for none) and `ambient` (follow the screen). `settings` changes keys of GET /lights/{id}/effect for this lamp alone, and `"shared":true` returns an HTML effect to the settings it shares with the other lamps. What is not named stays. Not for routines, which use scenes. `unknown_light_or_effect` |
| lighting | `{"op":"lighting.settings"}` | Open the light settings in Luma's lighting panel. `shell_unavailable` when the shell is not running |
| media | `{"op":"media.toggle"}` | System media key. Also media.previous and media.next |
| power | `{"op":"system.sleep","confirm":true}` | Also system.restart and system.shutdown. Agent requires local approval and defaults to Cancel |
| sleep | `{"op":"system.sleep","confirm":true}` | Only this command, and without the question at the PC. The device should ask instead |

The scope `assistant` has no command here. It allows [Luma AI](#luma-ai), and with that, in effect, anything you could do at the PC without administrator rights.

hotkeys.json lies beside apps.json too and is edited in Luma's settings under **Tablet and phone, Hotkeys**: `{"Ctrl-Shift-M":{"name":"Mute Discord","keys":"Ctrl+Shift+M"}}`. A request names an entry and can never send keys of its own. `state.hotkeys` lists them as `{id,name,keys}`. "ok" means that Windows took the keys, not that a program did something with them. `front_is_administrator` comes when the program in front has more rights than Luma, because Windows drops the keys then. `input_blocked` comes for example while the PC is locked. Ctrl+Alt+Del and Win+L cannot be pressed by any program, and some games ignore simulated keys.

scripts.json lies beside apps.json. The owner writes the program and every argument, a request only names the entry:

```json
{"backup":{"path":"C:\\Windows\\System32\\WindowsPowerShell\\v1.0\\powershell.exe","args":["-NoProfile","-File","C:\\Scripts\\backup.ps1"],"timeout_secs":120}}
```

Only .exe files on a local drive are started, without a window. An exit code other than 0 is `script_failed` with the code in `detail`. After the time limit, 60 seconds unless set and 600 at most, the program is ended.

Display and audio output changes, scripts, and everything else run in three lanes. A command waits up to three seconds for the one before it in the last lane. Otherwise the reply is `busy`. Every reply has an `execution` number, which command.started, command.finished and state.requested repeat.

`state.hardware`, `state.volume` and `state.media` come from Windows itself. While somebody follows the events, hardware is measured every three seconds, otherwise every thirty. Every sample has its time in `at`. The graphics card is the one with the most memory of its own. A value that Windows does not give is null. That is always so for the processor temperature, which needs a driver. `state.media` has the title, artist, player and position of what is playing, or is null.

Each of `state.lighting.lights` has `online`, `usb`, and what it shows. `own` is false for a light on USB that Luma was never told to light: `lighting.set` takes it over. `busy` names another program that drives it.

When somebody sets a lamp, in Luma's panel or with `lighting.set` or `lighting.apply`, Core tells Luma Server within about three seconds. The server ends the run of an automation in Home Assistant that is at work on that lamp, and Core then sends the lamp once more what was chosen. What a routine, a game or Luma itself changes does not count.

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

Luma's settings make these as well, under **Games and rules**. The trigger and what narrows it:

| Field | Meaning |
| --- | --- |
| `trigger` | `manual`, `game.started`, `game.ended`, `system.resume`, `unusual` (a new entry under [What counts as unusual](#what-counts-as-unusual)) or `time` |
| `time` | With the trigger `time`: `"18:30"` by the clock of the PC. A time that passes while the PC sleeps is left out |
| `game` | An `id` from `GET /games` or the name of the program. Without a game trigger it means the game that runs now |
| `days` | `[6,7]` for the weekend, 1 is Monday. Without it every day |
| `from`, `to` | Only between these times, `"22:00"` to `"07:00"` also works |
| `scene`, `profile` | Only while this is the scene of the lights or the display profile |
| `off`, `name` | Keep it but leave it out, and what to call it |
| `back` | With `game.started`: once that game is over, the display profile, the sound output, the scene and the volume go back to what they were before |

With `back` Core notes what was there before each step, also across a restart. It puts back only what is still as the rule left it, so whatever you changed during the game stays. A display arrangement that is not saved as a profile cannot be brought back, so save the usual one too. When one game follows another, the first one's settings are put back before the second one's are made.

Each run has up to 16 sequential steps, stops on failure, and can be cancelled between steps. No nested routines, power, close or settings steps. An active ID cannot overlap itself. Automatic triggers have a 30 second cooldown per routine. Inspect routine.finished and command.finished events. SQLite retains the last 500 routine outcomes. A disconnected Agent does not cause automatic command replay.

## Luma AI

Click the sparkles in the top bar and type a request, or type one of two words or more into search and choose **Ask Luma AI**. The tablet has a page for it too. A language model on this PC writes one PowerShell command for it. The first use offers the download: [llama.cpp](https://github.com/ggml-org/llama.cpp) b9222 (MIT, Vulkan, so any graphics card) and Qwen3.5-9B Q6_K (Apache 2.0), 7.5 GB together, from GitHub and Hugging Face. Both are checked against a fixed SHA-256. Everything lies in `%LOCALAPPDATA%\Luma\core\ai`.

- **Model.** Core starts `llama-server.exe` for the first question, on a free loopback port with a random key, and ends it 30 seconds after the latest answer or as soon as a game runs. Loading it takes a few seconds. It is kept in graphics memory only, as far as it fits. While a game runs, questions get 409 `game_running`. `settings.json` in that folder has `model` (any .gguf file), `context` and `idle_seconds`. The model gets the request and the paths of the usual folders, never files or results.
- **Checking.** `core/src/assistant.ps1` reads the command with PowerShell's own parser. `safe` means that every part of it is on a list of things that only read. Those run at once. All others need `"confirmed":true`, which the search window sends after Enter on the command it shows. Core checks again when it runs, so a caller cannot claim that a command is safe. A command that PowerShell would refuse goes back to the model once.
- **The web.** For something that is not on the PC, such as "find me cat gifs", the command opens a web search in the browser. It shows the address and waits for Enter too, because the words leave the PC that way. `opens` is the site then. The model itself has no access to the web.
- **Undoing.** While a command runs, `Remove-Item` goes to the Recycle Bin and refuses drives without one. `Set-Content`, `Copy-Item`, `Move-Item` and the others that overwrite files copy the old file to `ai\kept\<time>` first, with its place in `where.txt`, for 30 days. `undo` is false, and the window warns and names the parts in `unsure`, when a command does anything beyond that, such as starting programs or calling .NET.
- **Limits.** This protects against a model that gets it wrong, not against somebody who can already run programs as you. Reading commands stop after a minute, others after ten, and may then be half done. Commands run with your rights, without administrator rights.
- **Tablets.** A device that was let in with *Allow* or a code has the scope `assistant`. It is asked about changes as the PC's window does, and may run the same things, also those that cannot be undone. Core only accepts the latest command that was written for that device (`not_offered` otherwise), once. So its token alone sends no commands of somebody's own, but whoever holds the unlocked tablet can ask for anything. A tablet paired before this existed asks the PC again first. A change that has begun goes on when the tablet loses its connection. The download can only be started and removed at the PC.

`tests/assistant.py` tries the checks and the undoing, `tests/core.ps1` the rest with a stand-in for the model. `tests/ask_model.py` asks the real model on a build machine and counts what it gets right.

## Activity

Agent reports which program is in front and which game runs, with their times. After ten minutes without mouse or keyboard the program in front gets no more time, unless something keeps the screen on or it is a game. A game in a recognized store directory remains active after focus moves. Session ends are checkpointed, so an abrupt exit may lose the last interval. A bounded Agent buffer holds 512 records while Core reconnects.

Core measures the load. One call to Windows gives the processor time and private memory of every process, and the performance counters give graphics load and graphics memory. No game is opened and nothing is read from its memory. All processes with one executable name count as one app. The processor load is a share of all cores. One row per app and minute is kept for programs that use something noticeable.

Frame rates come from Intel's [PresentMon](https://github.com/GameTechDev/PresentMon) 2.6.1, which reads the events Windows itself writes for every picture. Core starts it only while a game runs, for that process, and ends it with the game. If nothing arrives within 15 seconds, as on some virtual screens, it is started again without following the display, and the two ways take turns until one delivers. Only the first sees games on Vulkan and OpenGL. Every five seconds in which the game is in front give one frame rate and one 1% low. Reading these events needs an administrator or a member of the Windows group *Performance Log Users*. Luma does not add anybody by itself. The panel says when the right is missing, and its *Allow* button asks Windows for approval and adds this one account to this one group. That counts from the next sign-in. Members of the group can also record other performance data on this PC. To take it back, run `Remove-LocalGroupMember -SID S-1-5-32-559 -Member $env:USERNAME` as administrator.

### What counts as unusual

These are plain statistics against the app's own past, on this PC. There is no fixed limit that every app is held to.

- Processor, graphics and memory: five minutes in a row that lie well above both the app's median and what it reached in 98 of 100 minutes, over the last 14 days. The step over the median is at least 10 points, 15 points or 1 GiB. In front and in the background are compared separately. For the running game only memory counts. Nothing is judged before there are 180 minutes on three days.
- Games: after ten minutes, the session is compared with the last eight. It needs three to compare with. A typical frame rate below 80%, a 1% low below 65%, or a graphics card that is at least 75 °C and 8 °C warmer than usual are reported.
- The same thing about the same app is reported once in twelve hours.

An entry says that something differs, not why. A new graphics setting lowers the frame rate as well as a fault does.

### Reading it

`GET /activity/report?days=7&game=key` has everything the panel shows. `days` is 1 to 90. `game` is an `app` value from `games`; without it the latest one is used.

| Field | Content |
| --- | --- |
| `now.apps` | What runs: `title`, `cpu`, `gpu`, `memory`, `vram`, `front`, `window` |
| `hardware` | As in `state.hardware` |
| `play` | The running game: `fps`, `average`, `low` and `recent`, or null |
| `daily` | Seconds in front per day, and how much of it in games |
| `apps` | Per app: `seconds` in front, `visible` seconds on a screen, and average load |
| `visible_since` | When the recording of `visible` began if that was later than the span, else null |
| `trend` | The PC as a whole over these days, in steps of `step` ms: 10 minutes for one day, an hour up to 7, six hours up to 31, then a day. Each of `points` has the average and, as `cpu_high` and so on, the highest minute of `cpu`, `gpu`, `temperature`, `memory` and `vram`, and `games`, the share of the time with a game running. `gaming` and `other` have the same for all of it together |
| `games`, `game`, `plays`, `frames` | Games, the chosen one, its last 20 sessions, and the course of the latest with frame rates |
| `unusual` | What differed, newest first, with `text`, `value`, `usual`, and `open` while it goes on |
| `fps` | `ready`, `denied`, `missing`, `failed` or `starting` |

`GET /activity/unusual` has only that list. Events are `play.changed` every five seconds while a game is in front, and `activity.unusual`. `state.play` and `state.activity.unusual` hold the same. A value that was not measured is null.

`state.game` and `state.foreground` are names of programs. `state.playing` is the running game by the name people know, `{"title":"Portal 2","id":"steam-620"}`, and `state.front` the program in front, `{"app":"firefox","title":"Firefox"}`. Both are null when there is none. `id` is the one from `GET /games`, or null for a game that is not from Steam. Neither needs the right for frame rates.

A program counts as a game once it is in front, if it was started from the library folder of a shop (Steam, GOG, Epic, Xbox, EA, Ubisoft, Riot, Rockstar, Amazon, itch), is Minecraft or RuneLite, or is on the list of games that Windows keeps for its Game Bar. Launchers and known tools from those folders do not count. It stays the game until it closes or another game comes to the front. The list of Windows is in `HKCU\System\GameConfigStore`, which Microsoft does not document.

The graphics card is judged as a whole too: five minutes at 80% load or more and at least 4 °C hotter than in 98% of such minutes of the last two weeks. A built-in drive counts as full below 5% or 10 GB, but not while 50 GB are free, and is announced once a week at most. `state.hardware.drives` has the free and the total bytes of each.

### Timeline and week

`GET /activity/timeline` lists what happened: `at`, `until`, `kind`, `title`, `text`. `kind=games|updates|crashes|unusual` narrows it, `search` looks in the titles, `limit` is 1 to 200, and `before` takes the `at` of the last entry for the next page.

- Core compares the versions of the graphics driver, Windows and the installed Steam games with those it saw last. What it finds on its first run is the starting point, not an update. Games from other shops are not covered.
- Crashes and programs that stopped answering come from Windows' Application log, and the PC going off without shutting down from its System log. A blue screen looks the same as a power cut there.

`seconds` counts while a window of the app is the active one, and stops after ten minutes without mouse or keyboard, unless a program keeps the screen on. `visible` also counts while it is only to be seen: on any screen, with at least an eighth of the window not covered by others, while the PC is unlocked and its screens are on, and for up to thirty minutes without mouse or keyboard. Minimized windows, other desktops and programs in the tray do not count. `visible` is null when it was not recorded, or not from the beginning. Agent looks only at where windows are, not at their titles or contents.

`GET /activity/recap?week=1` is one week from Monday, 0 the current one, up to 10: time and games per day and of the week before, the most used games and apps, crashes, updates, and in `changed` games whose frame rate differs since an update of the driver, Windows or the game itself. That says when it changed, not that the update is the cause.

Both work without Luma Server. These entries are kept for two years.

Load per app and minute is kept for 30 days. The load of the PC, frame rates, findings and time in front are kept for 90 days, and game sessions for two years. There is no window title, keystroke or document logging. The SQLite database is local to the Windows profile and is not separately encrypted. It leaves the PC only for a Luma Server that you connect.

## Luma Server

Luma Server is optional: a Docker container for a NAS or home server that keeps the activity for good and looks for slow changes in it. It is a project of its own, with its own private repository and its own instructions. Everything else in Luma works without it, and goes on while it is away.

To connect, copy the line `luma-server ADDRESS:17645 CODE` from the log of the container, open Luma's settings, **Analytics server**, and press *Connect with the copied line*. *Disconnect* ends it. What the server has by then stays there.

- Core sends the tables behind the activity: programs with their load per minute, load of the PC, time in front, game sessions, frame rates and findings. That is what [Activity](#activity) describes and nothing more. The first time it sends everything it still has.
- Triggers in SQLite note every new or changed row in the table `unsent`, and Core sends those every five minutes. A row leaves the table once the server has confirmed it. When the server is away Core tries again after 30 seconds, then less often, up to every 16 minutes, and sends what has gathered. Rows that Core deletes because of their age before they were sent are lost, which takes an outage of 30 days or more.
- The connection uses TLS. Core accepts only the certificate it saw when connecting, and the code proves to both sides that nobody sat between them. The token and the certificate's fingerprint lie in `server.dpapi`, protected like the owner credential. Core opens the connection, so the PC needs no open port.
- A row that the server refuses is found, left out and logged. It does not hold up the others.

`GET /server` returns `connected`, `address`, `last` (the last time everything was sent), `waiting` (rows still to send) and `error`, which is null, `server_unreachable` or `access_ended`. A failed PUT returns 400 `invalid_address_or_code`, or 502 with `wrong_or_used_code`, `not_a_luma_server` or `server_unreachable`.

`GET /activity/history?days=365` passes on what the server makes of 1 to 3660 days: `bars` with the time per day, week or month and the games in it, the time of the same span before, `apps` with both times, and `findings`. It answers 404 `no_server` or 502 `server_unreachable`, and repeats an answer for up to a minute. The **History** tab of the panel shows it.

### Copies of the setup

While a server is connected, Core sends it a copy of the setup whenever something in it has changed, looked at every five minutes: pinned apps, order of the shelf, Start, place for the weather, calendar entries, plugins, settings of the lights with their scenes and imported effects, display profiles, Core's settings, routines, and the lists `apps.json` and `scripts.json`. Never in it are keys, paired devices and the access to the server. Files over 1 MB are left out and named in `left_out`.

`POST /setup/{id}/restore` checks the whole copy first and refuses it with 422 `unusable_copy` if anything in it is damaged or does not belong there. It answers 202, saves what is there now as a copy of its own, closes the Desktop and Luma Agent, writes, and starts both again. `GET /setup` has the `copies` and in `restored` how the last one went. Files that a copy does not have stay as they are.

Programs that a tablet or a click could start (`apps.json`, `scripts.json`, `hotkeys.json`, plugins) are put back only with `"programs":true`. The page in the settings lists them first, because they come from outside this PC.

A new Windows is a new PC to the server, so every connected PC sees the copies of all of them. If the mainboard is the same one, by a hash of its serial number, and the old Windows was not heard from since, the server continues its history for the new one.

Paired tablets leave a copy of their stream deck there as well. A tablet that was set up anew offers it in its settings.

### For tablets while the PC is away

The state's `server` holds `address` and `pin` of the connected server, or null. A paired device with `read` gets access to it with `POST /pass`, which returns `address`, `pin` (the SHA-256 of the certificate to accept) and `token`. It fails with 404 `no_server`, or 502 `server_unreachable` or `server_too_old`. A later pass replaces the token before it.

With that a device can read the history, read what Core last said about this PC, and have the server wake it. It cannot read other PCs or write anything. Core tells the server which devices are still paired with `read`, and the server turns away all others. That happens every five minutes and when a device is removed. While the server is unreachable a removed device keeps its access there until Core reaches it again.

Every five minutes, and before Luma's own sleep command, Core leaves with the server: the name of the PC, the readings of its hardware, the program in front, the running game, the address for Wake-on-LAN, and the activity report of 1, 7 and 30 days, which is up to 15 minutes old. It does so only while a device with `read` is paired. `GET /server` says `old` when the server has to be updated for this.

A finding compares the last 14 days with the months before them, for programs, games and the temperature of the graphics card, and names the day the change probably began. That takes about six weeks of data. A new one is also reported once by Core like anything else that is unusual. It says that something changed, not why.

### Lamps while the PC is away

With Luma Server 0.8 or later the effects of Govee lamps on the network go on while the PC sleeps, is off or has crashed. A lamp cannot tell two senders apart, so the PC and the server take turns:

- While Core runs it tells the server every six seconds that the lamps are driven here. When Windows goes to sleep it says so, and the server begins a second later. When Core only falls silent, as when the PC is switched off, the server waits 20 seconds.
- After a start and after sleep Agent sends nothing to these lamps until Core has asked the server to stop. That usually takes up to three seconds, 12 when the server does not answer, and Agent goes on by itself after 20 seconds without Core. What is set meanwhile is sent then.
- What was set at the server or by somebody else meanwhile is taken over, unless it was also set here.

For this the server gets what the lamps show, their addresses and segments, the settings of all effects, and the effect files themselves, without their paths. During a game it gets what the lamps showed before. DreamView, effects that follow the screen or the sound, and lights on USB need the PC. A PC that has no such lamps says nothing. If this PC cannot reach the server but the server can reach the lamps, both send.

### Tablets the server manages

A tablet that has allowed it at its own settings ([TABLET.md](TABLET.md#managed-by-luma-server)) can be managed by the server over adb. Core only passes on what the owner asks for, and the server knows a fixed list of things: `{"op":"open","app":"com.example"}`, `disable`, `enable` and `remove`; `brightness` and `size` in percent and `timeout` in minutes, with `value`; `auto_brightness`, `dark`, `animations`, `rotate`, `lock` (the lock screen, as long as it has no PIN) and `auto` (keep Luma up to date there) with `on`; `screen_off` and `restart`. There is no way to run a command. Paired devices cannot reach any of this.

An answer of 204 means done, 202 that the tablet needs longer. `last` in `GET /server/tablets/{id}` then has how it went, with Android's own reason in `error`. The page is **Analytics server**, **Tablets it manages** in Luma's settings.

## Not there yet

The original Nexus pipe remains optional for legacy Games menu users. Activity does not need Nexus. Never infer success from a requested display profile or clear a missing monitor preference. Album pictures, volume per program, and games outside Steam do not exist yet.
