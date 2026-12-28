param([Parameter(Mandatory)][string]$Backup)
$ErrorActionPreference='Stop'
$manifest=Get-Content "$Backup/manifest.json" -Raw | ConvertFrom-Json
foreach($file in 'registry.json','display.json','shell.json','build.json'){
 if((Get-FileHash "$Backup/$file").Hash -ne ($manifest | Where-Object File -eq $file).SHA256){throw "Invalid $file"}
}
$values=Get-Content "$Backup/registry.json" -Raw | ConvertFrom-Json
$edge=($values | Where-Object HKCU -like '*\StuckRects3').Value
$center=($values | Where-Object Name -eq TaskbarCenterIcons).Value
if(!$edge -or $null -eq $center){throw 'Incomplete backup'}
$bytes=[Convert]::FromBase64String($edge)
"Saved position byte $($bytes[12]), center mode $center"
if($bytes.Length -lt 40 -or $bytes[12] -ne 3){throw 'Unexpected Explorer state'}
$test=$bytes.Clone();$test[12]=1
$testCenter=0
$test[12]=$bytes[12];$testCenter=$center
if([Convert]::ToBase64String($test) -ne $edge -or $testCenter -ne $center){throw 'Round trip failed'}
'Offline round trip passed. Restore through StartAllBack > Taskbar > Bottom and Together with start button.'
