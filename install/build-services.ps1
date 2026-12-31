param([switch]$Test)
$ErrorActionPreference = 'Stop'
Push-Location (Split-Path $PSScriptRoot)
try {
    dotnet build agent\Luma.Agent.csproj -c Release -o local\agent
    if ($LASTEXITCODE) { throw 'Luma Agent build failed' }
    if ($Test) {
        $env:LIGHTCONTROL = (Resolve-Path 'local\agent\luma-agent.exe').Path
        $env:LIGHTCONTROL_TEST_USB = '1'
        python tests\lights.py
        if ($LASTEXITCODE) { throw 'Agent lighting regression' }
    }
} finally { Pop-Location }
