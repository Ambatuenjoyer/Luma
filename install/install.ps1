# Installs Luma's top bar, dock, Start, search, panels, plugins and right-click menu for the signed-in user.
#   install.ps1              copy, start now and with Windows
#   install.ps1 -NoUpdates   do not keep Luma up to date. A copy you built yourself never updates itself
#   install.ps1 -ProgramFiles   for this PC in Program Files, as Luma-Setup.exe does; asks for administrator rights
#   install.ps1 -Remove      stop Luma, bring the Windows taskbar back, remove the program and autostart
# Each part is started by a scheduled task when you sign in, because Windows holds back what lies in the Startup folder.
# Where a task is not allowed, the Startup folder is used. Without -ProgramFiles it needs no administrator rights and goes to
# %LOCALAPPDATA%\Programs\Luma. Once Luma is in Program Files, it stays there.
# Changes no Windows files. Calendar entries and pins in %LOCALAPPDATA%\Luma stay.
# Used by update.ps1: -Update installs over a running Luma and keeps the version before in Luma.old, -Back returns to that one.
param([switch]$Remove,[switch]$NoUpdates,[switch]$ProgramFiles,[switch]$Update,[switch]$Back)
$ErrorActionPreference='Stop'
$own="$env:LOCALAPPDATA\Programs\Luma";$all="$env:ProgramFiles\Luma"
# The updater says itself which copy it belongs to.
if(!$Update -and !$Back -and (Test-Path "$all\shell")){$ProgramFiles=$true}
$to=if($ProgramFiles){$all}else{$own}
$me=[Security.Principal.WindowsIdentity]::GetCurrent()
if($ProgramFiles -and !(New-Object Security.Principal.WindowsPrincipal($me)).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)){
 if($Update -or $Back){throw 'The updater has no administrator rights.'}
 $a="-NoProfile -ExecutionPolicy Bypass -File `"$PSCommandPath`" -ProgramFiles"
 foreach($k in 'Remove','NoUpdates'){if($PSBoundParameters[$k]){$a+=" -$k"}}
 $p=Start-Process powershell.exe $a -Verb RunAs -Wait -PassThru
 if($p.ExitCode){throw "This did not work (code $($p.ExitCode))."}
 return
}
$me=$me.Name
# Luma starts for whoever installs it. With the password of another account that would be the wrong person.
if($ProgramFiles){
 $desk=Get-CimInstance Win32_Process -Filter "Name='explorer.exe' AND SessionId=$((Get-Process -Id $PID).SessionId)"|Select-Object -First 1
 if($desk){$o=Invoke-CimMethod -InputObject $desk -MethodName GetOwner;if($o.User -and "$($o.Domain)\$($o.User)" -ne $me){throw "Luma needs an administrator account. You are signed in as $($o.User), but this runs as $me."}}
}
$startup=[Environment]::GetFolderPath('Startup')
# The right-click menu is a program of its own, so a fault in one leaves the other alone.
# The names of their tasks, and of the shortcuts earlier versions used.
$parts=[ordered]@{shell='Luma';menu='Luma menu';core='Luma Core';agent='Luma Agent'}
$updates='Luma update';$old="$to.old"
# What belongs to Luma in $to. In Program Files the key helper and the uninstaller lie beside it.
$files='core','agent','shell','menu','state.json','install.ps1','update.ps1','version.json'
function Copy-Luma($from,$into){New-Item -ItemType Directory -Force $into|Out-Null;foreach($f in $files){if(Test-Path "$from\$f"){Copy-Item "$from\$f" $into -Recurse -Force}}}
# The version Windows shows under Installed apps, once setup has made the entry.
function Show-Version{
 $entry='HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\Luma_is1'
 if($ProgramFiles -and (Test-Path $entry) -and (Test-Path "$to\version.json")){
  $v=Get-Content "$to\version.json" -Raw|ConvertFrom-Json
  Set-ItemProperty $entry DisplayVersion $(if($v.version){$v.version}else{"$($v.build)"})
 }
}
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
  if($n -in 'core','agent'){
   $set=New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries -ExecutionTimeLimit ([TimeSpan]::Zero) -MultipleInstances IgnoreNew -Priority 4 -RestartCount 5 -RestartInterval (New-TimeSpan -Minutes 1)
  }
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
# Looks for a new version every half hour. In Program Files only an administrator can replace Luma, so there the task has those rights.
# conhost keeps the console window away, which PowerShell alone would flash up.
function Add-Updates{
 $act=New-ScheduledTaskAction -Execute "$env:SystemRoot\System32\conhost.exe" -Argument "--headless powershell.exe -NoProfile -ExecutionPolicy Bypass -File `"$to\update.ps1`""
 $when=New-ScheduledTaskTrigger -Once -At (Get-Date).AddMinutes(5) -RepetitionInterval (New-TimeSpan -Minutes 30)
 $set=New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries -StartWhenAvailable -RunOnlyIfNetworkAvailable -ExecutionTimeLimit (New-TimeSpan -Hours 1) -MultipleInstances IgnoreNew
 $level=if($ProgramFiles){'Highest'}else{'Limited'}
 Register-ScheduledTask -TaskName $updates -Description "Luma: keeps itself up to date" -Action $act -Trigger $when -Principal (New-ScheduledTaskPrincipal -UserId $me -LogonType Interactive -RunLevel $level) -Settings $set -Force -ErrorAction Stop|Out-Null
 if($ProgramFiles){
  # "Update Luma" in the search runs the task without those rights: allowed to start it, not to change it.
  $sid=[Security.Principal.WindowsIdentity]::GetCurrent().User.Value
  $s=New-Object -ComObject Schedule.Service;$s.Connect()
  $s.GetFolder('\').GetTask($updates).SetSecurityDescriptor("D:P(A;;FA;;;SY)(A;;FA;;;BA)(A;;GRGX;;;$sid)",0)
 }
}
# Not during an update: the updater is that task.
if(!$Update -and !$Back -and (Get-ScheduledTask -TaskName $updates -TaskPath '\' -ErrorAction SilentlyContinue)){
 Stop-ScheduledTask -TaskName $updates -TaskPath '\'
 Unregister-ScheduledTask -TaskName $updates -TaskPath '\' -Confirm:$false
}
$repo=Split-Path $PSScriptRoot
$legacyName='Light Control Autostart'
$legacyPath="$env:ProgramFiles\Light Control\Light Control.exe"
$marker="$to\agent\restore-light-task"
function Get-LegacyTask {
 $task=Get-ScheduledTask -TaskName $legacyName -TaskPath '\' -ErrorAction SilentlyContinue
 if($task -and $task.Actions.Count -eq 1 -and $task.Actions[0].Execute.Trim('"') -eq $legacyPath){$task}
}
function Restore-Legacy {
 if((Test-Path $marker) -and (Get-LegacyTask)){
  Enable-ScheduledTask -TaskName $legacyName -TaskPath '\'|Out-Null
  Start-ScheduledTask -TaskName $legacyName -TaskPath '\'
 }
}
# Lets paired devices reach Core from a private network. Nothing listens there until network access is turned on in
# Luma's settings. Without administrator rights Windows asks by itself at that moment.
$rule='Luma-Core'
function Remove-Rule{if($ProgramFiles){Get-NetFirewallRule -Name $rule -ErrorAction SilentlyContinue|Remove-NetFirewallRule}}
function Add-Rule{
 if(!$ProgramFiles){return}
 try{
  Remove-Rule
  New-NetFirewallRule -Name $rule -DisplayName 'Luma Core' -Description 'Paired devices on the home network' -Direction Inbound -Action Allow -Program "$to\core\luma-core.exe" -Protocol TCP -LocalPort 17644 -RemoteAddress LocalSubnet -Profile Private,Domain -ErrorAction Stop|Out-Null
 }catch{"No firewall rule for Luma Core ($($_.Exception.Message.Trim()))."}
}
function Start-Services {
 foreach($name in 'core','agent'){
  if(Test-Path "$to\$name\luma-$name.exe"){Add-Start $name '--background'}
 }
}
if(!$Remove -and !$Back){
 foreach($n in 'core','agent'){
  if(!(Test-Path "$repo\local\$n\luma-$n.exe")){throw 'Build Luma services first with install\build-services.ps1.'}
 }
}
if(Get-Process luma-shell -ErrorAction SilentlyContinue){
 $any=@(Get-Process luma-shell)[0].Path
 if($Update -or $Back){& $any --exit --updating | Out-Null}else{& $any --exit | Out-Null}
 for($i=0;(Get-Process luma-shell -ErrorAction SilentlyContinue) -and $i -lt 20;$i++){Start-Sleep -Milliseconds 300}
 if($Back){Get-Process luma-shell -ErrorAction SilentlyContinue|Stop-Process -Force;Start-Sleep 1}
 if(Get-Process luma-shell -ErrorAction SilentlyContinue){throw 'Luma did not close. Nothing was changed.'}
}
foreach($n in 'menu'){
 $run=Get-Process "luma-$n" -ErrorAction SilentlyContinue
 if($run){Start-Process $run[0].Path '--exit' -Wait;for($i=0;(Get-Process "luma-$n" -ErrorAction SilentlyContinue) -and $i -lt 20;$i++){Start-Sleep -Milliseconds 200}}
}
# Earlier versions had a wallpaper that moved with the pointer. The picture set in Windows stays, and so do its files in %LOCALAPPDATA%\Luma\wallpaper.
$run=@(Get-Process luma-wallpaper -ErrorAction SilentlyContinue)
if($run){
 Start-Process $run[0].Path '--exit' -Wait
 for($i=0;(Get-Process luma-wallpaper -ErrorAction SilentlyContinue) -and $i -lt 20;$i++){Start-Sleep -Milliseconds 200}
 Get-Process luma-wallpaper -ErrorAction SilentlyContinue|Stop-Process -Force;Start-Sleep -Milliseconds 300
}
if(Get-ScheduledTask -TaskName 'Luma wallpaper' -TaskPath '\' -ErrorAction SilentlyContinue){Unregister-ScheduledTask -TaskName 'Luma wallpaper' -TaskPath '\' -Confirm:$false}
foreach($f in "$startup\Luma wallpaper.lnk","$to\wallpaper"){if(Test-Path $f){Remove-Item $f -Recurse -Force}}
# Only stop our installed processes. Never execute a per-user binary from elevated setup.
foreach($n in 'core','agent'){
 if(Find-Start $n){
  Stop-ScheduledTask -TaskName $parts[$n] -TaskPath '\'
  for($try=0;$try -lt 25 -and (Find-Start $n).State -eq 'Running';$try++){Start-Sleep -Milliseconds 200}
 }
 $running=Get-Process "luma-$n" -ErrorAction SilentlyContinue|Where-Object {$_.Path -in @("$own\$n\luma-$n.exe","$all\$n\luma-$n.exe")}
 foreach($p in $running){if(!$p.HasExited){$p.Kill();$p.WaitForExit(5000)|Out-Null}}
}
if($Back){
 if((Test-Path $old) -and !(Test-Path "$old\agent")){
  Restore-Legacy
  foreach($n in 'core','agent'){Remove-Start $n;if(Test-Path "$to\$n"){Remove-Item -LiteralPath "$to\$n" -Recurse -Force}}
 }
 if(Test-Path $old){Copy-Luma $old $to;Show-Version}
 Start-Services
 Add-Start shell '--dock'
 Add-Start menu ''
 return
}
# An update leaves the tasks in place: should it be cut short, Luma still starts at the next sign-in.
if(!$Update){foreach($n in $parts.Keys){Remove-Start $n}}
if($Remove){
 # Ask Luma's model is a download of 7 GB, not something of the person's.
 Get-ChildItem "$env:LOCALAPPDATA\Luma\core\ai" -ErrorAction SilentlyContinue|Where-Object{$_.Name -like 'Qwen3.5-9B-Q6_K.gguf*' -or $_.Name -like 'llama-b*'}|Remove-Item -Recurse -Force -ErrorAction SilentlyContinue
 Restore-Legacy
 Remove-Rule
 if($ProgramFiles -and (Get-ScheduledTask 'Luma keys' -ErrorAction SilentlyContinue)){
  Stop-ScheduledTask 'Luma keys';Unregister-ScheduledTask 'Luma keys' -Confirm:$false
  Get-Process luma-keys -ErrorAction SilentlyContinue|Stop-Process -Force;Start-Sleep -Milliseconds 500
  if(Test-Path "$to\luma-keys.exe"){Remove-Item "$to\luma-keys.exe"}
 }
 foreach($d in @($files|ForEach-Object{"$to\$_"})+@($old,"$to.new",$own,"$own.old","$own.new","$env:LOCALAPPDATA\Luma\update")){if(Test-Path $d){Remove-Item $d -Recurse -Force}}
 if((Test-Path $to) -and !(Get-ChildItem $to -Force)){Remove-Item $to}
 'Luma removed, the Windows taskbar is back.'
 if(Get-ScheduledTask 'Luma keys' -ErrorAction SilentlyContinue){'The key helper is still installed and does nothing without Luma. install\keys.ps1 -Remove takes it away.'}
 return
}
$repo=Split-Path $PSScriptRoot
if($Update){if(Test-Path $old){Remove-Item $old -Recurse};Copy-Luma $to $old}
New-Item -ItemType Directory -Force "$to\shell\plugins" | Out-Null
Copy-Item "$repo\local\shell\luma-shell.exe" "$to\shell" -Force
Copy-Item "$repo\assets\*" "$to\shell" -Force # App icon font and its licence.
Copy-Item "$repo\plugins\*" "$to\shell\plugins" -Recurse -Force
Copy-Item "$repo\themes\graphite.json" "$to\state.json" -Force
New-Item -ItemType Directory -Force "$to\menu" | Out-Null
Copy-Item "$repo\local\menu\luma-menu.exe" "$to\menu" -Force
foreach($n in 'core','agent'){
 New-Item -ItemType Directory -Force "$to\$n"|Out-Null
 Copy-Item "$repo\local\$n\*" "$to\$n" -Recurse -Force
}
# Preserve the old installation and settings. Only migrate the known task and executable.
$legacy=Get-LegacyTask
if($legacy -and $legacy.Settings.Enabled){
 New-Item -ItemType File -Force $marker|Out-Null
 Disable-ScheduledTask -TaskName $legacyName -TaskPath '\'|Out-Null
 Stop-ScheduledTask -TaskName $legacyName -TaskPath '\'
}
if($ProgramFiles -and (Test-Path "$own\agent\restore-light-task")){New-Item -ItemType File -Force $marker|Out-Null}
Get-Process 'Light Control' -ErrorAction SilentlyContinue | Where-Object {$_.Path -eq $legacyPath -and $_.SessionId -eq (Get-Process -Id $PID).SessionId} | Stop-Process -Force
Copy-Item $PSCommandPath "$to\install.ps1" -Force
# Only a published build knows its number. Written last, so an update that was cut short is done again.
$published=(Test-Path "$repo\version.json") -and !$NoUpdates
foreach($f in 'update.ps1','version.json'){if(!$published -and (Test-Path "$to\$f")){Remove-Item "$to\$f"}}
if($published){
 Copy-Item "$PSScriptRoot\update.ps1" $to -Force
 Copy-Item "$repo\version.json" $to -Force
 Show-Version
}
Add-Rule
Get-ChildItem $to -Recurse -File|Unblock-File # Windows marks what came out of a downloaded zip and would hold it back at sign-in.
Start-Services
Add-Start shell '--dock'
Add-Start menu ''
if($published -and !$Update){
 try{Add-Updates;'Luma keeps itself up to date.'}catch{Remove-Item "$to\update.ps1";"No task for updates ($($_.Exception.Message.Trim())). Luma does not update itself."}
}elseif(!$published){'This copy does not update itself.'}
Start-Sleep 5
# The copy from before the move to Program Files.
if($ProgramFiles){foreach($d in $own,"$own.old","$own.new"){if(Test-Path $d){try{Remove-Item $d -Recurse -Force}catch{"$d could not be removed: $($_.Exception.Message)"}}}}
$p=Get-Process luma-shell -ErrorAction SilentlyContinue
if($p){"Luma is running (process $($p.Id -join ', ')) and starts with Windows. Installed in $to"}else{'Luma did not start.'}
foreach($n in 'menu'){if(!(Get-Process "luma-$n" -ErrorAction SilentlyContinue)){"The $n did not start."}}
