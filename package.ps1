$ErrorActionPreference='Stop'
Set-Location $PSScriptRoot
$base='local/taskbar-upstream.cpp'
if((Get-FileHash $base).Hash -ne '91FF9039DFB79DD0C838DDAB448329C7C5A8FEA48919F3E6363387D3E2380E23'){throw 'Unreviewed source revision'}
& .\target\release\luma-core.exe native
if($LASTEXITCODE){throw 'No validated active theme or safe mode is enabled'}
$source=[IO.File]::ReadAllText((Resolve-Path $base)).Replace("`r`n","`n")
function Edit-Once([string]$from,[string]$to){
 if($script:source.Split([string[]]@($from),[StringSplitOptions]::None).Count -ne 2){throw "Unexpected upstream anchor $from"}
 $script:source=$script:source.Replace($from,$to)
}
Edit-Once '// @id              windows-11-taskbar-styler' '// @id              luma-ember-taskbar-lab'
Edit-Once '// @name            Windows 11 Taskbar Styler' '// @name            Luma Ember | Explorer XAML lab'
Edit-Once '// @version         1.11.2' '// @version         0.1.0'
Edit-Once '// @author          m417z' '// @author          Luma project, derived from m417z'
Edit-Once '// @description     Customize the taskbar with themes contributed by others or create your own' '// @description     Original taskbar surface and running indicators. Isolated lab only.'
Edit-Once '-lruntimeobject -lshlwapi' '-lruntimeobject -lshlwapi -ladvapi32'
$header=(@('local/theme.hpp','native/visual.hpp','native/lab.hpp') | ForEach-Object {Get-Content $_ -Raw}) -join "`n"
Edit-Once '#define WH_WINRT_WINUI2' ($header+"`n#define WH_WINRT_WINUI2")
Edit-Once 'BOOL Wh_ModInit() {' ('BOOL Wh_ModInit() {'+"`n"+'    if (!luma_shell::lab_only()) { Wh_Log(L"Luma lab gate closed"); return FALSE; }')
$anchor="void ApplyCustomizations(ElementId elementId,`n                         FrameworkElement element,`n                         PCWSTR fallbackClassName) {"
Edit-Once $anchor ($anchor+"`n"+'    luma_shell::added(static_cast<uint64_t>(elementId),element);')
Edit-Once 'void CleanupCustomizations(ElementId elementId) {' ('void CleanupCustomizations(ElementId elementId) {'+"`n"+'    luma_shell::remove(static_cast<uint64_t>(elementId));')
Edit-Once 'void UninitializeForCurrentThread() {' ('void UninitializeForCurrentThread() {'+"`n"+'    luma_shell::reset();')
Edit-Once '// ==WindhawkModReadme==' ("// Luma project modifications 2026-12-27. GPL-3.0-only. Based on windows-11-taskbar-styler 1.11.2.`n// ==WindhawkModReadme==")
foreach($needle in 'luma_shell::added(','luma_shell::remove(','luma_shell::reset(','luma_shell::lab_only('){
 if([regex]::Matches($source,[regex]::Escape($needle)).Count -ne 1){throw "Integration mismatch $needle"}
}
New-Item -ItemType Directory -Force local/guest | Out-Null
[IO.File]::WriteAllText("$PWD\local\guest\luma-ember-taskbar-lab.wh.cpp",$source,[Text.UTF8Encoding]::new($false))
Copy-Item vm/COPYING.txt,vm/README.md,native/visual.hpp,native/lab.hpp,native/test.cpp,native/test.manifest,local/theme.hpp local/guest
& .\target\release\luma-core.exe export | Set-Content local/guest/theme.json -Encoding utf8
if($LASTEXITCODE){throw 'Theme export failed'}
$names=@('COPYING.txt','README.md','visual.hpp','lab.hpp','test.cpp','test.manifest','theme.hpp','theme.json','luma-ember-taskbar-lab.wh.cpp')
$files=$names | ForEach-Object {Get-Item "local/guest/$_"}
$files | ForEach-Object {"$((Get-FileHash $_.FullName).Hash)  $($_.Name)"} | Set-Content local/guest/SHA256SUMS.txt -Encoding ascii
Compress-Archive -LiteralPath ($files.FullName+@("$PWD\local\guest\SHA256SUMS.txt")) -DestinationPath Luma-Ember-VM.zip -Force
Get-FileHash Luma-Ember-VM.zip

