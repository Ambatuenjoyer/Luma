@echo off
setlocal
cd /d "%~dp0.."
for /f "usebackq tokens=*" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
call "%VS%\Common7\Tools\VsDevCmd.bat" -arch=x64 -no_logo || exit /b 1
if not exist local\runtime mkdir local\runtime
set FLAGS=/nologo /O2 /MT /EHsc /std:c++20 /utf-8 /W4 /DUNICODE /D_UNICODE /DNOMINMAX
cl %FLAGS% /LD runtime\tap.cpp /Folocal\runtime\tap.obj /Felocal\runtime\luma-tap.dll windowsapp.lib advapi32.lib user32.lib oleaut32.lib /link /DEF:runtime\tap.def || exit /b 1
cl %FLAGS% runtime\target.cpp /Folocal\runtime\target.obj /Felocal\runtime\luma-xaml-target.exe windowsapp.lib user32.lib /link /manifest:embed /manifestinput:native\test.manifest || exit /b 1
