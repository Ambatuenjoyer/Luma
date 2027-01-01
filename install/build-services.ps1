param([switch]$Test)
$ErrorActionPreference = 'Stop'
Push-Location (Split-Path $PSScriptRoot)
try {
    dotnet build agent\Luma.Agent.csproj -c Release -o local\agent
    if ($LASTEXITCODE) { throw 'Luma Agent build failed' }
    cargo build --release --locked
    if ($LASTEXITCODE) { throw 'Luma Core build failed' }
    New-Item -ItemType Directory -Force local\core | Out-Null
    Copy-Item core\src\monarch_windows\LICENSE local\core\Monarch-LICENSE.txt -Force
    Copy-Item target\release\luma-core.exe local\core -Force
    Copy-Item core\src\assistant.ps1 local\core -Force
    # Reads frame rates for the Activity panel. Intel's own build, under the MIT license; exactly this file or none.
    $reader = 'local\core\PresentMon.exe'
    $wanted = '809C339627136CB618B1C702A330045614D90BED42A9A4C74F0D817D8142845A'
    if (!(Test-Path $reader) -or (Get-FileHash $reader -Algorithm SHA256).Hash -ne $wanted) {
        [Net.ServicePointManager]::SecurityProtocol = 'Tls12'
        $ProgressPreference = 'SilentlyContinue'
        Invoke-WebRequest 'https://github.com/GameTechDev/PresentMon/releases/download/v2.6.1/PresentMon-2.6.1-x64.exe' -OutFile $reader -UseBasicParsing
        if ((Get-FileHash $reader -Algorithm SHA256).Hash -ne $wanted) { Remove-Item $reader; throw 'PresentMon is not the expected file' }
    }
    Copy-Item assets\PRESENTMON-LICENSE.txt local\core\PresentMon-LICENSE.txt -Force
    if ($Test) {
        cargo test --release --locked
        if ($LASTEXITCODE) { throw 'Core tests failed' }
        $env:LIGHTCONTROL = (Resolve-Path 'local\agent\luma-agent.exe').Path
        $env:LIGHTCONTROL_TEST_USB = '1'
        python tests\lights.py
        if ($LASTEXITCODE) { throw 'Agent lighting regression' }
        python tests\light_settings.py
        if ($LASTEXITCODE) { throw 'Light settings regression' }
        python tests\oled.py
        if ($LASTEXITCODE) { throw 'Keyboard screen regression' }
    }
} finally { Pop-Location }
