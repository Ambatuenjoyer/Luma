# Installs, updates and rolls back the built Luma for real, without the network. Changes the PC it runs on:
# made for the throwaway Windows machine of .github/workflows/build.yml.
$ErrorActionPreference='Stop'
if(!$env:CI){throw 'This replaces the installed Luma. Only for the build machine.'}
$repo=Split-Path $PSScriptRoot;$t="$env:TEMP\luma-update-test";$to="$env:LOCALAPPDATA\Programs\Luma";$log="$env:LOCALAPPDATA\Luma\update\log.txt"
if(Test-Path $t){Remove-Item $t -Recurse}
$ps='powershell.exe','-NoProfile','-ExecutionPolicy','Bypass','-File'
function Pack($n){& $ps[0] $ps[1..4] "$repo\install\package.ps1" -Build $n -To "$t\$n"|Out-Host}
function Update($n){& $ps[0] $ps[1..4] "$to\update.ps1" -Now -Source "$t\$n"|Out-Host}
function Check($what,$ok){if($ok){"ok    $what"}else{if(Test-Path $log){Get-Content $log|Out-Host};Get-Process luma* -ErrorAction SilentlyContinue|Out-Host;throw "FAILED $what"}}
function Build{(Get-Content "$to\version.json" -Raw|ConvertFrom-Json).build}
function Runs{@(Get-Process luma-shell -ErrorAction SilentlyContinue).Count -ge 1}
function Hidden{$null -ne (Get-ItemProperty HKCU:\Software\Luma -ErrorAction SilentlyContinue).TaskbarState}

Pack 1;Pack 2;Pack 3
Expand-Archive "$t\1\Luma.zip" "$t\first"
& $ps[0] $ps[1..4] "$t\first\install\install.ps1"|Out-Host
Check 'build 1 is installed' ((Build) -eq 1)
Check 'Luma runs' (Runs)
Check 'the taskbar is hidden' (Hidden)
Check 'the update task is there' (Get-ScheduledTask 'Luma update')

Update 1
Check 'the same build changes nothing' ((Build) -eq 1)

$v=Get-Content "$t\2\version.json" -Raw|ConvertFrom-Json;$right=$v.sha256
$v.sha256='0'*64;$v|ConvertTo-Json|Set-Content "$t\2\version.json"
Update 2
Check 'a damaged download is refused' ((Build) -eq 1 -and (Runs))

$v.sha256=$right;$v|ConvertTo-Json|Set-Content "$t\2\version.json"
$before=@(Get-Process luma-shell).Id
Update 2
Check 'build 2 is installed' ((Build) -eq 2)
Check 'Luma was restarted' ((Runs) -and !@(Get-Process luma-shell|Where-Object{$_.Id -in $before}).Count)
Check 'the taskbar stayed hidden' (Hidden)

# Build 3 has a shell that ends at once.
Expand-Archive "$t\3\Luma.zip" "$t\bad"
Copy-Item "$env:SystemRoot\System32\whoami.exe" "$t\bad\local\shell\luma-shell.exe" -Force
Remove-Item "$t\3\Luma.zip";Compress-Archive "$t\bad\*" "$t\3\Luma.zip"
$v=Get-Content "$t\3\version.json" -Raw|ConvertFrom-Json
$v.sha256=(Get-FileHash "$t\3\Luma.zip").Hash;$v|ConvertTo-Json|Set-Content "$t\3\version.json"
Update 3
Check 'a version that does not run is taken back' ((Build) -eq 2 -and (Runs))
Check 'and is not tried again' ((Get-Content "$env:LOCALAPPDATA\Luma\update\skip.txt") -eq '3')

# Through the task, as on a real PC. It asks GitHub, where build 2 may or may not be the newest, so only that it ran counts.
$lines=@(Get-Content $log).Count
Start-ScheduledTask 'Luma update'
for($i=0;$i -lt 30 -and (Get-ScheduledTask 'Luma update').State -ne 'Running';$i++){Start-Sleep -Milliseconds 200}
for($i=0;$i -lt 60 -and (Get-ScheduledTask 'Luma update').State -eq 'Running';$i++){Start-Sleep 1}
$r=(Get-ScheduledTaskInfo 'Luma update').LastTaskResult
"The task ended with $r";Get-Content $log|Select-Object -Skip $lines|Out-Host

& $ps[0] $ps[1..4] "$to\install.ps1" -Remove|Out-Host
Check 'Luma is removed' (!(Runs) -and !(Test-Path $to) -and !(Hidden))
Check 'and so is the update task' (!(Get-ScheduledTask 'Luma update' -ErrorAction SilentlyContinue))
