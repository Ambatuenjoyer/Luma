# Keeps Windows' own Start closed also while a program run as administrator (Task Manager, for example) is in front.
#   install\keys.ps1           install and start; asks for administrator rights
#   install\keys.ps1 -Remove   stop and remove it
# Optional: everything else in Luma works without it. The program goes to Program Files, where only administrators can
# replace it, because it runs with administrator rights. A scheduled task starts it when you sign in.
param([switch]$Remove,[string]$User="$env:USERDOMAIN\$env:USERNAME")
$ErrorActionPreference='Stop'
$name='Luma keys';$to="$env:ProgramFiles\Luma";$exe="$to\luma-keys.exe"
$me=New-Object Security.Principal.WindowsPrincipal([Security.Principal.WindowsIdentity]::GetCurrent())
if(!$me.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)){
 $a="-NoProfile -ExecutionPolicy Bypass -File `"$PSCommandPath`" -User `"$User`"";if($Remove){$a+=' -Remove'}
 $p=Start-Process powershell.exe $a -Verb RunAs -WindowStyle Hidden -Wait -PassThru
 if($p.ExitCode){throw "This did not work (code $($p.ExitCode))."}
 if($Remove){'Removed.'}else{Start-Sleep 1;$t=Get-Process luma-keys -ErrorAction SilentlyContinue;if($t){"The key helper is running (process $($t.Id)) and starts when you sign in."}else{'The key helper did not start.'}}
 return
}
if(Get-ScheduledTask $name -ErrorAction SilentlyContinue){Stop-ScheduledTask $name;Unregister-ScheduledTask $name -Confirm:$false}
Get-Process luma-keys -ErrorAction SilentlyContinue|Where-Object{$_.Path -eq $exe}|Stop-Process -Force
Start-Sleep -Milliseconds 500
if($Remove){if(Test-Path $exe){Remove-Item $exe};if((Test-Path $to) -and !(Get-ChildItem $to)){Remove-Item $to};exit 0}
New-Item -ItemType Directory -Force $to|Out-Null
Copy-Item "$(Split-Path $PSScriptRoot)\local\keys\luma-keys.exe" $exe -Force
$set=New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries -ExecutionTimeLimit ([TimeSpan]::Zero) -MultipleInstances IgnoreNew -RestartCount 3 -RestartInterval (New-TimeSpan -Minutes 1) -Priority 4
Register-ScheduledTask $name -Description "Luma: Windows key in front of programs run as administrator" -Action (New-ScheduledTaskAction -Execute "`"$exe`"") -Trigger (New-ScheduledTaskTrigger -AtLogOn -User $User) -Principal (New-ScheduledTaskPrincipal -UserId $User -LogonType Interactive -RunLevel Highest) -Settings $set|Out-Null
Start-ScheduledTask $name
exit 0
