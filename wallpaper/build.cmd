@echo off
setlocal
cd /d "%~dp0.."
set "PATH=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer;%PATH%"
for /f "usebackq tokens=*" %%i in (`vswhere.exe -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
call "%VS%\Common7\Tools\VsDevCmd.bat" -arch=x64 -no_logo || exit /b 1
if not exist local\wallpaper mkdir local\wallpaper
fxc /nologo /T vs_5_0 /E vs /O3 /Vn picture_vs /Fh local\wallpaper\picture_vs.h wallpaper\picture.hlsl >nul || exit /b 1
fxc /nologo /T ps_5_0 /E layers /O3 /Vn layers_ps /Fh local\wallpaper\layers_ps.h wallpaper\picture.hlsl >nul || exit /b 1
fxc /nologo /T ps_5_0 /E scene /O3 /Vn scene_ps /Fh local\wallpaper\scene_ps.h wallpaper\picture.hlsl >nul || exit /b 1
fxc /nologo /T ps_5_0 /E ps /O3 /Vn picture_ps /Fh local\wallpaper\picture_ps.h wallpaper\picture.hlsl >nul || exit /b 1
cl /nologo /O2 /MT /EHsc /std:c++20 /utf-8 /W4 /DUNICODE /D_UNICODE /DNOMINMAX /Ilocal\wallpaper wallpaper\main.cpp /Folocal\wallpaper\main.obj /Felocal\wallpaper\luma-wallpaper.exe user32.lib gdi32.lib ole32.lib d3d11.lib dxgi.lib d3dcompiler.lib dwmapi.lib windowscodecs.lib shell32.lib oleaut32.lib /link /MANIFEST:EMBED /MANIFESTINPUT:wallpaper\app.manifest /SUBSYSTEM:WINDOWS || exit /b 1
