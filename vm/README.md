# Luma Ember • isolated Windows 11 lab

This archive contains source, not a host installer. No precompiled shell code. Use only a disposable VM with a checkpoint and a separate recovery login. Never rename a real PC for this test.

## Scope

The original C++/WinRT module in visual.hpp uses the taskbar XAML visual tree. It targets the background rectangle only beneath the taskbar background and the running indicator only beneath the task list panel. It supplies a translucent deep violet surface and a cyan-to-peach mark. The native panel keeps ownership of button layout, animation state, focus, previews, grouping, and input. This first experiment does not reposition anything, implement blur, inject a dock, or alter Start. No separate Luma executable runs at login.

The complete derivative translation unit is luma-ember-taskbar-lab.wh.cpp. The standalone headers are for review. The generated copy already embeds them. Its upstream host is m417z Windows 11 Taskbar Styler 1.11.2, GPL v3, from https://github.com/ramensoftware/windhawk-mods/blob/main/mods/windows-11-taskbar-styler.wh.cpp
Original SHA256 91FF9039DFB79DD0C838DDAB448329C7C5A8FEA48919F3E6363387D3E2380E23. This fork changes the identifier, metadata, initialization gate and XAML add, remove and shutdown callbacks. Retain the source and COPYING.txt. Upstream theme selectors are inherited. Leave them empty. Do not layer a second taskbar styler on top.

## Trial checklist

1. Use a disposable x64 Windows 11 Pro 26300.10253 guest named LUMA-XAML-LAB. The name is an allowlist, not proof of isolation. Verify the hypervisor independently. No StartAllBack, ExplorerPatcher, other taskbar mods or host profile sharing. Take a powered-off checkpoint before Windhawk. Record explorer.exe and Taskbar.View.dll file versions, taskbar position and scale. Compare Explorer with 10.0.26100.10068. Stop on mismatch.
2. Check SHA256SUMS.txt. Inspect the complete source. Use the guest Windhawk editor to compile the .wh.cpp as a new local mod. Do not install the upstream mod separately. Record compiler version and diagnostics. Do not proceed on any error. The full Windhawk build has not yet been verified.
3. Before enabling, capture an unmodified screenshot and five minutes of idle CPU, GPU, private bytes and disk activity. If guest Settings offers top placement use that separately and keep the same placement in both samples. No registry position hacks. Enable only the lab source. Visually confirm the background and indicators. No change is a failed test, even when compilation succeeds.
4. Check light/dark, transparency off, high contrast, native active state, grouped previews, drag, keyboard navigation, badges, tray, Start, auto-hide, fullscreen, sleep, Explorer restart and display reconnect. Test a 5120 × 1440 primary with a portrait display at negative X and different DPI where possible. Record unsupported cases. On a contrast change disable the mod before testing high contrast. Live preference subscriptions are pending.
5. Disable the mod. Compare original brush, indicator shape and taskbar behavior with the baseline. Verify disable, re-enable and removal across ten cycles. If the shell hangs, stop the guest and revert its checkpoint from the hypervisor. Never rely on the mod to recover a hung Explorer.
6. Compare equal-length idle measurements and repeatable interactions with the mod off and on. Record additional CPU, GPU, memory, frame-time percentiles and failures. VM results cannot certify G9 refresh, HDR, gaming or anti-cheat compatibility. No host deployment is authorized.

## Development checks

The standalone test uses actual Windows.UI.Xaml Rectangle objects in its own process. It does not create an Explorer taskbar. To rebuild that test, place test.cpp, test.manifest, visual.hpp and lab.hpp in native and theme.hpp in sibling local. Build with MSVC C++20 and the Windows SDK, link windowsapp.lib advapi32.lib user32.lib and embed the manifest. The test only checks isolated property behavior and selection logic. Shell discovery, unload ordering, clipping, appearance and performance remain guest tests.
