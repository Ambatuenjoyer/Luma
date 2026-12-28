# Enhanced experimental build

Build on Windows with a .NET SDK installed: run build.cmd. Output: bin\Release\net48\GoveeDreamView.exe. Close the original app before running. Back up your existing config.ini and copy it next to the new executable if desired. Existing Gamma settings are retained; select 0.80 in the tray to try the enhanced look.

Suggested config profiles (edit config.ini, then Reload config):

| Setting | Original-style | Enhanced | Cinematic |
|---|---:|---:|---:|
| Gamma | 2.2 | 0.8 | 1.0 |
| Exposure | 1 | 1.15 | 1.15 |
| Dominance | 0 | 0.55 | 0.3 |
| BlackThreshold | 0 | 8 | 12 |
| Saturation | 1.25 | 1.25 | 1.25 |
| Smoothing | 0.45 | 0.45 | 0.7 |
| AdaptiveSmoothing | false | true | true |
| HdrCompensation | false | false | false |

Original-style is not pixel-identical because the sampling grid is now higher resolution and aspect-aware. HDR compensation is an optional SDR midtone adjustment, not native HDR capture or tone mapping. Normalized LED zones and LAN/sleep logic are unchanged. Dominant colour uses weighted hue bins blended with the average. No Windows build or hardware test was performed.
