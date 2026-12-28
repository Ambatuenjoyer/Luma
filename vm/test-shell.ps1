# Run elevated on the host. Copies the Luma shell into the existing lab guest,
# tests it there and brings screenshots back. Changes nothing on the host except
# local\vm-results. Does not alter the guest's checkpoints, network or Windhawk.
$ErrorActionPreference='Stop'
$repo=Split-Path $PSScriptRoot
$out="$repo\local\vm-results"
if(Test-Path $out){Remove-Item $out -Recurse -Force}
New-Item -ItemType Directory $out | Out-Null
$session=$null
function Say($t){"$(Get-Date -Format HH:mm:ss) $t" | Tee-Object -FilePath "$out\host.log" -Append}
try{
 Import-Module Hyper-V
 $vm=Get-VM -Name 'LUMA-XAML-LAB'
 if(@(Get-VMNetworkAdapter -VM $vm).Count){throw 'The guest is expected to have no network adapter.'}
 Say "Guest state: $($vm.State)"
 if($vm.State -in 'Off','Saved'){Start-VM -VM $vm;Say 'Started guest'}
 elseif($vm.State -eq 'Paused'){Resume-VM -VM $vm;Say 'Resumed guest'}
 $cred=Import-Clixml -LiteralPath "$repo\local\lab-credential.xml"
 for($i=0;!$session;$i++){
  try{$session=New-PSSession -VMId $vm.Id -Credential $cred}catch{if($i -ge 30){throw};Start-Sleep 5}
 }
 Say 'Connected'
 # The shell needs a signed-in desktop. Signing in is left to the person at the console.
 for($i=0;!(Invoke-Command $session {[bool](Get-Process explorer -ErrorAction SilentlyContinue) -and !(Get-Process LogonUI -ErrorAction SilentlyContinue)});$i++){
  if($i -eq 0){Say 'WAITING: sign in to the guest as LumaTest in the VM window';Start-Process vmconnect.exe 'localhost','LUMA-XAML-LAB'}
  if($i -ge 120){throw 'Nobody signed in to the guest within 10 minutes.'}
  Start-Sleep 5
 }
 Invoke-Command $session {
  Get-Process luma-shell -ErrorAction SilentlyContinue | Stop-Process -Force
  Remove-Item C:\LumaLab\results -Recurse -Force -ErrorAction SilentlyContinue
  New-Item -ItemType Directory -Force C:\LumaLab\shell,C:\LumaLab\results | Out-Null
 }
 Copy-Item "$repo\local\shell\luma-shell.exe" C:\LumaLab\shell -ToSession $session -Force
 Copy-Item "$repo\local\state.json","$PSScriptRoot\guest-shell-test.ps1" C:\LumaLab -ToSession $session -Force
 Say 'Copied build'
 # Remoting runs in session 0, so an interactive task starts the test on the desktop.
 Invoke-Command $session {
  $a=New-ScheduledTaskAction -Execute powershell.exe -Argument '-NoProfile -WindowStyle Hidden -ExecutionPolicy Bypass -File C:\LumaLab\guest-shell-test.ps1'
  $u=New-ScheduledTaskPrincipal -UserId "$env:COMPUTERNAME\LumaTest" -LogonType Interactive
  Register-ScheduledTask -TaskName LumaShellTest -Action $a -Principal $u -Force | Out-Null
  Start-ScheduledTask -TaskName LumaShellTest
 }
 Say 'Test running'
 for($i=0;!(Invoke-Command $session {Test-Path C:\LumaLab\results\done.txt});$i++){
  if($i -ge 60){throw 'The guest test did not finish within 3 minutes.'}
  Start-Sleep 3
 }
 Copy-Item C:\LumaLab\results\* $out -FromSession $session
 Say 'Results copied'
 Start-Process vmconnect.exe 'localhost','LUMA-XAML-LAB'
}catch{Say "FAILED line $($_.InvocationInfo.ScriptLineNumber): $($_.Exception.Message)"}
finally{
 if($session){
  try{Invoke-Command $session {Unregister-ScheduledTask -TaskName LumaShellTest -Confirm:$false -ErrorAction SilentlyContinue}}catch{}
  Remove-PSSession $session
 }
 Say 'END'
}
