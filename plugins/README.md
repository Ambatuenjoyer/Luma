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
- `source`: `"steam"` fills the list from your installed Steam games. No account or network is used.
  `"nexus"` shows the games from the Nexus launcher: the ones played last, the running one and whether it is being recorded.
  It takes the place of the Steam menu once Nexus has been started on this PC. "Steam menu" at the bottom of the list brings
  Steam back, "Games from Nexus" in the Steam menu changes over again.

A plugin can start programs, so only use files from people you trust.
