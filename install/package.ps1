# Packs what was built into local\package\Luma.zip, with version.json beside it for the updater.
#   package.ps1 -Build 12 [-Version 1.1.3] [-Channel main|nightly] [-To DIR] [-Setup]   -Setup also makes Luma-Setup.exe, with Inno Setup 6
param([Parameter(Mandatory)][int]$Build,[string]$Version,[string]$Channel='main',[string]$To,[switch]$Setup)
$ErrorActionPreference='Stop'
$repo=Split-Path $PSScriptRoot
if(!$To){$To="$repo\local\package"}
$in="$To\files"
$base=(Get-Content "$repo\VERSION" -TotalCount 1).Trim()
if(!$Version){$Version="$base.$Build"}
if(Test-Path $To){Remove-Item $To -Recurse}
# Laid out like the repository, so install.ps1 works from both.
foreach($n in 'shell','menu','wallpaper','keys'){
 New-Item -ItemType Directory -Force "$in\local\$n"|Out-Null
 Copy-Item "$repo\local\$n\luma-$n.exe" "$in\local\$n"
}
foreach($n in 'core','agent'){
 New-Item -ItemType Directory -Force "$in\local\$n"|Out-Null
 Copy-Item "$repo\local\$n\*" "$in\local\$n" -Recurse -Force -Exclude '*.pdb'
}
foreach($n in 'assets','plugins','themes'){Copy-Item "$repo\$n" "$in\$n" -Recurse}
New-Item -ItemType Directory "$in\install"|Out-Null
Copy-Item "$repo\install\install.ps1","$repo\install\update.ps1","$repo\install\keys.ps1" "$in\install"
$v=[ordered]@{build=$Build;version=$Version;channel=$Channel}
$v|ConvertTo-Json|Set-Content "$in\version.json"
Compress-Archive "$in\*" "$To\Luma.zip"
$v.sha256=(Get-FileHash "$To\Luma.zip" -Algorithm SHA256).Hash
$v|ConvertTo-Json|Set-Content "$To\version.json"
Remove-Item $in -Recurse
if($Setup){
 $iscc="${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe","$env:ProgramFiles\Inno Setup 6\ISCC.exe","$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe"|Where-Object{Test-Path $_}|Select-Object -First 1
 if(!$iscc){throw 'Inno Setup 6 is missing: winget install JRSoftware.InnoSetup'}
 & $iscc /Qp "/DVersion=$Version" "/DNumbers=$base.0.$Build" "/DZip=$((Resolve-Path $To).Path)\Luma.zip" "/O$((Resolve-Path $To).Path)" "$PSScriptRoot\setup.iss"
 if($LASTEXITCODE){throw 'Luma-Setup.exe was not built.'}
}
"Luma $Version (build $Build, $Channel) is in $To"
