# Installs, updates and rolls back the built Luma for real, without the network. Changes the PC it runs on:
# made for the throwaway Windows machine of .github/workflows/build.yml.
$ErrorActionPreference='Stop'
if(!$env:CI){throw 'This replaces the installed Luma. Only for the build machine.'}
$repo=Split-Path $PSScriptRoot;$t="$env:TEMP\luma-update-test";$to="$env:LOCALAPPDATA\Programs\Luma";$log="$env:LOCALAPPDATA\Luma\update\log.txt"
if(Test-Path $t){Remove-Item $t -Recurse}
$ps='powershell.exe','-NoProfile','-ExecutionPolicy','Bypass','-File'
function Pack($n){& $ps[0] $ps[1..4] "$repo\install\package.ps1" -Build $n -To "$t\$n" $args|Out-Host}
# Luma's own task first looks for updates five minutes after an install and then waits for a quiet moment. An update started here
# meanwhile would end at once without doing anything, so the task is off except where it is tested.
function Update($n){Disable-ScheduledTask 'Luma update'|Out-Null;& $ps[0] $ps[1..4] "$to\update.ps1" -Now -Source "$t\$n"|Out-Host}
function Check($what,$ok){if($ok){"ok    $what"}else{if(Test-Path $log){Get-Content $log|Out-Host};Get-Process luma* -ErrorAction SilentlyContinue|Out-Host;throw "FAILED $what"}}
function Build{(Get-Content "$to\version.json" -Raw|ConvertFrom-Json).build}
function Runs{@(Get-Process luma-shell -ErrorAction SilentlyContinue).Count -ge 1}
function Hidden{$null -ne (Get-ItemProperty HKCU:\Software\Luma -ErrorAction SilentlyContinue).TaskbarState}

Check 'this commit has a version' ((& "$repo\install\version.ps1") -match '^\d+\.\d+\.\d+$')
Check 'nightly has its own name' ((& "$repo\install\version.ps1" -Nightly 92) -match '^\d+\.\d+-nightly\.92$')
Pack 1;Pack 2;Pack 3
Expand-Archive "$t\1\Luma.zip" "$t\first"
& $ps[0] $ps[1..4] "$t\first\install\install.ps1"|Out-Host
Check 'build 1 is installed' ((Build) -eq 1)
Check 'Luma runs' (Runs)
Disable-ScheduledTask 'Luma update'|Out-Null
& "$repo\tests\core.ps1"
Add-Type -AssemblyName System.Security
$coreKey=[Security.Cryptography.ProtectedData]::Unprotect([IO.File]::ReadAllBytes("$env:LOCALAPPDATA\Luma\core\owner.dpapi"),$null,'CurrentUser')
$coreHeaders=@{Authorization='Bearer '+[Text.Encoding]::UTF8.GetString($coreKey)}
$ownerHash=(Get-FileHash "$env:LOCALAPPDATA\Luma\core\owner.dpapi").Hash
Check 'the files of the plugins are there' (Test-Path "$to\shell\plugins\librewolf\chrome\icons\back.svg")
Check 'the taskbar is hidden' (Hidden)
Check 'the update task is there' (Get-ScheduledTask 'Luma update')

Update 1
Check 'the same build changes nothing' ((Build) -eq 1)

$v=Get-Content "$t\2\version.json" -Raw|ConvertFrom-Json;$right=$v.sha256
$v.sha256='0'*64;$v|ConvertTo-Json|Set-Content "$t\2\version.json"
Update 2
Check 'a damaged download is refused' ((Build) -eq 1 -and (Runs))

$v.sha256=$right;$v|ConvertTo-Json|Set-Content "$t\2\version.json"
# Stands in for the wallpaper part that earlier versions had.
New-Item -ItemType Directory "$to\wallpaper"|Out-Null
Add-Type -OutputType WindowsApplication -OutputAssembly "$to\wallpaper\luma-wallpaper.exe" -TypeDefinition 'static class W{static void Main(string[] a){if(a.Length==0||a[0]!="--exit")System.Threading.Thread.Sleep(-1);}}'
Register-ScheduledTask 'Luma wallpaper' -Action (New-ScheduledTaskAction "$to\wallpaper\luma-wallpaper.exe" '--windows')|Out-Null
Start-ScheduledTask 'Luma wallpaper';Start-Sleep 2
Check 'the old wallpaper part runs' (Get-Process luma-wallpaper -ErrorAction SilentlyContinue)
$before=@(Get-Process luma-shell).Id
Update 2
Check 'the wallpaper part is gone' (!(Get-Process luma-wallpaper -ErrorAction SilentlyContinue) -and !(Test-Path "$to\wallpaper") -and !(Get-ScheduledTask 'Luma wallpaper' -ErrorAction SilentlyContinue))
Check 'Core settings survive updates' ((Get-FileHash "$env:LOCALAPPDATA\Luma\core\owner.dpapi").Hash -eq $ownerHash)
Check 'module settings survive update' ((Invoke-RestMethod 'http://127.0.0.1:17643/v1/settings' -Headers $coreHeaders).output_interval_secs -eq 20)
Check 'build 2 is installed' ((Build) -eq 2)
Check 'Luma was restarted' ((Runs) -and !@(Get-Process luma-shell|Where-Object{$_.Id -in $before}).Count)
Check 'the taskbar stayed hidden' (Hidden)

# Gives a build a shell that ends at once.
function Break-Build($n){
 Expand-Archive "$t\$n\Luma.zip" "$t\bad$n"
 Copy-Item "$env:SystemRoot\System32\whoami.exe" "$t\bad$n\local\shell\luma-shell.exe" -Force
 Remove-Item "$t\$n\Luma.zip";Compress-Archive "$t\bad$n\*" "$t\$n\Luma.zip"
 $v=Get-Content "$t\$n\version.json" -Raw|ConvertFrom-Json
 $v.sha256=(Get-FileHash "$t\$n\Luma.zip").Hash;$v|ConvertTo-Json|Set-Content "$t\$n\version.json"
}
Break-Build 3
Update 3
Check 'a version that does not run is taken back' ((Build) -eq 2 -and (Runs))
Check 'and is not tried again' ((Get-Content "$env:LOCALAPPDATA\Luma\update\skip.txt") -eq '3')

# Through the task, as on a real PC. It asks GitHub, where build 2 may or may not be the newest, so only that it ran counts.
$lines=@(Get-Content $log).Count
# Asked for, as from the search: otherwise it waits for a quiet moment and may install in the middle of the setup below.
New-Item "$env:LOCALAPPDATA\Luma\update\now" -Force|Out-Null
Enable-ScheduledTask 'Luma update'|Out-Null
Start-ScheduledTask 'Luma update'
for($i=0;$i -lt 30 -and (Get-ScheduledTask 'Luma update').State -ne 'Running';$i++){Start-Sleep -Milliseconds 200}
for($i=0;$i -lt 180 -and (Get-ScheduledTask 'Luma update').State -eq 'Running';$i++){Start-Sleep 1}
$r=(Get-ScheduledTaskInfo 'Luma update').LastTaskResult
Check 'the update task has ended' ((Get-ScheduledTask 'Luma update').State -ne 'Running')
"The task ended with $r";Get-Content $log|Select-Object -Skip $lines|Out-Host

# Luma-Setup.exe over the copy in the person's own folder.
$mine=$to;$to="$env:ProgramFiles\Luma";$entry='HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\Luma_is1'
function At{@(Get-Process luma-shell -ErrorAction SilentlyContinue|Where-Object{$_.Path -ne "$to\shell\luma-shell.exe"}).Count -eq 0 -and (Runs)}
$base=(Get-Content "$repo\VERSION" -TotalCount 1).Trim()
function Shown{(Get-ItemProperty $entry).DisplayVersion}
function Setup($file,$log){$p=Start-Process $file "/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /LOG=`"$t\$log`"" -Wait -PassThru;Get-Content "$t\$log"|Select-Object -Last 40|Out-Host;$p.ExitCode}
Pack 4 -Setup;Pack 5;Pack 6;Break-Build 6
Check 'the setup ends well' ((Setup "$t\4\Luma-Setup.exe" setup.txt) -eq 0)
Check 'build 4 is in Program Files' ((Build) -eq 4)
Check 'Luma runs from there' (At)
Check 'the copy from before is gone' (!(Test-Path $mine))
Check 'it is under Installed apps' ((Shown) -eq "$base.4")
Check 'it is in the Start menu' (Test-Path "$env:ProgramData\Microsoft\Windows\Start Menu\Programs\Luma.lnk")
Check 'the updater may write there' ((Get-ScheduledTask 'Luma update').Principal.RunLevel -eq 'Highest')
Check 'Luma itself has no administrator rights' ((Get-ScheduledTask 'Luma').Principal.RunLevel -eq 'Limited')

# The key helper lies in the same folder and keeps running through updates.
& $ps[0] $ps[1..4] "$repo\install\keys.ps1"|Out-Host
Check 'the key helper is installed' (Test-Path "$to\luma-keys.exe")
Update 5
Check 'build 5 is installed over it' ((Build) -eq 5 -and (At) -and (Shown) -eq "$base.5")
Update 6
Check 'a version that does not run is taken back there too' ((Build) -eq 5 -and (At) -and (Shown) -eq "$base.5")
Check 'nothing is left of the updates' (!(Test-Path "$to.new") -and !(Test-Path "$to.old"))
Check 'Core and Agent survived rollback' ((Get-Process luma-core) -and (Get-Process luma-agent))
Check 'the key helper is still there' (Test-Path "$to\luma-keys.exe")

Check 'the uninstaller ends well' ((Setup "$to\uninstall\unins000.exe" remove.txt) -eq 0)
for($i=0;$i -lt 20 -and (Test-Path $to);$i++){Start-Sleep 1} # The uninstaller deletes itself last.
Get-ChildItem $to -Recurse -ErrorAction SilentlyContinue|Out-Host
Check 'Luma is removed' (!(Runs) -and !(Test-Path $to) -and !(Hidden) -and !(Test-Path $entry))
Check 'background processes have stopped' (!(Get-Process luma-agent,luma-core -ErrorAction SilentlyContinue))
Check 'and so are its tasks' (!(Get-ScheduledTask 'Luma*' -ErrorAction SilentlyContinue))

# Without the setup, for one person, and away again.
& $ps[0] $ps[1..4] "$t\first\install\install.ps1"|Out-Host
$to=$mine
Check 'the script alone installs without Program Files' ((Build) -eq 1 -and (At))
& $ps[0] $ps[1..4] "$to\install.ps1" -Remove|Out-Host
Check 'and removes it' (!(Runs) -and !(Test-Path $to) -and !(Get-ScheduledTask 'Luma*' -ErrorAction SilentlyContinue))
