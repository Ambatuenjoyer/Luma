@echo off
setlocal
cd /d "%~dp0"
for /f "usebackq tokens=*" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
call "%VS%\Common7\Tools\VsDevCmd.bat" -arch=x64 -no_logo || exit /b 1
cl /nologo /O2 /MT /EHsc /std:c++17 /utf-8 /W4 /DUNICODE /D_UNICODE Luma.cpp user32.lib shell32.lib gdi32.lib gdiplus.lib ole32.lib /link /SUBSYSTEM:WINDOWS
