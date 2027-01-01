# Luma architecture

## Core and Agent

[Core and Agent](CORE.md) describes the Rust workspace, local authentication, session IPC, embedded lighting, activity storage and lifecycle. The legacy lighting project remains available for development.

## Folders

| Folder | What is in it |
|---|---|
| `shell/` | Top bar, taskbar, Start, search and panels |
| `menu/` | Right-click menu |
| `keys/` | Optional key helper |
| `lightcontrol/` | Light Control, the lighting app: code in `src/` |
| `plugins/`, `themes/`, `assets/` | Top bar plugins, colours, icon font |
| `install/` | Install and uninstall scripts |
| `tests/` | Tests |
| `docs/` | This file and the README pictures |

State of the project on 2026-12-28. Update this file when a component changes category.

## What each part really is

| Part | Category | Notes |
|---|---|---|
| `shell/` top bar | Own window, integrated | Registered AppBar (documented). Reserves work area, so maximized windows respect it. Not an overlay, not inside Explorer. |
| `shell/` quick settings | Own window | Separate Direct2D cards. |
| Glass | **Undocumented** | `SetWindowCompositionAttribute` in `blur()`, because the documented backdrop is only drawn behind active windows. Falls back to the documented one. |
| Tray icons (`tray.hpp`) | **Undocumented** | A hidden `Shell_TrayWnd` of Luma's own reads what programs send and passes everything on to Explorer. |
| Windows' own Start | Kept closed | `WinKey` answers the key and Ctrl+Esc first. In front of programs run as administrator that needs the helper in `keys/`; without it Luma sees Start come to the front, closes it and opens its own. |
| Key helper (`keys/`) | Own program, optional, **administrator rights** | Same code as the shell (`shell/winkey.hpp`). Installed by `install/keys.ps1` into Program Files and started by a scheduled task. |
| Right-click menu (`menu/`) | Own program | Documented low-level mouse hook and shell interfaces. Shift + right-click opens Microsoft's. A click handed back to Windows is noted with its reason in `%LOCALAPPDATA%\Luma\menu.txt`. |
| Workspace list and switching | Undocumented | Windows has no public API for this. Reads Explorer's registry state and sends Ctrl+Win+Arrow. Isolated in `Desktops` in `shell/system.hpp`. |
| Start (`Search` in `main.cpp`) | Own window | Pinned and all apps, recent files, search, session buttons. Pins are in `%LOCALAPPDATA%\Luma\start.txt`; Windows has no public API to read its own Start pins. |
| Windows key, Win+S, Win+N, Win+A | Own, with `--dock` | Documented low-level keyboard hook (`WinKey` in `winkey.hpp`). It compares key codes and stores nothing. While a program run as administrator is in front, Windows does not pass it keys; that is what the key helper is for. `--keep-windows-key` turns it off. |
| `--dock` in `shell/` | Own window, opt-in | **Hides** the Windows taskbar (it belongs to Explorer and cannot be removed), also across sign-outs and crashes of Luma, and restores it when Luma is closed or removed. The dock takes no screen space: it leaves while a window is open on its monitor and returns when the pointer touches the bottom edge. |
| `shell/` search | Own window, own app and settings list | Alt+Space or the bar. Files come from the Windows Search index through its documented OLE DB provider, so unindexed files are not found. Win+S opens it too. |
| `shell/` volume pop-up | Own window | Luma registers the volume keys while it runs, which also stops the Windows pop-up. |
| Now playing | Documented Windows media controls | Any player that reports to Windows. Shown in the bar and the panel. |
| Clipboard and screenshot buttons | Windows UI, triggered | Luma sends Win+V and Win+Shift+S. |
| Notifications | Own panel, documented `UserNotificationListener` | Lists, opens and clears what Windows keeps. Microsoft documents it for packaged apps; it works here without one, but a Windows update could end that. Opening one starts its app, not the exact message. The banners themselves are still Windows' own. |
| Sound output switch | **Undocumented** | `OutputPolicy` in `shell/system.hpp`, the interface Windows' own settings use. If it fails, Windows' sound settings open. |
| Weather (`weather.hpp`) | Open-Meteo, over the internet | Off until a place is typed. Then its name is sent once and its position, rounded to about a kilometre, every half hour. The place is in `%LOCALAPPDATA%\Luma\weather.txt`. |
| System graphs | Documented performance counters | Read every 2 s on their own thread, and not at all behind a fullscreen app. |
| Calendar | Own window and entries | Entries live in `%LOCALAPPDATA%\Luma\calendar.json`. No link to Outlook or Google. |
| Downloads | Own panel | Newest files in the Downloads folder, updated by folder change events. Size so far, no percentage: browsers do not share the total. |
| Plugins (`plugins/*.json`) | Own | See `plugins/README.md`. The Steam one reads Steam's local library files. The LibreWolf one can copy a `userChrome.css` theme into the LibreWolf profile; `luma.css` there repeats the colours of `themes/graphite.json`. |
| Activity (`activity.hpp`) | Own panel, data from Core | Asks Core's local API every 2 s while it is open and once a minute otherwise. See [Activity](CORE.md#activity). |
| Games menu (`Games` in `panels.hpp`) | Own panel, games from Nexus | Nexus is a separate program. See "Games" below. |
| `lightcontrol/` | Light Control 1.2 (MIT) plus `LightHub.cs`, `LumaPipe.cs` | Compiled into Luma Agent. The old standalone installer is for legacy use only. |

## Shell structure

- `canvas.hpp`: design system. Theme tokens and every drawing primitive. New surfaces must draw through it.
- `view.hpp`: layout, drawn purely from a `Model`. No Windows calls, so `--preview` shows what the live windows draw.
- `system.hpp`: data sources. Audio, network and workspaces are event driven. CPU and memory are sampled every 2 s, and not at all when every bar is behind a fullscreen app.
- Nothing that can wait belongs on the thread of the windows. `Surface::draw` draws only when the screen has taken the last picture, and otherwise asks for another `WM_PAINT`. The Downloads folder, free disk space, sound devices, the network and Bluetooth are read on threads and answer with a message; programs are opened with `luma::start`. What still takes over 400 ms is written to `%LOCALAPPDATA%\Luma\slow.txt`. `tests/stalls.ps1` stops Windows' window manager for five seconds and looks whether Luma answers, `tests/downloads.ps1` does the same while a file grows in a full Downloads folder.
- `panels.hpp`: notifications, downloads, calendar entries and plugins.
- `activity.hpp`: the Activity panel, its request to Core and its charts.
- `winkey.hpp`: the Windows key, shared with `keys/`.
- `main.cpp`: windows, input, AppBar, animation and lifecycle.

The colours are in `themes/graphite.json`. The installer copies it next to the shell as `state.json`, which is read at startup; `--theme FILE` takes another one.

## Fullscreen windows

`Shell::full` decides per monitor whether the bar and the dock step back: the window in front for its own monitor, the topmost app window for the others. Windows' own appbar message is only a hint to look again. Luma also looks when the window in front changes or changes its size, before it builds the bars anew for other screens, and every two seconds (`Shell::steady`), which also hides an Explorer taskbar that came back and asks for lost space again. `tests/bars.ps1` tries this.

## Games

The Games menu asks the Nexus launcher over the message-mode pipe `\\.\pipe\Nexus.v1`, off the drawing thread. Nexus answers only the signed-in user and only a program in one of Luma's two install folders, so a copy run from `local\shell` gets no games. A request Nexus did not get is sent again. Only after three missed answers in a row does the menu say that Nexus is closed. The games stay, also over a restart of Luma (`%LOCALAPPDATA%\Luma\games.json`), and a click on one then starts Nexus first. `tests/games.ps1` tries this with a stand-in for Nexus.

    {"op":"list"}                  the games played last, with small pictures, and the running one
    {"op":"now"}                   only the running one, asked every half minute for the dot on the bar
    {"op":"open"}                  bring Nexus to the front
    {"op":"launch","key":"..."}    start a game by the key from the list

Nexus writes its own path to `HKCU\Software\Nexus` (`Path`), which is how Luma opens it while it is closed. Without it the menu is left out and Steam's own is shown. Which of the two is shown when both are there is one word in `%LOCALAPPDATA%\Luma\games.txt`: `nexus` or `steam`.

## Start

`install.ps1` registers one scheduled task per part ("Luma", "Luma menu", "Luma Core", "Luma Agent") that runs at the person's own sign-in, without administrator rights. Windows holds back programs in the Startup folder until the desktop has settled, so that folder is only the fallback. Luma can therefore be up before Explorer. The bar then shows at once without reserved space, and `Shell::arrived` hides the taskbar, reserves the space and opens the tray as soon as Explorer's taskbar exists. Luma's own `Shell_TrayWnd` is never made before that, because Explorer might take it for a running shell.

## Setup

`Luma-Setup.exe` (`install/setup.iss`, Inno Setup 6) carries `Luma.zip` and runs `install.ps1 -ProgramFiles` from it; its uninstaller runs `install.ps1 -Remove`. Inno Setup itself only adds the entry under Installed apps, the Start menu shortcut and the uninstaller in `uninstall\`. If the script fails, setup shows its message and registers nothing. Luma is set up for the account that installs it, which must be an administrator. `install.ps1` alone still installs to `%LOCALAPPDATA%\Programs\Luma`, and copies already there keep updating there until setup moves them.

## Updates

`.github/workflows/build.yml` builds every change to `main` or `nightly`, tries installing, updating and rolling back with `tests/update.ps1`, and publishes `Luma-Setup.exe`, `Luma.zip` and `version.json` (build number, version, branch, SHA-256 of the zip) as a release: `v1.1.3` for `main`, one that is replaced each time for `nightly`. A copy follows the branch it was built from.

Versions have three numbers. The first two are in `VERSION` and are changed by hand in the pull request that deserves it: the second for something new, such as 1.1 for Luma Core, the first for a Luma that works differently. The third counts the changes merged to `main` since then (`install/version.ps1`). Nightly builds are called `1.1-nightly.92`, with the build number at the end, because the branches count differently. Releases before 1.1 were called `build-N`. The updater compares only build numbers, so a version can be named freely.

The task "Luma update" runs `install/update.ps1` every half hour, outside the shell, so a broken shell can still be replaced. It compares build numbers, checks the hash and waits for a quiet moment. Then it runs the new version's own `install.ps1 -Update`, which keeps the old files in `Luma.old`. `--exit --updating` closes the shell with exit code 7: the Windows taskbar stays hidden and the guard does not step in. If the same shell process is not up and answering 20 seconds later, `install.ps1 -Back` returns the old files and that build is skipped. The log is `%LOCALAPPDATA%\Luma\update\log.txt`.

Only administrators can write to Program Files, so for a copy there the task runs with administrator rights. The download then lies in `Luma.new` beside it, where other programs cannot swap it before it runs. Luma's own tasks stay without those rights, and may start the update task but not change it.

The builds are not signed. The hash catches a damaged download, not someone with write access to the repository: whatever is merged to `main` runs on every installed copy. The key helper is left out, because it is installed separately, while Luma Agent includes the lighting engine.

## Look

Near-black plates, a fine light edge, soft white accent, app icons in one tone. Colour is kept for information: the three gauges and the real colours of the lights. Every floating part is a `plate` in `view.hpp`. Panels that open lie on a sheet of glass: `Shell::sheet` plus `Painter::on_glass`. Windows rounds a window only at its own fixed radius of 8, so `glass.hpp` puts the blurred backdrop under the drawing as a layer cut to a radius of 24 (`Windows.UI.Composition`); where that is missing the older blur with Windows' corners remains, and without a graphics card Luma draws a plain sheet of the same shape. The theme's `radius` (12) is for everything that floats, two thirds of it for what lies on that. The pills on the bar stay fully round. Windows' own apps use Segoe Fluent line icons, others are reduced to one flat light shape (`Apps::mono`).

The last sentence holds when the icon fonts are missing. With them, an app gets the first of these: its line icon by path or ID (`app_icons.hpp`), its logo by name (`Apps::brand` and `brand_icons.hpp`, which `docs/brands.py` makes from Tabler Icons, Simple Icons and a few other sets), its own icon as one flat shape (`Apps::mono`), or the sign for programs without any.

## Lighting

Luma never talks to lights directly. It asks the lighting engine inside Luma Agent over the message-mode pipe `\\.\pipe\LightControl.v1`, which only the signed-in user on this PC can open. Every reply is the whole state, or `{"error"}`:

    {"op":"remove","id":"..."}   stop controlling a device, remove scene membership and suppress rediscovery
    {"op":"restore","id":"..."}  return one device from the removed list without taking over USB lighting
    {"op":"list"}  {"op":"scan"}  {"op":"all","on":true}
    {"op":"set","id":"...", any of LOOK, "name" "icon" "area":"all|left|right|top|bottom" "split" "flip"}
    {"op":"scene.save","name"}  {"op":"scene.apply|update|delete|open","id"}  {"op":"scene.rename","id","name"}
    {"op":"scene.light","id":"scene","light":"...", any of LOOK, "in":false}
    LOOK: "on" "brightness" "color":"#RRGGBB" "kelvin" "ambient" "effect":"|breathe|cycle|wave|candle" "palette":["#RRGGBB"] "speed"
    reply: {"devices":[{"id","name","model","icon","online","area","split","flip","look":{LOOK}}],
            "scenes":[{"id","name"}],"scene":"active id","dirty":false,"open":{"light id":{LOOK}}}  open: lights of the scene last opened

Light Control uses Govee's local LAN API (UDP, no account, no cloud). Each light needs **LAN Control** turned on once in the Govee Home phone app, and not every model offers it. Govee's own animated scenes and music modes are not reachable that way, so the effects are made in `RoomStream.cs`.

DreamView works for every light and follows the main monitor. It goes through `RoomStream.cs`: with `split`, ten colours along the light by the undocumented DreamView packets; without it, one colour about eight times a second by the documented command. `split` is on by default only for models named in the original source; for others it has to be tried. Effects share its screen capture. With `split`, an effect gives its colours from a band across the middle of its picture; effects that copy the screen get no palette while the screen has hardly any colour, and stay with their own. State is in `%LOCALAPPDATA%\GoveeDreamView\lights.json`. Tested against simulated lights only.

Somebody else at a lamp: while an effect or DreamView runs on a Govee lamp, the hub asks it every five seconds for its state (`devStatus`, and `status`, whose `pt` says whether it still takes the stream). Switched off, another plain colour, or out of the stream, twice in a row, means that Alexa, Home Assistant or the Govee app took it: the effect ends and nothing is painted over until one is started again. Measured on an H61B5: a foreign `colorwc` ends the stream mode, and shows in `devStatus` within a second; a single command sent during a stream can get lost.

### Settings

`LightSettings.cs` describes the pages behind **Settings** in the lighting panel, and the shell draws whatever rows it gets, in the same form as the settings of an effect. A new setting therefore only needs a line there. They are kept in `%LOCALAPPDATA%\GoveeDreamView\config.ini`. The engine has no window of its own any more. Settings for a keyboard or mouse only show when it is there. Support for light bars set up as a pair, the camera calibration and the options for Govee Desktop were removed on 2026-12-31.

    {"op":"setup","id":"main|keyboard|picture|color|more"}   every reply is that page: "title" "note" "settings":[...]
    {"op":"setup.set","id","values":{"key":value}}   {"op":"setup.do","id","key"[,"path"]}   presses a button; path is the file that was picked

The firewall rule needs administrator rights, so the shell starts `luma-agent.exe --firewall` for it.

### HTML effects

`ScriptHost.cs` runs effects written for SignalRGB (one HTML file with a canvas and `<meta property>` settings) in hidden WebView2 pages, using the Edge runtime that is part of Windows. Files come from `%LOCALAPPDATA%\GoveeDreamView\effects` and `Documents\WhirlwindFX\Effects`. A page gets no network, no files and no way into Light Control. It draws about 32 pictures a second, shrunk to 64x40, and `RoomStream.cs` lays the lights over that picture. At most four effects run at once. Lights go on with their effect after a restart. A page closes a few seconds after the last light leaves it, and one that hangs is closed on its own.

With `light` the settings belong to that one light: they start as a copy of the shared ones, are kept as `file|light` and drawn in a page of their own. `effect.defaults` with `light` returns it to the shared settings. At most eight pages run at once.

Available to an effect: its settings, live changes, screen colours (`engine.zone`), sound level (`engine.audio.level`) and events. Not available: the sound spectrum (`engine.audio.freq`, `density`, `width`), `engine.vision` and sensor values. `effect.info` names what a file asks for and does not get, and Luma shows it.

Events arrive over the pipe or as `POST /canvas/event` on `127.0.0.1:16034`, the address SignalRGB add-ons use. Luma leaves that address alone while SignalRGB runs. Requests from web pages are refused.

    {"op":"effects"}  {"op":"effect.info|defaults","id"[,"light"]}  {"op":"effect.set","id","values":{}[,"light"]}  {"op":"effect.favorite","id","on"}
    {"op":"effect.preset","id","name"}  {"op":"effect.import","path"}  {"op":"effect.all","id"}  {"op":"event","name","value"}
    {"op":"game","id":"effect","on":true}   LOOK "effect" also takes "html:<file>"
    {"op":"match","color":"#RRGGBB"} shows one color on all moving lights for a minute, to compare them. "set" takes "gain":[r,g,b] (0-1) and "vivid" (0-200).

### Games

`GameWatch.cs` looks every two seconds at the path of the program in front. One started from a Steam, GOG, Epic, Xbox, EA, Ubisoft or Riot library folder counts as a game until it closes. The lights that are on then show the chosen effect (`Adaptive-Gaming.html` at first) and go back afterwards. It reads the path only, never the game's memory. Games installed elsewhere are not recognised.

### Lights on USB

`UsbLights.cs` drives the SteelSeries Apex Pro TKL and Rival 5 and ASUS Aura mainboards directly. A device keeps its own lighting until it is given a look in Luma, and `{"op":"release","id"}` gives it back. While SignalRGB or OpenRGB runs, Light Control does not touch these devices. All three real devices accept every command; which LEDs light up has only been judged by eye. An addressable header cannot say what hangs on it: `Headers` in config.ini (LEDs and segments in the settings) holds the LEDs of one fan, or those of a strip as a negative number. Each fan is a ring over the whole picture, so the number of chained fans does not matter.

A Govee light does not say how many segments it has either. `GoveeModels.cs` holds the counts known by model, 10 is assumed for the rest, and the settings can change it (`segments`). A light that is new here starts out with segments. If it does not say during its first effect that it takes the stream, Luma goes on with one colour for the whole light.

A light must not blink, so its stream is begun once: the commands are repeated only until the light answers that it takes them (`RoomStream.Taken`). Between two effects it keeps the old colours until the new effect draws something, then fades over 0.6 s. When the Agent ends, the lights stay in the stream with their last colours, and after an update it goes on from there.

`OledScreen.cs` plays a GIF on the Apex Pro TKL's own screen (wired, third generation): 128x40 dots, on or off, at most 20 pictures a second, dark while the monitors are off. A GIF of another shape is stretched to the screen; the settings can show all of it with black beside it, or cut off its edges. **Lighting, Settings, Keyboard screen** and the page of the keyboard's light have the button to choose one; it is copied to `%LOCALAPPDATA%\GoveeDreamView\oled.gif`. Without one, `lightcontrol/oled.gif` plays. SteelSeries GG is not needed; while it runs, both write to that screen. Only nightly offers the GIF: `OledScreen.Offered` reads the channel in `version.json`.

Home Assistant would belong behind the same protocol.

## Known limits of the shell

- Tray icons of programs that identify themselves in an unusual way may be missing.
- No Bluetooth or Wi-Fi switching in the flyout. Those tiles open Windows Settings.
- No screen reader support yet (UI Automation). The flyout supports Tab, arrows, Enter and Esc.
- Theme and transparency changes need a restart of the shell.
- Per-monitor workspaces are not possible with Windows virtual desktops, which span all monitors.
- The lock screen has no supported way to be replaced.
- A guard process starts the shell again after a crash. After three restarts in a row, each within a minute, it brings the Windows taskbar back instead.
- Ten seconds after a switch to other monitors, such as from the desk to a TV, the shell starts Explorer again (`restart_explorer`), because Explorer often keeps the old scale and places. It waits while Explorer copies files or a fullscreen program runs. Another resolution on the same monitors does not count.
- Exclusive-fullscreen games cannot be covered by the bar or Start.

## Commands

    shell\build.cmd                          build the shell
    menu\build.cmd                           build the right-click menu
    keys\build.cmd                           build the key helper
    install\keys.ps1                         install the key helper; -Remove
    install\install.ps1                      install for the signed-in user, with a task that starts it at sign-in; -ProgramFiles, -Remove
    install\package.ps1 -Build N             pack the built parts as GitHub does; -Setup adds Luma-Setup.exe
    tests\update.ps1                         install, update and roll back; only on the build machine
    tests\live_keys.ps1                      press the Windows key on the running desktop, 25 s
    tests\live_admin_keys.ps1                elevated: the same in front of Task Manager, 20 s
    tests\new_file.ps1                       every file type under New; only on the build machine
    tests\live_menu.ps1                      right-click desktop and files, 15 s
    local\shell\luma-shell.exe               run
    local\shell\luma-shell.exe --exit        close and release the reserved space
    local\shell\luma-shell.exe --preview DIR render PNGs, no windows
    local\shell\luma-shell.exe --log FILE    record window and input events and crash positions, no titles
    py tests\lights.py                       light hub against simulated lights
    py tests\lights_ui.py                    clicks through the lighting panel off-screen
    py tests\light_settings.py               the pages behind Settings in the lighting panel
    py tests\oled.py                         GIFs turned into dots for the keyboard's screen
    cd lightcontrol; dotnet build -c Release GoveeDreamView.csproj -o ..\local\lightcontrol
