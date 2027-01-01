# Luma

**Luma is vibe coded and replaces the Windows 11 taskbar, Start menu and right-click menu with one calm, dark design, and puts your room lighting in the same place.**

![A Windows desktop with Luma: top bar, Start, taskbar, quick settings and right-click menu](docs/desktop.png)

It is for people who like how Linux desktops such as KDE Plasma, GNOME or Hyprland look and work, but want to stay on Windows with all their programs and games. Windows itself is not modified: close Luma and the normal taskbar is back.

> Early and personal: built for and tested on one PC with an ultrawide and a portrait monitor. Expect rough edges.

## What you get

| | |
|---|---|
| **Top bar** | A gear for Luma's own settings: lighting, displays, tablet and phone, analytics server, weather, updates. Workspaces, what is playing, processor and memory, sound, network, clock. An ultrawide adds the open windows, a larger music display, system graphs, the weather and your next appointment. Other monitors get Start, search, the tray and the clock |
| **Taskbar** | Simple line icons. Drag to reorder, right-click to pin or remove. Slides away while a window is open |
| **Start and search** | On the Windows key and Alt+Space: apps, recent files, power buttons. Type a request such as "find PDFs from last month over 10 MB" and choose **Ask Luma AI**, or click the sparkles in the top bar: a [language model on this PC](docs/CORE.md#ask-luma) writes the PowerShell command. What only reads runs at once, everything else waits for your Enter |
| **Panels** | Calendar with reminders, notifications, downloads, and tray icons you can drag onto the bar |
| **Right-click menu** | For the desktop, files and folders, with the real entries of Windows and your programs. Shift + right-click opens the Windows one |
| **Lighting** | Open it from the quick settings; its options are under **Lighting** in Luma's settings. Govee lamps over your own network and lights on USB: colours, effects, room scenes, and lights that follow the screen. Runs HTML effects made for SignalRGB and can switch to one while a game runs. Plays a GIF of your choice on the screen of an Apex Pro TKL keyboard |
| **Activity** | Click processor and memory in the bar, or search for **Activity**. What programs use now, the load of the PC over the day, week or month, where your time went, frame rates of your games from session to session, and a note when an app or game behaves differently from its own past. Everything stays on this PC, unless you connect a [server of your own](docs/CORE.md#luma-server) that keeps it for years. Frame rates need a right that you give once with **Allow** |
| **Tablet** | Optional: an Android app that makes a tablet a stream deck for this PC, with what is playing, the running game, your games to start and a button that wakes the PC. See [Tablet](docs/TABLET.md) |
| **LibreWolf** | Optional: a plugin gives the browser the same look. See [plugins](plugins/README.md#librewolf) |

### Calendar, notifications, downloads and tray

![The calendar, notification, download and tray panels](docs/panels.png)

### Lighting

![The lighting panels: all lights, screen colours, an effect, and a scene being edited](docs/lighting.png)

### Search

![Search results for "pa"](docs/search.png)

The pictures are drawn by Luma's own code with sample data and put on a plain backdrop. On a real desktop the glass shows your wallpaper.

## Install

You need Windows 11.

1. Download [Luma-Setup.exe](https://github.com/Ambatuenjoyer/Luma/releases/latest/download/Luma-Setup.exe). You need nothing else from the release; `Luma.zip` there is for the updater.
2. Open it. Windows may warn about it, because Luma is not signed: **More info**, then **Run anyway**.

Luma is installed in Program Files, so Windows asks for administrator rights once. Luma itself runs without them. It starts the moment you sign in and keeps the Windows taskbar hidden until you close or remove Luma. After closing it, "Luma" in the Start menu brings it back. A copy installed earlier is replaced.

**Updates come by themselves.** Luma looks for a new version every half hour and installs it once you have been away from mouse and keyboard for three minutes and nothing is in fullscreen. If the new version does not run, the one before comes back. To update right away, search for "Update Luma", which also shows the version you have. Core, Agent and the built-in lighting engine update together. The optional key helper stays separate.

Windows hides keys from ordinary programs while a program run as administrator, such as Task Manager, is in front, so there the Windows key still opens the old Start for a moment. An optional small helper prevents that. It runs with administrator rights, only acts on the Windows key, Luma's shortcuts with it and Ctrl+Esc, and keeps nothing:

```powershell
powershell -ExecutionPolicy Bypass -File install\keys.ps1
```

The script is in `Luma.zip` of the release. `install\keys.ps1 -Remove` takes the helper away again, and so does removing Luma.

To remove Luma and get the Windows taskbar back, open Settings > Apps > Installed apps, and uninstall Luma there.

### Build it yourself

See [Core and Agent](docs/CORE.md) for the Rust, .NET and Python prerequisites, the local API and activity history. You need [Visual Studio Build Tools 2022](https://visualstudio.microsoft.com/downloads/) with the C++ workload. In PowerShell, in this folder:

```powershell
install\build-services.ps1 -Test
shell\build.cmd
menu\build.cmd
powershell -ExecutionPolicy Bypass -File install\install.ps1
```

The key helper needs `keys\build.cmd` first. A copy you built yourself does not update itself, so your changes stay. It goes to `%LOCALAPPDATA%\Programs\Luma` without administrator rights, or replaces the one in Program Files if there is one. `install\install.ps1 -Remove` removes it.

Lighting runs in Luma Agent and needs "LAN Control" switched on for each light in the Govee Home app. Building that app is described in [ARCHITECTURE.md](docs/ARCHITECTURE.md).

To remove a light, open **Lighting**, select the device, and press **Remove from Luma** twice. This stops Luma control and removes its saved scene assignments. To bring back an individual device, open **Lighting → Removed lights → Restore**. Automatic discovery will skip removed devices. Your hardware stays paired with its manufacturer.

## Background services

Core and Agent start at sign-in and stay active when you close the shell. They store foreground app and game session history locally along with processor, graphics and memory load and the frame rates of games. See [Core and Agent](docs/CORE.md) for what is recorded, storage, limitations and the authenticated loopback API.

## Good to know

- Games in exclusive fullscreen cannot be covered by the bar or Start. Borderless ones can.
- Notification pop-ups are still those of Windows. Luma collects them in its panel.
- Hiding the taskbar and a few other parts rely on Windows behaviour Microsoft does not document, so a Windows update can break them. [ARCHITECTURE.md](docs/ARCHITECTURE.md) lists them.

## Licences

- `lightcontrol/`: MIT, see its `LICENSE`
- `assets/` and `plugins/librewolf/chrome/icons/`: Tabler Icons, MIT, see `assets/TABLER-LICENSE.txt`, and app logos from Simple Icons and others, see `assets/SIMPLE-ICONS-LICENSE.txt`

No licence has been chosen for the rest yet, so please ask before reusing it.
