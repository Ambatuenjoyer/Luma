@echo off
setlocal
cd /d "%~dp0.."
set "PATH=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer;%PATH%"
for /f "usebackq tokens=*" %%i in (`vswhere.exe -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
call "%VS%\Common7\Tools\VsDevCmd.bat" -arch=x64 -no_logo || exit /b 1
if not defined OUT set OUT=local\shell\luma-shell.exe
if not exist local\shell mkdir local\shell
copy /y assets\simple-icons.ttf local\shell >nul || exit /b 1
copy /y assets\tabler-icons-300.ttf local\shell >nul || exit /b 1
cl /nologo /bigobj /O2 /Zi /MT /EHsc /std:c++20 /utf-8 /W4 /DUNICODE /D_UNICODE /DNOMINMAX shell\main.cpp /Folocal\shell\main.obj /Fdlocal\shell\main.pdb /Fe%OUT% windowsapp.lib user32.lib gdi32.lib shell32.lib advapi32.lib ole32.lib d2d1.lib dwrite.lib d3d11.lib dxgi.lib dcomp.lib dwmapi.lib shcore.lib comctl32.lib propsys.lib powrprof.lib windowscodecs.lib comdlg32.lib bthprops.lib shlwapi.lib gdiplus.lib msimg32.lib pdh.lib winhttp.lib crypt32.lib /link /MAP:local\shell\luma-shell.map /DEBUG /OPT:REF /OPT:ICF /PDB:local\shell\luma-shell.pdb /SUBSYSTEM:WINDOWS || exit /b 1
