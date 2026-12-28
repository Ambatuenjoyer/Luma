# Run elevated. Replaces Light Control's program file with Luma's updated build and starts it again.
# The two WebView2 files run HTML effects; an earlier version simply ignores them.
#   -Undo puts the backed up version back. Settings, the OLED tool and SteelSeries files are not touched.
param([switch]$Undo)
$ErrorActionPreference='Stop'
$repo=Split-Path $PSScriptRoot; $app='C:\Program Files\Light Control'; $keep="$repo\local\lightcontrol-backup"; $log="$repo\local\light-control.log"
function Say($t){"$(Get-Date -Format HH:mm:ss) $t" | Tee-Object -FilePath $log -Append}
Set-Content $log '' -Encoding utf8
$task='Light Control Autostart'
function Stop-App{Stop-ScheduledTask -TaskName $task -ErrorAction SilentlyContinue;Start-Sleep 1;Get-Process 'Light Control' -ErrorAction SilentlyContinue | Where-Object {$_.Path -eq "$app\Light Control.exe"} | Stop-Process -Force;Start-Sleep 1}
function Test-Pipe{for($i=0;$i -lt 20;$i++){if([IO.Directory]::GetFiles('\\.\pipe\') -contains '\\.\pipe\LightControl.v1'){return $true};Start-Sleep 1};$false}
try{
 if($Undo){Stop-App;Copy-Item "$keep\Light Control.exe" $app -Force;Start-ScheduledTask -TaskName $task;Say 'Earlier version restored';return}
 if(!(Test-Path "$keep\Light Control.exe")){
  New-Item -ItemType Directory -Force $keep | Out-Null
  Copy-Item "$app\*" $keep -Recurse
  Copy-Item "$env:LOCALAPPDATA\GoveeDreamView\config.ini" $keep
  Export-ScheduledTask -TaskName $task | Set-Content "$keep\autostart-task.xml" -Encoding utf8
 }
 if((Get-FileHash "$keep\Light Control.exe").Hash -ne (Get-FileHash "$app\Light Control.exe").Hash){Say 'Installed file differs from the backup, probably from an earlier update'}
 Say "Backed up to $keep"
 Stop-App
 # The start with Windows stays quiet: --background keeps the control window closed.
 $a=(Get-ScheduledTask -TaskName $task).Actions[0]; $a.Arguments='--background'; Set-ScheduledTask -TaskName $task -Action $a | Out-Null
 foreach($f in 'Light Control.exe','Microsoft.Web.WebView2.Core.dll','WebView2Loader.dll'){Copy-Item "$repo\local\lightcontrol\$f" $app -Force}
 Start-ScheduledTask -TaskName $task
 if(Test-Pipe){Say 'Updated and connected'}
 else{Say 'The new version did not answer, putting the earlier one back';Stop-App;Copy-Item "$keep\Light Control.exe" $app -Force;Start-ScheduledTask -TaskName $task;Say 'Earlier version restored'}
}catch{Say "FAILED: $($_.Exception.Message)"}
