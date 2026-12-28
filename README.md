# Luma

A desktop shell for Windows 11 in C++20 and Direct2D: a glass top bar, taskbar, Start, search, right-click menu and lighting panel with one dark, high-contrast look. Early and personal: built for and tested on one PC.

- **Top bar** with workspaces, media, system gauges, clock, notifications, calendar, downloads, tray icons and small app plugins
- **Taskbar** with line icons. Drag to reorder, right-click to pin. It slides away while a window is open
- **Start and search** on the Windows key and Alt+Space
- **Right-click menu** for the desktop and files, with the real entries of Windows and installed programs
- **Lighting** for Govee lights over their local network interface, through the bundled Light Control
- **Depth for your wallpaper**: the picture set in Windows moves slightly with the pointer, near parts more than far ones, across several monitors

Luma changes no Windows files and needs no administrator rights. It hides the Windows taskbar while it runs and brings it back when it closes.

## Build and install

Needs Windows 11 and Visual Studio Build Tools 2022 with the C++ workload.

    shell\build.cmd
    menu\build.cmd
    powershell -ExecutionPolicy Bypass -File install\install.ps1
    powershell -ExecutionPolicy Bypass -File install\install.ps1 -Remove

The wallpaper and Light Control are optional; see [ARCHITECTURE.md](ARCHITECTURE.md) for those, for what relies on undocumented Windows behaviour, and for known limits.

## Licences of included parts

- `lightcontrol/`: MIT, see its `LICENSE`
- `assets/`: Tabler Icons, MIT, see `assets/TABLER-LICENSE.txt`

No licence has been chosen for the rest yet.
