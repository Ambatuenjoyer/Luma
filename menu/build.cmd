@echo off
setlocal
cd /d "%~dp0.."
set "PATH=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer;%PATH%"
for /f "usebackq tokens=*" %%i in (`vswhere.exe -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
call "%VS%\Common7\Tools\VsDevCmd.bat" -arch=x64 -no_logo || exit /b 1
if not exist local\menu mkdir local\menu
cl /nologo /O2 /MT /EHsc /std:c++20 /utf-8 /W4 /DUNICODE /D_UNICODE /DNOMINMAX menu\main.cpp /Folocal\menu\main.obj /Felocal\menu\luma-menu.exe user32.lib gdi32.lib gdiplus.lib msimg32.lib ole32.lib oleaut32.lib shell32.lib shlwapi.lib comctl32.lib dwmapi.lib uuid.lib uiautomationcore.lib /link /MANIFEST:EMBED /MANIFESTINPUT:wallpaper\app.manifest /SUBSYSTEM:WINDOWS || exit /b 1
