# Compiles the upstream Windhawk mods (unmodified, GPL-3.0) and turns a Luma theme
# into their settings. Writes only to local\style. Installs nothing.
#   powershell -File style\build.ps1 [-Theme themes\graphite.json] [-SettingsOnly]
param([string]$Theme="$PSScriptRoot\..\themes\graphite.json",[switch]$SettingsOnly,[string]$Only='*')
$ErrorActionPreference='Stop'
$repo=Split-Path $PSScriptRoot
$src="$repo\local\mods"; $kit="$repo\local\windhawk-1.7.3"; $out="$repo\local\style"
New-Item -ItemType Directory -Force $out | Out-Null
$t=Get-Content $Theme -Raw | ConvertFrom-Json
$dockr=[int]$t.radius+6
$surface=$t.surface.TrimStart('#'); $accent=$t.accent; $idle=$t.inactive; $r=[int]$t.radius
$a='{0:X2}' -f [int][Math]::Round($t.opacity*2.55)
$blur="<WindhawkBlur BlurAmount=`"$($t.blur)`" TintColor=`"#$a$surface`" FallbackColor=`"#FF$surface`"/>"
$line='<SolidColorBrush Color="#1FFFFFFF"/>'

# enabled=0: kept for the variant that restyles the Windows taskbar. Luma's own dock replaces it now.
# Pinned to windhawk-mods commit e3d1dacf1d49e4e88656259bbc2f0d44e532d03b.
$mods=@(
 @{id='windows-11-taskbar-styler';enabled=0;version='1.11.2';stage=1;include='explorer.exe'
   sha='91ff9039dfb79dd0c838ddab448329c7c5a8fea48919f3e6363387d3e2380e23'
   libs='-lcomctl32 -lgdi32 -lole32 -loleaut32 -lruntimeobject -lshlwapi'
   settings=[ordered]@{theme='DockLike';clickThroughTaskbar=1;xamlDiagnosticsHandling='block'
    styleConstants=@("DockBackground=$blur",'DockTopGap=2','DockBottomGap=6')
    controlStyles=@(
     @{target='Taskbar.TaskbarFrame > Grid#RootGrid > Taskbar.TaskbarBackground > Grid';styles=@("CornerRadius=$dockr","BorderBrush:=$line",'BorderThickness=1')},
     @{target='StackPanel#SystemTrayFrameGrid, Grid#SystemTrayFrameGrid';styles=@("CornerRadius=$dockr")},
     # The top bar already has the clock, network and volume. Widgets leave an empty slot in the dock.
     @{target='SystemTray.OmniButton';styles=@('Visibility=Collapsed')},
     @{target='Taskbar.AugmentedEntryPointButton#AugmentedEntryPointButton';styles=@('Visibility=Collapsed')},
     @{target='Taskbar.TaskListLabeledButtonPanel@RunningIndicatorStates > Rectangle#RunningIndicator';styles=@("Fill=$idle",'RadiusX=2','RadiusY=2','Height=3','Width=6',"Fill@ActiveRunningIndicator=$accent",'Width@ActiveRunningIndicator=18')})}},
 @{id='windows-11-start-menu-styler';version='1.8';stage=1;include='StartMenuExperienceHost.exe|SearchHost.exe|SearchApp.exe'
   sha='23cc778d1a99802f0d1a1838176704a2ef9fd4dfbe9821e74ab25f8fa86eb0d5'
   libs='-lcomctl32 -lole32 -loleaut32 -lruntimeobject -lshlwapi -lversion'
   settings=[ordered]@{theme='TranslucentStartMenu';styleConstants=@("CommonBgBrush=$blur")
    controlStyles=@(
     @{target='Border#AcrylicBorder';styles=@("BorderBrush:=$line",'BorderThickness=1')},
     @{target='MenuFlyoutPresenter > Border';styles=@("Background:=$blur","CornerRadius=$r")})
    themeResourceVariables=@("SystemAccentColor=$accent")}},
 @{id='windows-11-notification-center-styler';version='1.8';stage=1;include='ShellExperienceHost.exe|ShellHost.exe'
   sha='bde7d763e1d2e2f0be98c6ca6d85d65796975d6005405c5bdb388f565075d1ac'
   libs='-lcomctl32 -lole32 -loleaut32 -lruntimeobject -lshlwapi'
   settings=[ordered]@{theme='TranslucentShell';styleConstants=@("CommonBgBrush=$blur")
    controlStyles=@(
     @{target='Grid#NotificationCenterGrid, Grid#CalendarCenterGrid, Grid#ControlCenterRegion';styles=@("BorderBrush:=$line",'BorderThickness=1')},
     @{target='MenuFlyoutPresenter > Border';styles=@("Background:=$blur","CornerRadius=$r")})
    themeResourceVariables=@("SystemAccentColor=$accent")}},
 @{id='windows-11-file-explorer-styler';version='1.7.2';stage=2;include='explorer.exe'
   sha='0ebcaded0bcc97b13aaad4be192a5890baab8887aa3c9fc11b903ac47276aa00'
   libs='-lcomctl32 -ld2d1 -ldwmapi -lgdi32 -lmsimg32 -lole32 -loleaut32 -lruntimeobject -lshlwapi -luxtheme'
   settings=[ordered]@{theme='Translucent Explorer11';backgroundTranslucentEffect='micaAlt';explorerFrameContainerHeight=0;xamlDiagnosticsHandling='block'
    # Tabs become the same pills as the groups in the top bar, and fade between states.
    controlStyles=@(
     @{target='TabViewItem > Grid#LayoutRoot@CommonStates';styles=@('CornerRadius=14','Margin=2,3,2,3','Background@Normal:=<SolidColorBrush Color="#0AFFFFFF"/>','Background@PointerOver:=<SolidColorBrush Color="#1AFFFFFF"/>','Background@Selected:=<SolidColorBrush Color="#2EFFFFFF"/>','Background@PointerOverSelected:=<SolidColorBrush Color="#38FFFFFF"/>','BackgroundTransition:=<BrushTransition Duration="0:0:0.15"/>')},
     @{target='TabViewItem > Grid#LayoutRoot > Canvas';styles=@('Visibility=Collapsed')},
     @{target='TabViewItem > Grid#LayoutRoot > Grid#TabContainer';styles=@('Background=Transparent','BorderThickness=0')},
     @{target='Border#BottomBorderLine, Grid#TabContainerGrid > Border#LeftBottomBorderLine, Grid#TabContainerGrid > Border#RightBottomBorderLine';styles=@('Visibility=Collapsed')},
     @{target='Grid#TabContainerGrid > Border > Button#AddButton';styles=@('CornerRadius=12')})}},
 # No licence in the file, so MIT by the repository's README. Uses the Taskbar.View.dll symbols already in the guest.
 @{id='taskbar-dock-animation';enabled=0;version='1.9.3';stage=2;include='explorer.exe'
   sha='3fcb507cf106278af51aa1b260874a577ed3ff1fbfa6e06481a32b5b05cbfb4a'
   libs='-lole32 -loleaut32 -lruntimeobject -lshcore -lwindowsapp -luser32'
   settings=[ordered]@{AnimationType=0;MaxScale=125;EffectRadius=90;SpacingFactor=40;BounceDelay=500;FocusDuration=150;MirrorForTopTaskbar=0;DisableVerticalBounce=0;TaskbarLabelsMode=0;ExcludeSystemButtonsMode=0;LerpSpeed=60;DisableBounce=1}},
 @{id='explorer-translucent-menus';version='1.4.1';stage=2;include='explorer.exe'
   sha='c43e5838aaae63334fd529154a2eb88dd34e3ab9cec14a206e22ac18d9d6a797'
   libs='-ldwmapi -luxtheme -lgdi32 -ladvapi32 -lcomctl32 -lmsimg32'
   settings=[ordered]@{materialsAndTint=@{backgroundEffect='acrylic';theme='dark';matchMenuForeground=1;tintOpacity=[int]$t.opacity;lightTint='#F5F5F5';darkTint="#$surface"}
    hoverHighlight=@{highlightOpacity=28;highlightColor=$accent;highlightRadius=6;highlightInset=2;alignUahHighlight=1;selectionFade='instant';selectionFadeDuration=350;selectionFadeMultiple=0}
    cornerStyle='round';hideMenuBorder=1;borderColor='native';styleWindowMenu=1;styleFileInfoTips=1;styleNavigationTooltips=1;styleStatusBarTooltips=1
    tooltipPaddingX=0;tooltipPaddingY=0;repairIcons=1;removeIconBackground=1;ctrlBypass=0}}
)
# Windhawk stores nested settings flat: controlStyles[0].styles[1]
function Flatten($v,$name,$to){
 if($v -is [Collections.IDictionary]){foreach($k in $v.Keys){Flatten $v[$k] $(if($name){"$name.$k"}else{$k}) $to}}
 elseif($v -is [array]){for($i=0;$i -lt $v.Count;$i++){Flatten $v[$i] "$name[$i]" $to}}
 else{$to[$name]=$v}
}
$jobs=@()
$list=foreach($m in $mods){
 $file="$src\$($m.id).wh.cpp"
 if((Get-FileHash $file).Hash -ne $m.sha){throw "$($m.id): source differs from the pinned version."}
 $id="local@$($m.id)"; $dll="${id}_$($m.version)_luma.dll"
 $flat=[ordered]@{}; Flatten $m.settings '' $flat
 if(!$SettingsOnly -and $m.id -like $Only){
  $rsp="$out\$($m.id).rsp"
  $q={param($p) '"'+($p -replace '\\','/')+'"'}
  @('-std=c++23','-O2','-shared','-DUNICODE','-D_UNICODE','-DWINVER=0x0A00','-D_WIN32_WINNT=0x0A00','-D_WIN32_IE=0x0A00','-DNTDDI_VERSION=0x0A000008',
   '-D__USE_MINGW_ANSI_STDIO=0','-DWH_MOD',"-DWH_MOD_ID=L\`"$id\`"","-DWH_MOD_VERSION=L\`"$($m.version)\`"",
   (& $q "$kit\Engine\`$R1\64\windhawk.lib"),'-x','c++',(& $q $file),'-include','windhawk_api.h','-target','x86_64-w64-mingw32',
   '-Wl,--export-all-symbols','-o',(& $q "$out\$dll"),$m.libs) | Set-Content $rsp -Encoding ascii
  $p=Start-Process "$kit\Compiler\bin\clang++.exe" -ArgumentList "@`"$rsp`"" -WorkingDirectory "$kit\Compiler" -PassThru -WindowStyle Hidden -RedirectStandardError "$out\$($m.id).log"
  [void]$p.Handle   # keeps ExitCode readable
  $jobs+=@{p=$p;id=$m.id}
 }
 [ordered]@{id=$id;enabled=[int]($m.enabled -ne 0);built="$out\$dll";file=$dll;source="$($m.id).wh.cpp";dll=$dll;version=$m.version;stage=$m.stage;include=$m.include;settings=$flat}
}
foreach($j in $jobs){$j.p.WaitForExit();"$($j.id): exit $($j.p.ExitCode)";if($j.p.ExitCode){Get-Content "$out\$($j.id).log" -TotalCount 15;$bad=1}}
foreach($m in $list){
 # Named by content, so an update never has to overwrite a DLL that Windows still has loaded.
 $m.dll=$m.file -replace '_luma\.dll$',"_$((Get-FileHash -LiteralPath $m.built).Hash.Substring(0,8).ToLower())_luma.dll"
 $m.Remove('built')
}
[IO.File]::WriteAllText("$out\mods.json",(ConvertTo-Json @($list) -Depth 5))
if($bad){exit 1}
