# Gives LibreWolf Luma's look. The LibreWolf plugin in the top bar runs it.
#   theme.ps1                    put the look on; an earlier chrome folder is kept as chrome-before-luma
#   theme.ps1 -Remove            take it off again and bring that folder back
#   theme.ps1 -ProfilePath DIR   use this profile, for example of a portable copy (in LibreWolf: about:support, Profile Folder)
#   theme.ps1 -Tell              say in a window how it went
param([switch]$Remove, [string]$ProfilePath, [switch]$Tell)
$ErrorActionPreference = 'Stop'
$said = @()
function Say($t) { $script:said += $t; if (-not $Tell) { Write-Host $t } }
function Show($sign) { if ($Tell) { [void](New-Object -ComObject WScript.Shell).Popup($said -join "`n`n", 0, 'Luma', $sign + 65536) } } # 65536: in front of other windows
trap { if ($Tell) { $said = @($_.Exception.Message); Show 48; exit 1 } else { break } }
$here = Split-Path -Parent $MyInvocation.MyCommand.Path

function Find-LibreWolfProfile {
  $root = Join-Path $env:APPDATA 'librewolf'
  $ini = Join-Path $root 'profiles.ini'
  if (-not (Test-Path -LiteralPath $ini)) { throw 'No LibreWolf profile found. Start LibreWolf once, or give the folder with -ProfilePath (in LibreWolf: about:support, Profile Folder).' }
  $sections = @(); $now = $null
  foreach ($line in Get-Content -LiteralPath $ini -Encoding UTF8) {
    if ($line -match '^\[(.+)\]$') { $now = @{ Section = $Matches[1] }; $sections += $now }
    elseif ($now -and $line -match '^([^=]+)=(.*)$') { $now[$Matches[1]] = $Matches[2] }
  }
  # An [Install...] entry names the profile this copy of LibreWolf opens; Default=1 is the older way.
  $path = $sections | Where-Object { $_.Section -like 'Install*' -and $_.Default } | ForEach-Object { $_.Default } | Select-Object -First 1
  if (-not $path) { $path = $sections | Where-Object { $_.Section -like 'Profile*' -and $_.Default -eq '1' } | ForEach-Object { $_.Path } | Select-Object -First 1 }
  if (-not $path) { $path = $sections | Where-Object { $_.Section -like 'Profile*' } | ForEach-Object { $_.Path } | Select-Object -First 1 }
  if (-not $path) { throw 'profiles.ini names no profile. Give the folder with -ProfilePath.' }
  if ([IO.Path]::IsPathRooted($path)) { return $path }
  return Join-Path $root $path
}

if (-not $ProfilePath) { $ProfilePath = Find-LibreWolfProfile }
if (-not (Test-Path -LiteralPath $ProfilePath -PathType Container)) { throw "Profile folder not found: $ProfilePath" }
$ProfilePath = (Resolve-Path -LiteralPath $ProfilePath).ProviderPath
$chrome = Join-Path $ProfilePath 'chrome'
$backup = Join-Path $ProfilePath 'chrome-before-luma'
$mark = Join-Path $chrome 'luma.css'          # only our own chrome folder has this file
$userjs = Join-Path $ProfilePath 'user.js'
$utf8 = New-Object Text.UTF8Encoding($false)

# user.js: only the lines between our two marks are ever touched.
$old = ''
if (Test-Path -LiteralPath $userjs) { $old = [IO.File]::ReadAllText($userjs) }
$rest = [regex]::Replace($old, '(?s)// Luma theme: begin.*?// Luma theme: end\r?\n?', '')

if ($Remove) {
  if (Test-Path -LiteralPath $mark) { Remove-Item -LiteralPath $chrome -Recurse -Force }
  if ((Test-Path -LiteralPath $backup) -and -not (Test-Path -LiteralPath $chrome)) { Move-Item -LiteralPath $backup -Destination $chrome }
  if ($rest.Trim()) { [IO.File]::WriteAllText($userjs, $rest, $utf8) } elseif (Test-Path -LiteralPath $userjs) { Remove-Item -LiteralPath $userjs }
  # LibreWolf keeps what user.js once set in prefs.js, so the dark setting has to go there too. It rewrites that file on exit.
  $prefs = Join-Path $ProfilePath 'prefs.js'
  if (Get-Process -Name librewolf -ErrorAction SilentlyContinue) { Say 'LibreWolf is open. Close it and do this once more, so that the dark setting goes too.' }
  elseif (Test-Path -LiteralPath $prefs) {
    $text = [IO.File]::ReadAllText($prefs)
    [IO.File]::WriteAllText($prefs, [regex]::Replace($text, '(?m)^user_pref\("ui\.systemUsesDarkTheme",.*\r?\n', ''), $utf8)
  }
  Say "Luma's look is off. Your LibreWolf looks as before the next time it starts."
  Show 64
  return
}

if (Test-Path -LiteralPath $chrome) {
  if (Test-Path -LiteralPath $mark) { Remove-Item -LiteralPath $chrome -Recurse -Force }
  elseif (Test-Path -LiteralPath $backup) { throw "Both 'chrome' and 'chrome-before-luma' exist in $ProfilePath. Move one of them away first." }
  else { Move-Item -LiteralPath $chrome -Destination $backup; Say 'Your earlier chrome folder is kept as chrome-before-luma.' }
}
Copy-Item -LiteralPath (Join-Path $here 'chrome') -Destination $chrome -Recurse
if ($rest -and -not $rest.EndsWith("`n")) { $rest += "`r`n" }
[IO.File]::WriteAllText($userjs, $rest + [IO.File]::ReadAllText((Join-Path $here 'user.js')), $utf8)
Say "LibreWolf has Luma's look. Close it completely and open it again to see it."
Show 64
