@echo off
rem Build the tray app. Output: bin\Release\net48\Light Control.exe.
dotnet build -c Release "%~dp0GoveeDreamView.csproj"
