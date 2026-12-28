# Luma

**Luma is vibe coded and replaces the Windows 11 taskbar, Start menu and right-click menu with one calm, dark design, and puts your room lighting in the same place.**

![A Windows desktop with Luma: top bar, Start, taskbar, quick settings and right-click menu](docs/desktop.png)

It is for people who like how Linux desktops such as KDE Plasma, GNOME or Hyprland look and work, but want to stay on Windows with all their programs and games. Windows itself is not modified: close Luma and the normal taskbar is back.

> Early and personal: built for and tested on one PC with an ultrawide and a portrait monitor. Expect rough edges.

## What you get

| | |
|---|---|
| **Top bar** | Workspaces, what is playing, processor and memory, sound, network, clock. An ultrawide adds the open windows, music buttons and your next appointment. Other monitors get Start, search, the tray and the clock |
| **Taskbar** | Simple line icons. Drag to reorder, right-click to pin or remove. Slides away while a window is open |
| **Start and search** | On the Windows key and Alt+Space: apps, recent files, power buttons |
| **Panels** | Calendar with reminders, notifications, downloads, and tray icons you can drag onto the bar |
| **Right-click menu** | For the desktop, files and folders, with the real entries of Windows and your programs. Shift + right-click opens the Windows one |
| **Lighting** | Govee lights over your own network: colours, effects, room scenes, and lights that follow the screen. Runs HTML effects made for SignalRGB and can switch to one while a game runs |
| **Wallpaper depth** | Optional: your wallpaper moves slightly with the pointer, near parts more than far ones |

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

**Updates come by themselves.** Luma looks for a new version every half hour and installs it once you have been away from mouse and keyboard for three minutes and nothing is in fullscreen. If the new version does not run, the one before comes back. To update right away, search for "Update Luma". The key helper below, Light Control and its lights are not updated this way.

Windows hides keys from ordinary programs while a program run as administrator, such as Task Manager, is in front, so there the Windows key still opens the old Start for a moment. An optional small helper prevents that. It runs with administrator rights, only acts on the Windows key, Luma's shortcuts with it and Ctrl+Esc, and keeps nothing:

```powershell
powershell -ExecutionPolicy Bypass -File install\keys.ps1
```

The script is in `Luma.zip` of the release. `install\keys.ps1 -Remove` takes the helper away again, and so does removing Luma.

To remove Luma and get the Windows taskbar back, open Settings > Apps > Installed apps, and uninstall Luma there.

### File Explorer and Settings (optional)

Luma can give the real File Explorer and Windows Settings a matching dark look. This needs [Windhawk](https://windhawk.net), a separate free program that changes other programs while they run:

1. Install Windhawk, and in it **Windows 11 File Explorer Styler** and **Windows 11 Settings Styler**.
2. Run `powershell -ExecutionPolicy Bypass -File install\windows-look.ps1`. The script is in `Luma.zip` of the release. With `-Remove` it puts the earlier settings of both back.

Explorer's file list and sidebar keep the fonts and spacing of Windows. A Windows update can break the look until Windhawk catches up; switching both off in Windhawk brings the normal windows back.

### Build it yourself

You need [Visual Studio Build Tools 2022](https://visualstudio.microsoft.com/downloads/) with the C++ workload. In PowerShell, in this folder:

```powershell
shell\build.cmd
menu\build.cmd
powershell -ExecutionPolicy Bypass -File install\install.ps1
```

The key helper needs `keys\build.cmd` first. A copy you built yourself does not update itself, so your changes stay. It goes to `%LOCALAPPDATA%\Programs\Luma` without administrator rights, or replaces the one in Program Files if there is one. `install\install.ps1 -Remove` removes it.

Lighting needs the bundled Light Control app and "LAN Control" switched on for each light in the Govee Home app. Building that app and the wallpaper part is described in [ARCHITECTURE.md](docs/ARCHITECTURE.md).

## Good to know

- Games in exclusive fullscreen cannot be covered by the bar or Start. Borderless ones can.
- Notification pop-ups are still those of Windows. Luma collects them in its panel.
- Hiding the taskbar and a few other parts rely on Windows behaviour Microsoft does not document, so a Windows update can break them. [ARCHITECTURE.md](docs/ARCHITECTURE.md) lists them.

## Licences

- `lightcontrol/`: MIT, see its `LICENSE`
- `assets/`: Tabler Icons, MIT, see `assets/TABLER-LICENSE.txt`

No licence has been chosen for the rest yet, so please ask before reusing it.
