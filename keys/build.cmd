@echo off
setlocal
cd /d "%~dp0.."
set "PATH=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer;%PATH%"
for /f "usebackq tokens=*" %%i in (`vswhere.exe -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
call "%VS%\Common7\Tools\VsDevCmd.bat" -arch=x64 -no_logo || exit /b 1
if not exist local\keys mkdir local\keys
cl /nologo /O2 /MT /EHsc /std:c++20 /utf-8 /W4 /DUNICODE /D_UNICODE /DNOMINMAX keys\main.cpp /Folocal\keys\main.obj /Felocal\keys\luma-keys.exe user32.lib advapi32.lib /link /SUBSYSTEM:WINDOWS || exit /b 1
