# Packs what was built into local\package\Luma.zip, with version.json beside it for the updater.
#   package.ps1 -Build 12 [-Channel main|nightly] [-To DIR]
param([Parameter(Mandatory)][int]$Build,[string]$Channel='main',[string]$To)
$ErrorActionPreference='Stop'
$repo=Split-Path $PSScriptRoot
if(!$To){$To="$repo\local\package"}
$in="$To\files"
if(Test-Path $To){Remove-Item $To -Recurse}
# Laid out like the repository, so install.ps1 works from both.
foreach($n in 'shell','menu','wallpaper','keys'){
 New-Item -ItemType Directory -Force "$in\local\$n"|Out-Null
 Copy-Item "$repo\local\$n\luma-$n.exe" "$in\local\$n"
}
foreach($n in 'assets','plugins','themes'){Copy-Item "$repo\$n" "$in\$n" -Recurse}
New-Item -ItemType Directory "$in\install"|Out-Null
Copy-Item "$repo\install\install.ps1","$repo\install\update.ps1","$repo\install\keys.ps1" "$in\install"
Set-Content "$in\Install Luma.cmd" "@powershell -NoProfile -ExecutionPolicy Bypass -File `"%~dp0install\install.ps1`"","@pause"
$v=[ordered]@{build=$Build;channel=$Channel}
$v|ConvertTo-Json|Set-Content "$in\version.json"
Compress-Archive "$in\*" "$To\Luma.zip"
$v.sha256=(Get-FileHash "$To\Luma.zip" -Algorithm SHA256).Hash
$v|ConvertTo-Json|Set-Content "$To\version.json"
Remove-Item $in -Recurse
"Build $Build ($Channel) is in $To"
