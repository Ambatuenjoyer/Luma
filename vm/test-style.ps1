# Run elevated on the host. Puts Luma's bar and the matching Windows styles into the
# lab guest, tests them and brings results back to local\vm-results.
# -BarOnly leaves the installed styles as they are and tests only the bar, dock, panel and search.
# -Desktop tests only the depth wallpaper and the right-click menu, and leaves both running.
# -Undo removes the styles and restores what was there. Changes nothing on the host.
param([switch]$Undo,[switch]$BarOnly,[switch]$Desktop)
$ErrorActionPreference='Stop'
$repo=Split-Path $PSScriptRoot; $out="$repo\local\vm-results"; $lab='C:\LumaLab'
if(Test-Path $out){Remove-Item $out -Recurse -Force}
New-Item -ItemType Directory $out | Out-Null
$session=$null
function Say($t){"$(Get-Date -Format HH:mm:ss) $t" | Tee-Object -FilePath "$out\host.log" -Append}
function Window{if(!(Get-Process vmconnect -ErrorAction SilentlyContinue)){Start-Process vmconnect.exe 'localhost','LUMA-XAML-LAB'}}
function Wait-SignedIn{
 for($i=0;!(Invoke-Command $session {[bool](Get-Process explorer -ErrorAction SilentlyContinue) -and !(Get-Process LogonUI -ErrorAction SilentlyContinue)});$i++){
  if($i -eq 0){Say 'WAITING: sign in to the guest as LumaTest in the VM window';Window}
  if($i -ge 120){throw 'Nobody signed in to the guest within 10 minutes.'}
  Start-Sleep 5
 }
}
# Remoting runs in session 0, so an interactive task starts each test on the desktop.
function Desktop($script,$done,$limit){
 Invoke-Command $session {param($s)
  $a=New-ScheduledTaskAction -Execute powershell.exe -Argument "-NoProfile -WindowStyle Hidden -ExecutionPolicy Bypass -File $s"
  $u=New-ScheduledTaskPrincipal -UserId "$env:COMPUTERNAME\LumaTest" -LogonType Interactive
  Register-ScheduledTask -TaskName LumaShellTest -Action $a -Principal $u -Force | Out-Null
  Start-ScheduledTask -TaskName LumaShellTest
 } -ArgumentList $script
 $end=(Get-Date).AddSeconds($limit)
 while(!(Invoke-Command $session {param($d) Test-Path $d} -ArgumentList "$lab\results\$done")){
  if((Get-Date) -gt $end){Say "TIMEOUT waiting for $done";return}
  Start-Sleep 2
 }
}
function Style($do,$stage){Invoke-Command $session {param($d,$s) powershell -NoProfile -ExecutionPolicy Bypass -File C:\LumaLab\guest-style.ps1 -Do $d -Stage $s 2>&1 | ForEach-Object {"$_"}; if($LASTEXITCODE){throw "guest-style $d $s failed"}} -ArgumentList $do,$stage | ForEach-Object {Say "  $_"}}
try{
 Import-Module Hyper-V
 $vm=Get-VM -Name 'LUMA-XAML-LAB'
 if(@(Get-VMNetworkAdapter -VM $vm).Count){throw 'The guest is expected to have no network adapter.'}
 Say "Guest state: $($vm.State)"
 if($vm.State -in 'Off','Saved'){Start-VM -VM $vm}elseif($vm.State -eq 'Paused'){Resume-VM -VM $vm}
 $cred=Import-Clixml -LiteralPath "$repo\local\lab-credential.xml"
 for($i=0;!$session;$i++){try{$session=New-PSSession -VMId $vm.Id -Credential $cred}catch{if($i -ge 30){throw};Start-Sleep 5}}
 Say 'Connected'
 Wait-SignedIn
 Invoke-Command $session {
  Get-Process luma-shell,luma-menu,luma-wallpaper -ErrorAction SilentlyContinue | Stop-Process -Force
  Remove-Item C:\LumaLab\results -Recurse -Force -ErrorAction SilentlyContinue
  New-Item -ItemType Directory -Force C:\LumaLab\shell,C:\LumaLab\results,C:\LumaLab\style | Out-Null
 }
 Copy-Item "$PSScriptRoot\guest-restore.ps1","$PSScriptRoot\guest-style.ps1","$PSScriptRoot\guest-style-test.ps1","$PSScriptRoot\guest-shell-test.ps1" $lab -ToSession $session -Force
 $bin="$repo\local\windhawk-1.7.3\Compiler\x86_64-w64-mingw32\bin"
 $files=@("$repo\local\style\mods.json","$bin\libc++.dll","$bin\libunwind.dll")
 foreach($m in (Get-Content "$repo\local\style\mods.json" -Raw | ConvertFrom-Json | ForEach-Object {$_})){$files+="$repo\local\style\$($m.file)","$repo\local\mods\$($m.source)"}
 Copy-Item -LiteralPath $files "$lab\style" -ToSession $session -Force
 if($Undo){
  Style undo 0;Start-Sleep 8
  Desktop "$lab\guest-restore.ps1" 'restored.done' 30
  Say 'Styles removed and Windows taskbar restored';return
 }
 Copy-Item "$repo\local\shell\luma-shell.exe" "$lab\shell" -ToSession $session -Force
 Copy-Item "$repo\plugins" "$lab\shell" -Recurse -ToSession $session -Force
 Copy-Item "$repo\themes\graphite.json" "$lab\state.json" -ToSession $session -Force
 Say 'Copied build and styles'
 if($Desktop){
  Invoke-Command $session {New-Item -ItemType Directory -Force C:\LumaLab\wallpaper\lake,C:\LumaLab\menu | Out-Null}
  Copy-Item "$repo\local\wallpaper\luma-wallpaper.exe" "$lab\wallpaper" -ToSession $session -Force; Copy-Item "$repo\local\menu\luma-menu.exe" "$lab\menu" -ToSession $session -Force
  Copy-Item "$repo\wallpapers\lake\*" "$lab\wallpaper\lake" -Recurse -ToSession $session -Force; Copy-Item "$PSScriptRoot\guest-desktop-test.ps1" $lab -ToSession $session -Force
  Say 'Testing wallpaper and right-click menu'; Desktop "$lab\guest-desktop-test.ps1" 'desktop.done' 180; return
 }
 foreach($stage in $(if(!$BarOnly){1,2})){
  Say "Installing stage $stage"
  Style install $stage
  Desktop "$lab\guest-style-test.ps1 -Stage $stage" "style-$stage.done" 130
  $r=Invoke-Command $session {param($s) Get-Content "C:\LumaLab\results\style-$s.json" -Raw -ErrorAction SilentlyContinue} -ArgumentList $stage
  $crash=if($r){@(($r | ConvertFrom-Json).crashes | Where-Object {$_ -match 'explorer|StartMenu|ShellHost|ShellExperience'})}else{@('no result from the guest')}
  if($crash.Count){Say "Stage $stage is unstable, turning it off: $($crash -join '; ')";Style disable $stage;Start-Sleep 8}else{Say "Stage $stage OK"}
 }
 Say 'Testing the top bar'
 Invoke-Command $session {Get-Process luma-shell -ErrorAction SilentlyContinue | Stop-Process -Force}
 Desktop "$lab\guest-shell-test.ps1" 'done.txt' 260
}catch{Say "FAILED line $($_.InvocationInfo.ScriptLineNumber): $($_.Exception.Message)"}
finally{
 if($session){
  try{Copy-Item "$lab\results\*" $out -FromSession $session;Say 'Results copied'}catch{Say "Copy failed: $($_.Exception.Message)"}
  # Whatever happened above, leave the bar on screen.
  if(!$Undo -and !(Invoke-Command $session {[bool](Get-Process luma-shell -ErrorAction SilentlyContinue)})){
   try{Invoke-Command $session {
    $a=New-ScheduledTaskAction -Execute C:\LumaLab\shell\luma-shell.exe -Argument '--dock'
    $u=New-ScheduledTaskPrincipal -UserId "$env:COMPUTERNAME\LumaTest" -LogonType Interactive
    Register-ScheduledTask -TaskName LumaShellStart -Action $a -Principal $u -Force | Out-Null
    Start-ScheduledTask -TaskName LumaShellStart};Say 'Started the bar again'}catch{Say "Bar not started: $($_.Exception.Message)"}
  }
  try{Invoke-Command $session {Unregister-ScheduledTask -TaskName LumaShellTest -Confirm:$false -ErrorAction SilentlyContinue}}catch{}
  Remove-PSSession $session
 }
 Window
 Say 'END'
}
