Build on Windows with .NET SDK 8 and Inno Setup 6 installed.
Run PowerShell in this directory:
  powershell -ExecutionPolicy Bypass -File .\Build-Installer.ps1
Then run installer-output\LightControl-Setup.exe.
The wizard installs into Program Files\Light Control by default and registers an uninstaller.
Exit existing Light Control copies before installing. Existing scheduled tasks or shortcuts pointing to older copies are not migrated; update or disable them manually. Existing per-user settings in LocalAppData\GoveeDreamView are retained. The optional SteelSeries Python/Frida environment is not installed by this wizard; existing environments remain usable. The setup is unsigned.
Capture monitor is now available in the tray menu; selection is saved using the existing MonitorIndex setting. Portrait capture itself is still unsupported. Monitor indices may change after display topology changes.

Version 1.2: On x64 Windows the default is native Program Files; an existing installation path may be reused by Inno Setup. The executable is named Light Control.exe (with a space). Windows build and runtime testing are still required.
