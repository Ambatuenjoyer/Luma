param([switch]$Test)
$ErrorActionPreference = 'Stop'
Push-Location (Split-Path $PSScriptRoot)
try {
    dotnet build agent\Luma.Agent.csproj -c Release -o local\agent
    if ($LASTEXITCODE) { throw 'Luma Agent build failed' }
    foreach ($name in 'displays','commands','modules','settings','automation','main','api') {
        rustfmt --edition 2021 --config skip_children=true "core\src\$name.rs"
        Write-Output "SOURCE-$name-BEGIN"
        Get-Content "core\src\$name.rs"
        Write-Output "SOURCE-$name-END"
    }
    cargo metadata --format-version 1 | Out-Null
    if ($LASTEXITCODE) { throw 'Cargo resolution failed' }
    Write-Output 'LOCK-BEGIN'
    Get-Content Cargo.lock
    Write-Output 'LOCK-END'
    cargo build --release --locked
    if ($LASTEXITCODE) { throw 'Luma Core build failed' }
    New-Item -ItemType Directory -Force local\core | Out-Null
    Copy-Item core\src\monarch_windows\LICENSE local\core\Monarch-LICENSE.txt -Force
    Copy-Item target\release\luma-core.exe local\core -Force
    if ($Test) {
        cargo test --release --locked
        if ($LASTEXITCODE) { throw 'Core tests failed' }
        $env:LIGHTCONTROL = (Resolve-Path 'local\agent\luma-agent.exe').Path
        $env:LIGHTCONTROL_TEST_USB = '1'
        python tests\lights.py
        if ($LASTEXITCODE) { throw 'Agent lighting regression' }
    }
} finally { Pop-Location }
