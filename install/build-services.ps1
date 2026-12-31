param([switch]$Test)
$ErrorActionPreference = 'Stop'
Push-Location (Split-Path $PSScriptRoot)
try {
    dotnet build agent\Luma.Agent.csproj -c Release -o local\agent
    if ($LASTEXITCODE) { throw 'Luma Agent build failed' }
    if ($Test) {
        cargo fmt --all
        foreach ($file in Get-ChildItem core\src\*.rs) {
            Write-Output "SOURCE-$($file.Name)-BEGIN"
            Get-Content $file.FullName
            Write-Output "SOURCE-$($file.Name)-END"
        }
    }
    cargo build --release
    if ($LASTEXITCODE) { throw 'Luma Core build failed' }
    New-Item -ItemType Directory -Force local\core | Out-Null
    Copy-Item target\release\luma-core.exe local\core -Force
    if ($Test) {
        Write-Output 'LOCK-BEGIN'
        Get-Content Cargo.lock
        Write-Output 'LOCK-END'
        cargo test --release
        if ($LASTEXITCODE) { throw 'Core tests failed' }
        $env:LIGHTCONTROL = (Resolve-Path 'local\agent\luma-agent.exe').Path
        $env:LIGHTCONTROL_TEST_USB = '1'
        python tests\lights.py
        if ($LASTEXITCODE) { throw 'Agent lighting regression' }
    }
} finally { Pop-Location }
