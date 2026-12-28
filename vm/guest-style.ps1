# Runs inside the lab guest with administrator rights. Registers, disables or removes
# Luma's styled mods with the guest's existing Windhawk. Refuses to run anywhere else.
param([ValidateSet('install','disable','undo')][string]$Do,[int]$Stage=0)
$ErrorActionPreference='Stop'
if($env:COMPUTERNAME -ne 'LUMA-XAML-LAB'){throw 'Guest only.'}
$style='C:\LumaLab\style'; $backup='C:\LumaLab\style-backup.json'
$person='HKCU:\Software\Microsoft\Windows\CurrentVersion\Themes\Personalize'
$home_=@("$env:ProgramFiles\Windhawk","${env:ProgramFiles(x86)}\Windhawk") | Where-Object {Test-Path "$_\windhawk.ini"} | Select-Object -First 1
if(!$home_){throw 'Windhawk is not installed in the guest.'}
$ini=@{}; Get-Content "$home_\windhawk.ini" | ForEach-Object {if($_ -match '^\s*(\w+)\s*=\s*(.+?)\s*$'){$ini[$matches[1]]=$matches[2]}}
if($ini.Portable -eq '1'){throw 'Portable Windhawk is not supported by this script.'}
$data=[Environment]::ExpandEnvironmentVariables($ini.AppDataPath)
$key='Registry::'+($ini.RegistryKey -replace '^HKLM\\','HKEY_LOCAL_MACHINE\' -replace '^HKCU\\','HKEY_CURRENT_USER\')+'\Engine\Mods'
if(!(Test-Path -LiteralPath $key)){throw "No mod key at $key"}
$mods=@(Get-Content "$style\mods.json" -Raw | ConvertFrom-Json | ForEach-Object {$_})
$accentKeys='HKEY_CURRENT_USER\Software\Microsoft\Windows\CurrentVersion\Explorer\Accent','HKEY_CURRENT_USER\Software\Microsoft\Windows\DWM'
$accentBackup='C:\LumaLab\accent-backup'
function Now{[int](([DateTimeOffset]::UtcNow.ToUnixTimeSeconds()) -band 0x7fffffff)}
if($Do -eq 'install'){
 if(!(Test-Path $backup)){
  $old=[ordered]@{mods=[ordered]@{};theme=[ordered]@{}}
  Get-ChildItem -LiteralPath $key | Where-Object {$_.PSChildName -notin $mods.id} | ForEach-Object {$old.mods[$_.PSChildName]=[int]$_.GetValue('Disabled',0)}
  foreach($n in 'AppsUseLightTheme','SystemUsesLightTheme'){$old.theme[$n]=(Get-ItemProperty $person).$n}
  $old | ConvertTo-Json -Depth 4 | Set-Content $backup -Encoding utf8
 }
 if($Stage -eq 1){
  # Two taskbar stylers cannot share Explorer, and the dock belongs at the bottom.
  foreach($n in (Get-ChildItem -LiteralPath $key).PSChildName){
   if(($n -replace '^local@','') -in 'luma-ember-taskbar-lab','taskbar-on-top','taskbar-start-button-position','taskbar-icon-size'){
    Set-ItemProperty -LiteralPath "$key\$n" Disabled 1 -Type DWord; "disabled $n"}
  }
  foreach($n in 'AppsUseLightTheme','SystemUsesLightTheme'){Set-ItemProperty $person $n 0 -Type DWord}
  # Neutral Windows accent, so toggles and selections match Luma. The user's own is exported first.
  if(!(Test-Path "$accentBackup-0.reg")){
   $i=0; foreach($n in $accentKeys){if(Test-Path "Registry::$n"){& reg.exe export $n "$accentBackup-$i.reg" /y | Out-Null};$i++}
  }
  $grey=0xF4,0xE4,0xCC,0xA6,0x7C,0x58,0x38,0x90
  $palette=[byte[]]@($grey | ForEach-Object {$_,$_,([Math]::Min(255,$_+4)),0})
  $a="Registry::$($accentKeys[0])"; if(!(Test-Path $a)){New-Item $a -Force | Out-Null}
  $abgr=[BitConverter]::ToInt32([byte[]](0xA6,0xA6,0xAA,0xFF),0)
  Set-ItemProperty $a AccentPalette $palette -Type Binary
  Set-ItemProperty $a AccentColorMenu $abgr -Type DWord; Set-ItemProperty $a StartColorMenu ([BitConverter]::ToInt32([byte[]](0x7C,0x7C,0x80,0xFF),0)) -Type DWord
  Set-ItemProperty "Registry::$($accentKeys[1])" AccentColor $abgr -Type DWord
  'neutral accent set'
 }
 $bin="$data\Engine\Mods\64"
 foreach($n in 'libc++','libunwind'){if(!(Test-Path "$bin\$n.whl")){Copy-Item "$style\$n.dll" "$bin\$n.whl";"added $n.whl"}}
 foreach($m in $mods | Where-Object stage -eq $Stage){
  $k="$key\$($m.id)"
  if(!$m.enabled){if(Test-Path -LiteralPath $k){Set-ItemProperty -LiteralPath $k Disabled 1 -Type DWord;"turned off $($m.id)"};continue}
  if(Test-Path -LiteralPath $k){Set-ItemProperty -LiteralPath $k Disabled 1 -Type DWord; Start-Sleep 3}
  if(!(Test-Path -LiteralPath "$bin\$($m.dll)")){Copy-Item -LiteralPath "$style\$($m.file)" "$bin\$($m.dll)"}
  Copy-Item -LiteralPath "$style\$($m.source)" "$data\ModsSource\$($m.id).wh.cpp" -Force
  if(!(Test-Path -LiteralPath $k)){New-Item -Path $k -Force | Out-Null}
  if(Test-Path -LiteralPath "$k\Settings"){Remove-Item -LiteralPath "$k\Settings" -Recurse}
  New-Item -Path "$k\Settings" -Force | Out-Null
  # .NET, because PowerShell would treat [0] in the value names as wildcards.
  $s=(Get-Item -LiteralPath "$k\Settings").PSPath -replace '^.*?::HKEY_LOCAL_MACHINE\\',''
  $rk=[Microsoft.Win32.Registry]::LocalMachine.OpenSubKey($s,$true)
  foreach($p in $m.settings.PSObject.Properties){
   if($p.Value -is [string]){$rk.SetValue($p.Name,$p.Value,'String')}else{$rk.SetValue($p.Name,[int]$p.Value,'DWord')}
  }
  $rk.Close()
  foreach($p in @{Include=$m.include;Exclude='';Architecture='x86-64';Version=$m.version;LibraryFileName=$m.dll}.GetEnumerator()){Set-ItemProperty -LiteralPath $k $p.Key $p.Value -Type String}
  Set-ItemProperty -LiteralPath $k SettingsChangeTime (Now) -Type DWord
  Set-ItemProperty -LiteralPath $k Disabled 0 -Type DWord
  "installed $($m.id) $($m.version)"
 }
}else{
 foreach($m in $mods | Where-Object {!$Stage -or $_.stage -eq $Stage}){
  if(Test-Path -LiteralPath "$key\$($m.id)"){Set-ItemProperty -LiteralPath "$key\$($m.id)" Disabled 1 -Type DWord;"disabled $($m.id)"}
 }
 if($Do -eq 'undo'){
  Start-Sleep 4
  foreach($m in $mods){
   if(Test-Path -LiteralPath "$key\$($m.id)"){Remove-Item -LiteralPath "$key\$($m.id)" -Recurse}
   Remove-Item -LiteralPath "$data\ModsSource\$($m.id).wh.cpp" -ErrorAction SilentlyContinue
  }
  if(Test-Path $backup){
   $old=Get-Content $backup -Raw | ConvertFrom-Json
   foreach($p in $old.mods.PSObject.Properties){if(Test-Path -LiteralPath "$key\$($p.Name)"){Set-ItemProperty -LiteralPath "$key\$($p.Name)" Disabled ([int]$p.Value) -Type DWord;"restored $($p.Name)"}}
   foreach($p in $old.theme.PSObject.Properties){if($null -ne $p.Value){Set-ItemProperty $person $p.Name ([int]$p.Value) -Type DWord}}
   Remove-Item $backup
  }
  Get-Item "$accentBackup-*.reg" -ErrorAction SilentlyContinue | ForEach-Object {& reg.exe import $_.FullName 2>$null;Remove-Item $_.FullName;'restored accent'}
 }
}
# Fresh processes give every surface a clean start. Windows restarts these itself.
Start-Sleep 2
Get-Process StartMenuExperienceHost,ShellHost,explorer -ErrorAction SilentlyContinue | Stop-Process -Force
