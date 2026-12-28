# Tries install\windows-look.ps1 against a made-up Windhawk. Only on the build machine: it writes to HKLM and Program Files.
$ErrorActionPreference='Stop'
if(!$env:GITHUB_ACTIONS){throw 'Only for the build machine.'}
$dir="$env:ProgramFiles\Windhawk";$root='SOFTWARE\Windhawk\Engine\Mods';$script="$(Split-Path $PSScriptRoot)\install\windows-look.ps1"
function Check($ok,$what){if(!$ok){throw "Failed: $what"};"ok  $what"}
New-Item -ItemType Directory -Force $dir|Out-Null
"[Storage]`r`nPortable=0`r`nRegistryKey=HKLM\SOFTWARE\Windhawk"|Set-Content "$dir\windhawk.ini"
$hklm=[Microsoft.Win32.RegistryKey]::OpenBaseKey('LocalMachine','Registry64')
try{
 $ex="$root\windows-11-file-explorer-styler";$se="$root\windows-11-settings-styler"
 $s=$hklm.CreateSubKey("$ex\Settings");$s.SetValue('theme','Matter');$s.SetValue('controlStyles[0].target','Mine');$s.SetValue('explorerFrameContainerHeight',87,'DWord');$s.Close()
 $said='';try{& $script|Out-Null}catch{$said=$_.Exception.Message}
 Check ($said -like '*windows-11-settings-styler*') 'a missing add-on is named'
 $hklm.CreateSubKey($se).Close()
 & $script;& $script   # twice: the second run must not save Luma's own settings as the old ones
 $s=$hklm.OpenSubKey("$ex\Settings")
 Check ($s.GetValue('theme') -eq 'Translucent Explorer11') 'Explorer theme'
 Check ($s.GetValue('controlStyles[0].styles[0]') -eq 'CornerRadius=14') 'nested styles are flat'
 Check ($s.GetValue('controlStyles[4].styles[0]') -eq 'CornerRadius=12') 'a single style keeps its number'
 $s.Close();$s=$hklm.OpenSubKey("$se\Settings")
 Check ($s.GetValue('themeResourceVariables[0]') -match '^SystemAccentColor=#[0-9A-F]{6}$') 'Settings accent'
 $s.Close();$k=$hklm.OpenSubKey($ex);Check ($k.GetValue('SettingsChangeTime') -gt 0) 'Windhawk is told';$k.Close()
 & $script -Remove
 $s=$hklm.OpenSubKey("$ex\Settings")
 Check ($s.ValueCount -eq 3 -and $s.GetValue('theme') -eq 'Matter' -and $s.GetValue('controlStyles[0].target') -eq 'Mine' -and $s.GetValue('explorerFrameContainerHeight') -eq 87) 'the old settings are back'
 $s.Close();$s=$hklm.OpenSubKey("$se\Settings");Check ($s.ValueCount -eq 0) 'Settings is plain again';$s.Close()
}finally{$hklm.DeleteSubKeyTree('SOFTWARE\Windhawk',$false);Remove-Item $dir -Recurse -Force}
