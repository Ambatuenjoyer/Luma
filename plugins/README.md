# Plugins

Each `.json` file here is one icon at the left of the top bar, with its own dropdown.
Luma also reads `%LOCALAPPDATA%\Luma\plugins`; a file there replaces a supplied one with the same name.
Restart Luma after a change. Up to 8 are shown, in order of file name.

    {
      "name": "Discord",
      "app": "%LOCALAPPDATA%\\Discord\\Update.exe",
      "items": [
        { "title": "Open Discord", "open": "discord://", "glyph": "E8BD" },
        { "title": "Downloads", "note": "D:", "open": "D:\\Downloads", "glyph": "E8B7" }
      ]
    }

- `app`: program the icon is taken from. The plugin is left out if it is not installed,
  unless `"only_if_installed": false`.
- `glyph`: use an icon from Segoe Fluent Icons instead, by its code.
- `items`: `open` is a program, folder, file or link; `args` and `note` are optional.
- `%PLUGINS%` in `app`, `open` and `args` stands for the folder this file lies in, for a plugin with files of its own.
- `source`: `"steam"` fills the list from your installed Steam games. No account or network is used.
  `"nexus"` shows the games from the Nexus launcher: the ones played last, the running one and whether it is being recorded.
  It takes the place of the Steam menu once Nexus has been started on this PC. "Steam menu" at the bottom of the list brings
  Steam back, "Games from Nexus" in the Steam menu changes over again.

A plugin can start programs, so only use files from people you trust.

## LibreWolf

Shown if LibreWolf is installed in Program Files. Besides opening windows it can give LibreWolf Luma's look: near-black pills
for tabs and address bar, Luma's colours for menus, settings and new tabs, and its line icons. Websites stay as they are.

![LibreWolf with Luma's look](../docs/librewolf.png)

It copies `librewolf/chrome` into your LibreWolf profile and adds two lines to its `user.js`. A `chrome` folder of your own is
kept and comes back when you take the look off. LibreWolf's theme should be "System theme". After an update of Luma,
put the look on once more to get its newest version; do that too if a LibreWolf update leaves a part looking wrong.
Removing Luma leaves the look in place, so take it off first.

- Colours and spacing are at the top of `librewolf/chrome/luma.css`.
- Portable LibreWolf: `librewolf\theme.ps1 -ProfilePath DIR`.
- Icons: Tabler Icons, MIT, see `librewolf/chrome/icons/TABLER-LICENSE.txt`.
