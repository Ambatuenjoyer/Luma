# Installs Luma's top bar, dock, Start, search, panels, plugins and right-click menu for the signed-in user.
#   install.ps1              copy, start now and with Windows
#   install.ps1 -Wallpaper   also give depth to the picture set in Windows, on all monitors; -NoWallpaper stops that
#   install.ps1 -NoUpdates   do not keep Luma up to date. A copy you built yourself never updates itself
#   install.ps1 -Remove      stop Luma, bring the Windows taskbar back, remove the program and autostart
# Each part is started by a scheduled task when you sign in, because Windows holds back what lies in the Startup folder.
# Where a task is not allowed, the Startup folder is used. Needs no administrator rights and changes no Windows files. Calendar entries and pins in %LOCALAPPDATA%\Luma stay.
# Used by update.ps1: -Update installs over a running Luma and keeps the version before in Luma.old, -Back returns to that one.
param([switch]$Remove,[switch]$Wallpaper,[switch]$NoWallpaper,[switch]$NoUpdates,[switch]$Update,[switch]$Back)
$ErrorActionPreference='Stop'
$to="$env:LOCALAPPDATA\Programs\Luma"; $exe="$to\shell\luma-shell.exe"
$startup=[Environment]::GetFolderPath('Startup'); $me=[Security.Principal.WindowsIdentity]::GetCurrent().Name
# The right-click menu and the wallpaper are programs of their own, so a fault in one leaves the others alone.
# The names of their tasks, and of the shortcuts earlier versions used.
$parts=[ordered]@{shell='Luma';menu='Luma menu';wallpaper='Luma wallpaper'}
$updates='Luma update';$old="$to.old"
function Find-Start($n){Get-ScheduledTask -TaskName $parts[$n] -TaskPath '\' -ErrorAction SilentlyContinue}
function Remove-Start($n){
 if(Find-Start $n){Unregister-ScheduledTask -TaskName $parts[$n] -TaskPath '\' -Confirm:$false}
 if(Test-Path "$startup\$($parts[$n]).lnk"){Remove-Item "$startup\$($parts[$n]).lnk"}
}
# Starts a part now and at every sign-in.
function Add-Start($n,$arguments){
 $run="$to\$n\luma-$n.exe"
 try{
  $act=@{Execute="`"$run`"";WorkingDirectory="$to\$n"};if($arguments){$act.Argument=$arguments}
  # Priority 4 is that of an ordinary program; tasks get less by default.
  $set=New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries -ExecutionTimeLimit ([TimeSpan]::Zero) -MultipleInstances IgnoreNew -Priority 4
  # Without administrator rights Windows allows this trigger only for the person's own sign-in.
  Register-ScheduledTask -TaskName $parts[$n] -Description "Luma: starts at sign-in" -Action (New-ScheduledTaskAction @act) -Trigger (New-ScheduledTaskTrigger -AtLogOn -User $me) -Principal (New-ScheduledTaskPrincipal -UserId $me -LogonType Interactive -RunLevel Limited) -Settings $set -Force -ErrorAction Stop|Out-Null
  Start-ScheduledTask -TaskName $parts[$n] -TaskPath '\' -ErrorAction Stop
 }catch{
  "No task for '$($parts[$n])' ($($_.Exception.Message.Trim())). It starts from the Startup folder, a little later."
  Remove-Start $n
  $link="$startup\$($parts[$n]).lnk"
  $s=(New-Object -ComObject WScript.Shell).CreateShortcut($link);$s.TargetPath=$run;$s.Arguments=$arguments;$s.WorkingDirectory="$to\$n";$s.Save()
  Start-Process explorer.exe "`"$link`"" # Through Explorer, so Luma does not depend on this window.
 }
}
# Looks for a new version every half hour. conhost keeps the console window away, which PowerShell alone would flash up.
function Add-Updates{
 $act=New-ScheduledTaskAction -Execute "$env:SystemRoot\System32\conhost.exe" -Argument "--headless powershell.exe -NoProfile -ExecutionPolicy Bypass -File `"$to\update.ps1`""
 $when=New-ScheduledTaskTrigger -Once -At (Get-Date).AddMinutes(5) -RepetitionInterval (New-TimeSpan -Minutes 30)
 $set=New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries -StartWhenAvailable -RunOnlyIfNetworkAvailable -ExecutionTimeLimit (New-TimeSpan -Hours 1) -MultipleInstances IgnoreNew
 Register-ScheduledTask -TaskName $updates -Description "Luma: keeps itself up to date" -Action $act -Trigger $when -Principal (New-ScheduledTaskPrincipal -UserId $me -LogonType Interactive -RunLevel Limited) -Settings $set -Force -ErrorAction Stop|Out-Null
}
# Not during an update: the updater is that task.
if(!$Update -and !$Back -and (Get-ScheduledTask -TaskName $updates -TaskPath '\' -ErrorAction SilentlyContinue)){
 Stop-ScheduledTask -TaskName $updates -TaskPath '\'
 Unregister-ScheduledTask -TaskName $updates -TaskPath '\' -Confirm:$false
}
if((Test-Path "$startup\$($parts.wallpaper).lnk") -or (Find-Start wallpaper)){$Wallpaper=!$NoWallpaper}
if(Get-Process luma-shell -ErrorAction SilentlyContinue){
 $any=if(Test-Path $exe){$exe}else{"$(Split-Path $PSScriptRoot)\local\shell\luma-shell.exe"}
 if($Update -or $Back){& $any --exit --updating | Out-Null}else{& $any --exit | Out-Null}
 for($i=0;(Get-Process luma-shell -ErrorAction SilentlyContinue) -and $i -lt 20;$i++){Start-Sleep -Milliseconds 300}
 if($Back){Get-Process luma-shell -ErrorAction SilentlyContinue|Stop-Process -Force;Start-Sleep 1}
 if(Get-Process luma-shell -ErrorAction SilentlyContinue){throw 'Luma did not close. Nothing was changed.'}
}
foreach($n in 'menu','wallpaper'){
 $run=Get-Process "luma-$n" -ErrorAction SilentlyContinue
 if($run){Start-Process $run[0].Path '--exit' -Wait;for($i=0;(Get-Process "luma-$n" -ErrorAction SilentlyContinue) -and $i -lt 20;$i++){Start-Sleep -Milliseconds 200}}
}
if($Back){
 if(Test-Path $old){Copy-Item "$old\*" $to -Recurse -Force}
 Add-Start shell '--dock'
 Add-Start menu ''
 if($Wallpaper){Add-Start wallpaper '--windows'}
 return
}
# An update leaves the tasks in place: should it be cut short, Luma still starts at the next sign-in.
if(!$Update){foreach($n in $parts.Keys){Remove-Start $n}}
if($Remove){
 foreach($d in $to,$old,"$env:LOCALAPPDATA\Luma\update"){if(Test-Path $d){Remove-Item $d -Recurse}}
 'Luma removed, the Windows taskbar is back.'
 if(Get-ScheduledTask 'Luma keys' -ErrorAction SilentlyContinue){'The key helper is still installed and does nothing without Luma. install\keys.ps1 -Remove takes it away.'}
 return
}
$repo=Split-Path $PSScriptRoot
if($Update){if(Test-Path $old){Remove-Item $old -Recurse};Copy-Item $to $old -Recurse}
New-Item -ItemType Directory -Force "$to\shell\plugins" | Out-Null
Copy-Item "$repo\local\shell\luma-shell.exe" "$to\shell" -Force
Copy-Item "$repo\assets\*" "$to\shell" -Force # App icon font and its licence.
Copy-Item "$repo\plugins\*" "$to\shell\plugins" -Force
Copy-Item "$repo\themes\graphite.json" "$to\state.json" -Force
New-Item -ItemType Directory -Force "$to\menu" | Out-Null
Copy-Item "$repo\local\menu\luma-menu.exe" "$to\menu" -Force
if($Wallpaper){
 New-Item -ItemType Directory -Force "$to\wallpaper" | Out-Null
 Copy-Item "$repo\local\wallpaper\luma-wallpaper.exe" "$to\wallpaper" -Force
 if(Test-Path "$to\wallpaper\lake"){Remove-Item "$to\wallpaper\lake" -Recurse} # Luma's own landscape, no longer used.
}
Copy-Item $PSCommandPath "$to\install.ps1" -Force
# Only a published build knows its number. Written last, so an update that was cut short is done again.
$published=(Test-Path "$repo\version.json") -and !$NoUpdates
foreach($f in 'update.ps1','version.json'){if(!$published -and (Test-Path "$to\$f")){Remove-Item "$to\$f"}}
if($published){
 Copy-Item "$PSScriptRoot\update.ps1" $to -Force
 Copy-Item "$repo\version.json" $to -Force
}
Get-ChildItem $to -Recurse -File|Unblock-File # Windows marks what came out of a downloaded zip and would hold it back at sign-in.
Add-Start shell '--dock'
Add-Start menu ''
if($Wallpaper){Add-Start wallpaper '--windows'}
if($published -and !$Update){
 try{Add-Updates;'Luma keeps itself up to date.'}catch{Remove-Item "$to\update.ps1";"No task for updates ($($_.Exception.Message.Trim())). Luma does not update itself."}
}elseif(!$published){'This copy does not update itself.'}
Start-Sleep 5
$p=Get-Process luma-shell -ErrorAction SilentlyContinue
if($p){"Luma is running (process $($p.Id -join ', ')) and starts with Windows. Installed in $to"}else{'Luma did not start.'}
foreach($n in @('menu')+@('wallpaper'|Where-Object{$Wallpaper})){if(!(Get-Process "luma-$n" -ErrorAction SilentlyContinue)){"The $n did not start."}}
