param([string]$OmniLedDirectory)
$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
if (-not (Get-Command dotnet -ErrorAction SilentlyContinue)) { throw 'Install the .NET SDK first: winget install Microsoft.DotNet.SDK.8' }
$compiler = @("${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe", "$env:ProgramFiles\Inno Setup 6\ISCC.exe", "$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe") | Where-Object { Test-Path $_ } | Select-Object -First 1
if (-not $compiler) { throw 'Install Inno Setup 6 first: winget install JRSoftware.InnoSetup' }
if (-not $OmniLedDirectory) {
    $OmniLedDirectory = @("$PSScriptRoot\OLED", "$env:USERPROFILE\Documents\Codex\2026-12-20\lo\outputs\Light Control\OLED") | Where-Object { Test-Path (Join-Path $_ 'omni-led.exe') -PathType Leaf } | Select-Object -First 1
}
if (-not $OmniLedDirectory -or -not (Test-Path (Join-Path $OmniLedDirectory 'omni-led.exe') -PathType Leaf)) { throw 'Custom OmniLED missing. Supply -OmniLedDirectory with the folder containing your custom omni-led.exe.' }
$OmniLedDirectory = (Resolve-Path -LiteralPath $OmniLedDirectory).Path
Write-Host "Packaging custom OmniLED from: $OmniLedDirectory"
& dotnet build GoveeDreamView.csproj -c Release
if ($LASTEXITCODE -ne 0) { throw 'Application build failed.' }
if (-not (Test-Path 'bin\Release\net48\Light Control.exe' -PathType Leaf)) { throw 'Light Control executable missing after build.' }
& $compiler "/DOmniLedSource=$OmniLedDirectory" LightControl.iss
if ($LASTEXITCODE -ne 0) { throw 'Installer build failed.' }
Write-Host "Installer: $PSScriptRoot\installer-output\LightControl-Setup.exe"
