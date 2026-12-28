$ErrorActionPreference='Stop'
$root=Join-Path $PSScriptRoot ('local/backup-'+(Get-Date -Format yyyyMMdd-HHmmss-fff))
New-Item -ItemType Directory $root | Out-Null
$targets=[ordered]@{
 'Software\Microsoft\Windows\CurrentVersion\Themes\Personalize'='AppsUseLightTheme SystemUsesLightTheme EnableTransparency ColorPrevalence'
 'Software\Microsoft\Windows\DWM'='AccentColor ColorPrevalence AccentColorInactive'
 'Software\Microsoft\Windows\CurrentVersion\Explorer\Advanced'='TaskbarAl ShowTaskViewButton TaskbarDa TaskbarGlomLevel'
 'Software\Microsoft\Windows\CurrentVersion\Search'='SearchboxTaskbarMode'
 'Control Panel\Desktop'='WallPaper WallpaperStyle TileWallpaper'
 'Software\Microsoft\Windows\CurrentVersion\Explorer\StuckRects3'='Settings'
 'Software\StartIsBack'='*'
}
$values=foreach($key in $targets.Keys){
 $k=[Microsoft.Win32.Registry]::CurrentUser.OpenSubKey($key,$false)
 if(!$k){throw "Missing or inaccessible key $key"}
 try {
  $names=$k.GetValueNames()
  $list=if($targets[$key] -eq '*'){$names}else{$targets[$key].Split(' ')}
  foreach($n in $list){
   $exists=$names -contains $n
   $kind=$null;$value=$null
   if($exists){
    $kind=$k.GetValueKind($n).ToString()
    $value=$k.GetValue($n,$null,[Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames)
    if($kind -eq 'Binary'){$value=[Convert]::ToBase64String($value)}
   }
   [pscustomobject]@{HKCU=$key;Name=$n;Present=$exists;Kind=$kind;Value=$value}
  }
 } finally {$k.Dispose()}
}
$values | ConvertTo-Json -Depth 6 | Set-Content "$root/registry.json" -Encoding utf8
foreach($name in 'build','shell','display'){Copy-Item "$PSScriptRoot/local/$name.json" $root}
$files=Get-ChildItem $root -File
$files | ForEach-Object {[pscustomobject]@{File=$_.Name;SHA256=(Get-FileHash $_.FullName).Hash}} | ConvertTo-Json | Set-Content "$root/manifest.json"
foreach($item in (Get-Content "$root/manifest.json" -Raw | ConvertFrom-Json)){
 if((Get-FileHash (Join-Path $root $item.File)).Hash -ne $item.SHA256){throw 'Backup mismatch'}
}
"$root verified $($values.Count) entries"
$values | Where-Object Name -in 'Disabled','LegacyTaskbar','TaskbarStyle' | Format-Table

