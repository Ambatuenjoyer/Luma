# Gives the real File Explorer and Windows Settings the look of Luma, through two Windhawk add-ons.
#   install\windows-look.ps1           apply; asks for administrator rights, because Windhawk keeps its settings there
#   install\windows-look.ps1 -Remove   put back the settings the add-ons had before
# Optional, and not part of Luma's setup. First install Windhawk (https://windhawk.net), and in it "Windows 11 File
# Explorer Styler" and "Windows 11 Settings Styler". This script only fills in their settings and downloads nothing.
param([switch]$Remove,[switch]$Elevated)
$ErrorActionPreference='Stop'
$me=New-Object Security.Principal.WindowsPrincipal([Security.Principal.WindowsIdentity]::GetCurrent())
if(!$me.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)){
 $a="-NoProfile -ExecutionPolicy Bypass -File `"$PSCommandPath`" -Elevated";if($Remove){$a+=' -Remove'}
 $p=Start-Process powershell.exe $a -Verb RunAs -Wait -PassThru
 if($p.ExitCode){throw 'This did not work. The other window said why.'}
 return
}
try{
 $dir="$env:ProgramFiles\Windhawk"
 if(!(Test-Path "$dir\windhawk.ini")){throw 'Windhawk is not installed. Get it from https://windhawk.net'}
 $ini=@{};Get-Content "$dir\windhawk.ini"|ForEach-Object{if($_ -match '^\s*(\w+)\s*=\s*(.+?)\s*$'){$ini[$matches[1]]=$matches[2]}}
 if($ini.Portable -eq '1' -or $ini.RegistryKey -notlike 'HKLM\*'){throw 'Only an installed Windhawk works, not the portable one.'}
 $root=$ini.RegistryKey.Substring(5)+'\Engine\Mods'

 $t=Get-Content "$(Split-Path $PSScriptRoot)\themes\graphite.json" -Raw|ConvertFrom-Json
 $quiet='#2B2B30' # behind the selected entry, as in Luma's menus
 $mods=[ordered]@{
  'windows-11-file-explorer-styler'=[ordered]@{theme='Translucent Explorer11';backgroundTranslucentEffect='micaAlt';controlStyles=@(
   # Tabs become the same pills as the groups in the top bar.
   @{target='TabViewItem > Grid#LayoutRoot@CommonStates';styles=@('CornerRadius=14','Margin=2,3,2,3','Background@Normal:=<SolidColorBrush Color="#0AFFFFFF"/>','Background@PointerOver:=<SolidColorBrush Color="#1AFFFFFF"/>','Background@Selected:=<SolidColorBrush Color="#2EFFFFFF"/>','Background@PointerOverSelected:=<SolidColorBrush Color="#38FFFFFF"/>','BackgroundTransition:=<BrushTransition Duration="0:0:0.15"/>')},
   @{target='TabViewItem > Grid#LayoutRoot > Canvas';styles=@('Visibility=Collapsed')},
   @{target='TabViewItem > Grid#LayoutRoot > Grid#TabContainer';styles=@('Background=Transparent','BorderThickness=0')},
   @{target='Border#BottomBorderLine, Grid#TabContainerGrid > Border#LeftBottomBorderLine, Grid#TabContainerGrid > Border#RightBottomBorderLine';styles=@('Visibility=Collapsed')},
   @{target='Grid#TabContainerGrid > Border > Button#AddButton';styles=@('CornerRadius=12')})}
  # Black with dark rounded plates and an icon rail. Its color comes from the accent, which is Luma's soft white here.
  'windows-11-settings-styler'=[ordered]@{theme='OLED_variant_SystemAscent';themeResourceVariables=@("SystemAccentColor=$($t.accent)","SystemAccentColorDark3=$quiet")}
 }
 # Windhawk stores nested settings flat: controlStyles[0].styles[1]
 function Flatten($v,$name,$to){
  if($v -is [Collections.IDictionary]){foreach($k in $v.Keys){Flatten $v[$k] $(if($name){"$name.$k"}else{$k}) $to}}
  elseif($v -is [array]){for($i=0;$i -lt $v.Count;$i++){Flatten $v[$i] "$name[$i]" $to}}
  else{$to[$name]=$v}
 }
 # .NET, because PowerShell takes the [0] in these names for wildcards.
 function Copy-Values($from,$to){foreach($n in $from.GetValueNames()){$to.SetValue($n,$from.GetValue($n,$null,'DoNotExpandEnvironmentNames'),$from.GetValueKind($n))}}
 $hklm=[Microsoft.Win32.RegistryKey]::OpenBaseKey('LocalMachine','Registry64')
 $missing=@()
 foreach($id in $mods.Keys){
  $k=$hklm.OpenSubKey("$root\$id",$true)
  if(!$k){$missing+=$id;continue}
  $saved=$k.OpenSubKey('LumaBefore')
  if($Remove){
   if(!$saved){"$id was not changed by Luma.";continue}
   $k.DeleteSubKeyTree('Settings',$false);$s=$k.CreateSubKey('Settings');Copy-Values $saved $s
   $saved.Close();$k.DeleteSubKeyTree('LumaBefore')
  }else{
   if(!$saved){$b=$k.CreateSubKey('LumaBefore');$old=$k.OpenSubKey('Settings');if($old){Copy-Values $old $b;$old.Close()};$b.Close()}
   $flat=[ordered]@{};Flatten $mods[$id] '' $flat
   $k.DeleteSubKeyTree('Settings',$false);$s=$k.CreateSubKey('Settings')
   foreach($n in $flat.Keys){$s.SetValue($n,[string]$flat[$n],'String')}
  }
  $s.Close()
  # Windhawk watches this value and reloads the settings while Explorer runs.
  $k.SetValue('SettingsChangeTime',[int]([DateTimeOffset]::UtcNow.ToUnixTimeSeconds() -band 0x7fffffff),'DWord')
  if($k.GetValue('Disabled',0)){"$id is switched off in Windhawk."}
  $k.Close();"$id`: $(if($Remove){'as before'}else{'Luma look set'})"
 }
 if($missing -and !$Remove){throw "Install in Windhawk first, then run this again: $($missing -join ', ')"}
 if(!$Remove){'Close and reopen File Explorer and Settings to see it.'}
}catch{
 if(!$Elevated){throw}
 Write-Host $_.Exception.Message -ForegroundColor Red;Read-Host 'Enter closes this window';exit 1
}
