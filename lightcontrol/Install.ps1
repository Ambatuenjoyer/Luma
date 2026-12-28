$ErrorActionPreference = 'Stop'
# Run as the intended Windows user, with administrator elevation.
$identity = [Security.Principal.WindowsIdentity]::GetCurrent()
if (-not ([Security.Principal.WindowsPrincipal]$identity).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) { throw 'Open PowerShell as administrator and run this installer again.' }
$root = $PSScriptRoot
$data = Join-Path $env:LOCALAPPDATA 'GoveeDreamView'
$dest = Join-Path $env:ProgramFiles 'GoveeDreamView'
New-Item -ItemType Directory -Force $data | Out-Null
$old = Get-Process GoveeDreamView -ErrorAction SilentlyContinue
foreach ($p in $old) { try { $legacy = Join-Path (Split-Path $p.Path) 'config.ini'; if ((Test-Path $legacy) -and !(Test-Path "$data\config.ini")) { Copy-Item $legacy "$data\config.ini" } } catch {} }
if ((Test-Path "$root\config.ini") -and !(Test-Path "$data\config.ini")) { Copy-Item "$root\config.ini" "$data\config.ini" }
& dotnet build -c Release "$root\GoveeDreamView.csproj"
if ($LASTEXITCODE) { throw 'Build failed; install the .NET 8 SDK if needed.' }
& py -m venv "$data\steelseries-venv"
if ($LASTEXITCODE) { throw 'Python venv creation failed.' }
& "$data\steelseries-venv\Scripts\python.exe" -m pip install frida
if ($LASTEXITCODE) { throw 'Frida installation failed.' }
Stop-ScheduledTask -TaskName GoveeDreamView -ErrorAction SilentlyContinue
Get-Process GoveeDreamView -ErrorAction SilentlyContinue | Stop-Process -Force
New-Item -ItemType Directory -Force $dest | Out-Null
Copy-Item "$root\bin\Release\net48\*" $dest -Recurse -Force
$exe = Join-Path $dest 'GoveeDreamView.exe'
# Interactive elevated logon task: required for attaching to Engine and showing a tray icon.
$action = New-ScheduledTaskAction -Execute $exe -WorkingDirectory $dest
$trigger = New-ScheduledTaskTrigger -AtLogOn -User $identity.Name
$principal = New-ScheduledTaskPrincipal -UserId $identity.Name -LogonType Interactive -RunLevel Highest
$settings = New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries -StartWhenAvailable -ExecutionTimeLimit ([TimeSpan]::Zero) -MultipleInstances IgnoreNew
Register-ScheduledTask -TaskName GoveeDreamView -Action $action -Trigger $trigger -Principal $principal -Settings $settings -Force | Out-Null
Remove-ItemProperty 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run' -Name GoveeDreamView -ErrorAction SilentlyContinue
Start-ScheduledTask -TaskName GoveeDreamView
Write-Host "Installed: $exe`nSettings: $data"
