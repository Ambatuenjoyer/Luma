# Luma architecture

State of the project on 2026-12-28. Update this file when a component changes category.

## What each part really is

| Part | Category | Notes |
|---|---|---|
| `shell/` top bar | Own window, integrated | Registered AppBar (documented). Reserves work area, so maximized windows respect it. Not an overlay, not inside Explorer. |
| `shell/` quick settings | Own window | Separate Direct2D cards. |
| Glass | **Undocumented** | `SetWindowCompositionAttribute` in `blur()`, because the documented backdrop is only drawn behind active windows. Falls back to the documented one. |
| Tray icons (`tray.hpp`) | **Undocumented** | A hidden `Shell_TrayWnd` of Luma's own reads what programs send and passes everything on to Explorer. |
| Windows' own Start | Replaced after it opens | It still answers Ctrl+Esc and the key in front of programs run as administrator. Luma sees it come to the front, closes it and opens its own. |
| Right-click menu (`menu/`) | Own program | Documented low-level mouse hook and shell interfaces. Shift + right-click opens Microsoft's. A click handed back to Windows is noted with its reason in `%LOCALAPPDATA%\Luma\menu.txt`. |
| Wallpaper (`wallpaper/`) | Own program, **undocumented** place | Its window lies behind the desktop icons, inside Explorer's `Progman`. It reads the picture set in Windows and follows changes; the setting itself stays untouched. The depth of a picture lies in `%LOCALAPPDATA%\Luma\wallpaper`. `wallpaper/photo.py` makes it for mountain photos with a forest in front; without one, lower counts as nearer. |
| Workspace list and switching | Undocumented | Windows has no public API for this. Reads Explorer's registry state and sends Ctrl+Win+Arrow. Isolated in `Desktops` in `shell/system.hpp`. |
| Start (`Search` in `main.cpp`) | Own window | Pinned and all apps, recent files, search, session buttons. Pins are in `%LOCALAPPDATA%\Luma\start.txt`; Windows has no public API to read its own Start pins. |
| Windows key, Win+S, Win+N, Win+A | Own, with `--dock` | Documented low-level keyboard hook (`WinKey` in `panels.hpp`). It compares key codes and stores nothing. While a program run as administrator is in front, Windows does not pass it keys, so Microsoft's Start opens there. `--keep-windows-key` turns it off. |
| Styled taskbar, Start, notification center, quick settings, classic menus, File Explorer | **Third-party Windhawk mods, lab guest only** | Unmodified GPL-3.0 sources, pinned by commit and SHA-256 in `style/build.ps1`. Luma supplies only their settings, generated from a theme. They need Windhawk running and can break with any Windows update. |
| `native/visual.hpp` taskbar fork | Superseded in the lab | Two taskbar stylers cannot share Explorer, so the style install turns it off. `vm/test-style.ps1 -Undo` turns it back on. |
| `--dock` in `shell/` | Own window, opt-in, tested in the VM | **Hides** the Windows taskbar (it belongs to Explorer and cannot be removed) and restores it on exit. The dock takes no screen space: it leaves while a window is open on its monitor and returns when the pointer touches the bottom edge. |
| `shell/` search | Own window, own app and settings list | Alt+Space or the bar. Files come from the Windows Search index through its documented OLE DB provider, so unindexed files are not found. Win+S and Start still open Microsoft's search. |
| `shell/` volume pop-up | Own window | Luma registers the volume keys while it runs, which also stops the Windows pop-up. |
| Now playing | Documented Windows media controls | Any player that reports to Windows. Shown in the bar and the panel. |
| Clipboard and screenshot buttons | Windows UI, triggered | Luma sends Win+V and Win+Shift+S. |
| Notifications | Own panel, documented `UserNotificationListener` | Lists, opens and clears what Windows keeps. Microsoft documents it for packaged apps; it works here without one, but a Windows update could end that. Opening one starts its app, not the exact message. The banners themselves are still Windows' own. |
| Calendar | Own window and entries | Entries live in `%LOCALAPPDATA%\Luma\calendar.json`. No link to Outlook or Google. |
| Downloads | Own panel | Newest files in the Downloads folder, updated by folder change events. Size so far, no percentage: browsers do not share the total. |
| Plugins (`plugins/*.json`) | Own | See `plugins/README.md`. The Steam one reads Steam's local library files. |
| `lightcontrol/` | Light Control 1.2 (MIT) plus `LightHub.cs`, `LumaPipe.cs` | Installed on the main PC by `install/light-control.ps1` (elevated, `-Undo` restores the old program). |
| `src/` luma-core | Own, independent | Theme validation, rollback and safe mode. |
| `runtime/`, `src/runtime.rs` | **Parked, incomplete** | Loads `visual.hpp` without Windhawk through `InitializeXamlDiagnosticsEx`. See below. |
| `Luma.cpp` | Superseded | First GDI+ bar. Replaced by `shell/`, kept for reference. |
| Host taskbar | StartAllBack | The main PC does not run the stock Windows 11 taskbar, so XAML taskbar styling cannot apply there while it is installed. |

## Shell structure

- `canvas.hpp`: design system. Theme tokens and every drawing primitive. New surfaces must draw through it.
- `view.hpp`: layout, drawn purely from a `Model`. No Windows calls, so `--preview` shows what the live windows draw.
- `system.hpp`: data sources. Audio, network and workspaces are event driven. CPU and memory are sampled every 2 s, and not at all when every bar is behind a fullscreen app.
- `panels.hpp`: notifications, downloads, calendar entries, plugins and the Windows key.
- `main.cpp`: windows, input, AppBar, animation and lifecycle.

Themes come from `local/state.json`, written by `luma-core stage themes/<name>.json`. The shell reads it at startup.

## Look

Near-black plates, a fine light edge, soft white accent, app icons in one tone. Colour is kept for information: the three gauges and the real colours of the lights. Every floating part is a `plate` in `view.hpp`. Panels that open lie on a sheet of glass: `Shell::sheet` plus `Painter::on_glass`. With a graphics card Windows blurs it and rounds it at its own fixed radius; without one Luma draws a plain rounded sheet. Windows' own apps use Segoe Fluent line icons, others are reduced to one flat light shape (`Apps::mono`).

## Lighting

Luma never talks to lights directly. It asks Light Control over the message-mode pipe `\\.\pipe\LightControl.v1`, which only the signed-in user on this PC can open. Every reply is the whole state, or `{"error"}`:

    {"op":"list"}  {"op":"scan"}  {"op":"all","on":true}
    {"op":"set","id":"...", any of LOOK, "name" "icon" "area":"all|left|right|top|bottom" "split" "flip"}
    {"op":"scene.save","name"}  {"op":"scene.apply|update|delete|open","id"}  {"op":"scene.rename","id","name"}
    {"op":"scene.light","id":"scene","light":"...", any of LOOK, "in":false}
    LOOK: "on" "brightness" "color":"#RRGGBB" "kelvin" "ambient" "effect":"|breathe|cycle|wave|candle" "palette":["#RRGGBB"] "speed"
    reply: {"devices":[{"id","name","model","icon","online","area","split","flip","tuned","look":{LOOK}}],
            "scenes":[{"id","name"}],"scene":"active id","dirty":false,"open":{"light id":{LOOK}}}  open: lights of the scene last opened

Light Control uses Govee's local LAN API (UDP, no account, no cloud). Each light needs **LAN Control** turned on once in the Govee Home phone app, and not every model offers it. Govee's own animated scenes and music modes are not reachable that way, so the effects are made in `RoomStream.cs`.

DreamView works for every light. The bars Light Control is set up for (`tuned`) keep their own calibrated stream in `Program.cs`. All others go through `RoomStream.cs`: with `split`, ten colours along the light by the undocumented DreamView packets; without it, one colour about eight times a second by the documented command. `split` is on by default only for models named in the original source; for others it has to be tried. Both streams share one screen capture. State is in `%LOCALAPPDATA%\GoveeDreamView\lights.json`. Tested against simulated lights only.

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

`UsbLights.cs` drives the SteelSeries Apex Pro TKL and Rival 5 and ASUS Aura mainboards directly. A device keeps its own lighting until it is given a look in Luma, and `{"op":"release","id"}` gives it back. While SignalRGB or OpenRGB runs, Light Control does not touch these devices. All three real devices accept every command; which LEDs light up has only been judged by eye.

Home Assistant would belong behind the same protocol.

## Parked: replacing Windhawk

Attach, restore and re-attach pass against a stand-in XAML process. The supervisor test `supervisor_recovers_then_enters_safe_mode` **fails**. It has never run against a real Explorer, and its gate refuses any PC other than the lab guest. The Windhawk route remains in use.

Reuse limits: Windhawk's general function hooking is not reproduced. Moving parts inside Microsoft's taskbar, such as making it a detached floating dock, may need it.

## Known limits of the shell

- Tray icons of programs that identify themselves in an unusual way may be missing.
- No Bluetooth, Wi-Fi or output-device switching in the flyout. Those tiles open Windows Settings.
- No screen reader support yet (UI Automation). The flyout supports Tab, arrows, Enter and Esc.
- Theme and transparency changes need a restart of the shell.
- Per-monitor workspaces are not possible with Windows virtual desktops, which span all monitors.
- The lock screen has no supported way to be replaced.
- A guard process brings the Windows taskbar back if the shell crashes, but does not restart the shell.
- Exclusive-fullscreen games cannot be covered by the bar or Start.

## Commands

    shell\build.cmd                          build the shell
    menu\build.cmd                           build the right-click menu
    install\install.ps1                      install for the signed-in user, with autostart; -Wallpaper, -NoWallpaper, -Remove
    tests\live_keys.ps1                      press the Windows key on the running desktop, 25 s
    tests\live_menu.ps1                      right-click desktop and files, 15 s
    local\shell\luma-shell.exe               run
    local\shell\luma-shell.exe --exit        close and release the reserved space
    local\shell\luma-shell.exe --preview DIR render PNGs, no windows
    local\shell\luma-shell.exe --log FILE    record window and input events and crash positions, no titles
    py tests\lights.py                       light hub against simulated lights
    py tests\lights_ui.py                    clicks through the lighting panel off-screen
    cd lightcontrol; dotnet build -c Release GoveeDreamView.csproj -o ..\local\lightcontrol
    style\build.ps1                          compile the mods and generate their settings
    vm\test-style.ps1                        elevated: install bar and styles in the lab guest, test them
    vm\test-style.ps1 -BarOnly               elevated: keep the styles, test only bar, dock, panel and search
    vm\test-style.ps1 -Undo                  elevated: remove the styles, restore the earlier mods
    vm\test-shell.ps1                        elevated: test only the bar

## Before any use on the main PC

- The m417z stylers' theme option sends the chosen theme's name to a GitHub address about once a day when online. The lab guest is offline.
- Folder-content animations in File Explorer need Microsoft symbol files, which the guest does not have. Not included.
- StartAllBack replaces the taskbar there, so the taskbar mods cannot apply. Luma's own dock does not depend on them.
