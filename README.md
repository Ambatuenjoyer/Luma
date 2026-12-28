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

There is no ready-made download yet, so you build it yourself. You need Windows 11 and [Visual Studio Build Tools 2022](https://visualstudio.microsoft.com/downloads/) with the C++ workload. In PowerShell, in this folder:

```powershell
shell\build.cmd
menu\build.cmd
powershell -ExecutionPolicy Bypass -File install\install.ps1
```

Luma then starts with Windows. It needs no administrator rights.

Windows hides keys from ordinary programs while a program run as administrator, such as Task Manager, is in front, so there the Windows key still opens the old Start for a moment. An optional small helper prevents that. It runs with administrator rights, only acts on the Windows key, Luma's shortcuts with it and Ctrl+Esc, and keeps nothing:

```powershell
keys\build.cmd
install\keys.ps1
```

`install\keys.ps1 -Remove` takes it away again.

To remove it and get the Windows taskbar back:

```powershell
powershell -ExecutionPolicy Bypass -File install\install.ps1 -Remove
```

Lighting needs the bundled Light Control app and "LAN Control" switched on for each light in the Govee Home app. Building that app and the wallpaper part is described in [ARCHITECTURE.md](docs/ARCHITECTURE.md).

## Good to know

- Games in exclusive fullscreen cannot be covered by the bar or Start. Borderless ones can.
- Notification pop-ups are still those of Windows. Luma collects them in its panel.
- Hiding the taskbar and a few other parts rely on Windows behaviour Microsoft does not document, so a Windows update can break them. [ARCHITECTURE.md](docs/ARCHITECTURE.md) lists them.

## Licences

- `lightcontrol/`: MIT, see its `LICENSE`
- `assets/`: Tabler Icons, MIT, see `assets/TABLER-LICENSE.txt`

No licence has been chosen for the rest yet, so please ask before reusing it.
