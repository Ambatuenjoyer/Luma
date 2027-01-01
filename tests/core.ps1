# Run on a disposable Windows CI runner with both installed sign-in tasks active.
$ErrorActionPreference = 'Stop'
if (!$env:CI) { throw 'CI only' }
Add-Type -AssemblyName System.Security
$base = 'http://127.0.0.1:17643/v1'
function Assert-True($ok, $what) {
    if (!$ok) { throw "Core failed: $what" }
    "ok    $what"
}
function Expect-Code($code, $request) {
    try { & $request | Out-Null }
    catch {
        if ([int]$_.Exception.Response.StatusCode -eq $code) { return }
        throw
    }
    throw "Expected HTTP $code"
}
function Send-Json($path,$body,$headers=$owner) {
    Invoke-RestMethod "$base/$path" -Method Post -Body ($body | ConvertTo-Json -Depth 8 -Compress) -Headers $headers -ContentType 'application/json' -TimeoutSec 6
}
$homeDir = "$env:LOCALAPPDATA\Luma\core"
for ($i=0; $i -lt 25; $i++) {
    try {
        $encrypted = [IO.File]::ReadAllBytes("$homeDir\owner.dpapi")
        $token = [Text.Encoding]::UTF8.GetString([Security.Cryptography.ProtectedData]::Unprotect($encrypted,$null,'CurrentUser'))
        $owner = @{Authorization="Bearer $token"}
        $frame = Invoke-RestMethod "$base/state" -Headers $owner -TimeoutSec 2
        if ($frame.state.quality -eq 'confirmed') { break }
    } catch { }
    Start-Sleep 1
}
if ($frame.state.quality -ne 'confirmed') {
    Get-Content "$homeDir\core.log" -Tail 10 -ErrorAction SilentlyContinue
    Get-Process luma* -ErrorAction SilentlyContinue
    throw 'No Agent snapshot'
}
Assert-True ($frame.state.modules.lighting -eq 'ready') 'real Agent and lighting snapshot'
Assert-True (@(Get-Process luma-core).Count -eq 1 -and @(Get-Process luma-agent).Count -eq 1) 'one Core and one Agent'
$settings=Invoke-RestMethod "$base/settings" -Headers $owner
Assert-True ($settings.output_interval_secs -eq 15) 'default output refresh'
function Write-Settings($settings) {
    Invoke-RestMethod "$base/settings" -Headers $owner -Method Put -ContentType 'application/json' -Body ($settings | ConvertTo-Json)
}
$settings.output_interval_secs=1
Expect-Code 400 {Write-Settings $settings}
$settings.output_interval_secs=20
Write-Settings $settings
Assert-True ((Invoke-RestMethod "$base/settings" -Headers $owner).output_interval_secs -eq 20) 'Core applies validated settings'
Expect-Code 400 {Send-Json commands @{op='display.delete';id='TV Gaming'}}
Expect-Code 400 {Send-Json commands @{op='display.bind_audio';id='TV Gaming'}}
Expect-Code 400 {Send-Json commands @{op='display.apply';id=' TV Gaming '}}
for($i=0;$i -lt 15;$i++){
    $reply = Send-Json commands @{op='display.release'}
    if ($reply.error -ne 'outputs_busy') {break}
    Start-Sleep -Milliseconds 250
}
Assert-True ($reply.status -eq 'ok') 'release display persistence without changing hardware'
$frame = Invoke-RestMethod "$base/state" -Headers $owner
Assert-True ($null -ne $frame.state.outputs_at) 'display snapshot or explicit unavailable result'
Assert-True ($frame.state.display.quality -in 'confirmed','unavailable') 'output observation quality'
# The pages of Luma's settings, over the pipe the shell uses.
function Ask-Pages($request) {
    $pipe=[IO.Pipes.NamedPipeClientStream]::new('.','LightControl.v1',[IO.Pipes.PipeDirection]::InOut)
    try {
        $pipe.Connect(5000);$pipe.ReadMode='Message'
        $bytes=[Text.Encoding]::UTF8.GetBytes(($request|ConvertTo-Json -Depth 4 -Compress));$pipe.Write($bytes,0,$bytes.Length)
        $buffer=New-Object byte[] 65536;$n=$pipe.Read($buffer,0,$buffer.Length)
        [Text.Encoding]::UTF8.GetString($buffer,0,$n)|ConvertFrom-Json
    } finally { $pipe.Dispose() }
}
function Row($page,$key) { $page.settings|Where-Object key -eq $key }
function Wait-Displays($id,$done) {
    for($i=0;$i -lt 40;$i++){ $page=Ask-Pages @{op='setup';id=$id};if(& $done $page){return $page};Start-Sleep -Milliseconds 500 }
    throw "Core failed: $id stays at $($page|ConvertTo-Json -Depth 5 -Compress)"
}
# The test runner may use a headless or synthetic display. Only a profile is saved and deleted here, no output changes.
$page=Ask-Pages @{op='setup';id='displays'}
Assert-True ($page.title -eq 'Displays' -and (Row $page 'dark') -and @($page.settings|Where-Object type -notin 'page','screens','button').Count -eq 0) 'the displays menu'
foreach($row in $page.settings|Where-Object type -eq 'page'){ Assert-True (@((Ask-Pages @{op='setup';id=$row.key}).settings).Count -gt 0) "its page $($row.label)" }
Assert-True ((Ask-Pages @{op='setup.do';id='displays';key='delete'}).error) 'unknown display actions are refused'
# Page Up alone was once refused, and the profiles from Monarch then had no shortcut that worked.
$keys=powershell -NoProfile -Command "`$p=[Reflection.Assembly]::LoadFrom('$((Get-Process luma-agent).Path)').GetType('GoveeDreamView.DisplayPages').GetMethod('Parse',[Reflection.BindingFlags]'NonPublic,Static'); foreach(`$k in 'PageUp','PageDown','Ctrl+Alt+1','A'){ `$p.Invoke(`$null,[object[]]@([string]`$k,[uint32]0,[uint32]0)) }"
Assert-True (($keys -join ' ') -eq 'True True True False') "which shortcuts are accepted ($keys)"
if($frame.state.display.quality -eq 'confirmed'){
    [void](Wait-Displays 'displays.save' {param($p) Row $p 'save'})
    [void](Ask-Pages @{op='setup.do';id='displays.save';key='save';path='CI desk'})
    $page=Wait-Displays 'displays.profiles' {param($p) Row $p 'displays.profile:CI desk'}
    Assert-True ($page) 'the layout of now is saved as a profile, through Core'
    [void](Wait-Displays 'displays.profile:CI desk' {param($p) Row $p 'apply'})
    $page=Ask-Pages @{op='setup';id='displays.arrange:CI desk'}
    $canvas=Row $page 'move'
    Assert-True ($canvas.type -eq 'screens' -and @($canvas.values)[0] -match '^[\d-]+\|0\|0\|\d+\|\d+\|1\|') "the screens of a profile can be arranged ($(@($canvas.values)[0]))"
    $screens=@($canvas.values|ForEach-Object{$p=$_ -split '\|';"$($p[0]),$($p[1]),$($p[2])"}) -join ';'
    $page=Ask-Pages @{op='setup.do';id='displays.arrange:CI desk';key='move';path=$screens}
    Assert-True (Row $page 'arrange') 'a dragged screen can be saved'
    Assert-True ((Ask-Pages @{op='setup.do';id='displays.arrange:CI desk';key='move';path='no places'}).error) 'nonsense is refused'
    Assert-True (!(Row (Ask-Pages @{op='setup.do';id='displays.arrange:CI desk';key='forget'}) 'arrange')) 'and put back'
    # The picture on the first page. One screen alone has nowhere to go.
    $page=Ask-Pages @{op='setup';id='displays'}
    $canvas=$page.settings|Where-Object type -eq 'screens'
    Assert-True ([bool]$canvas.key -eq (@($canvas.values).Count -gt 1)) "what is on now can be dragged from two screens on ($(@($canvas.values).Count) here)"
    $one=@($canvas.values)[0] -split '\|'
    $moved=Send-Json commands @{op='display.move';places=@(@{id=$one[0];x=0;y=0})}
    Assert-True ($moved.status -eq 'ok' -or @($canvas.values).Count -gt 1) "and used at once ($($moved|ConvertTo-Json -Compress))"
    # A screen can be on with every profile. This one is the main screen of that profile, so it cannot be taken out of it.
    $screen=(@((Invoke-RestMethod "$base/state" -Headers $owner).state.display.monitors|Where-Object active)[0]).id
    [void](Wait-Displays "displays.monitor:$screen" {param($p) Row $p 'always'})
    [void](Ask-Pages @{op='setup.do';id="displays.monitor:$screen";key='always'})
    [void](Wait-Displays "displays.monitor:$screen" {param($p) Row $p 'not_always'})
    [void](Ask-Pages @{op='setup.do';id="displays.monitor:$screen";key='not_always'})
    $page=Wait-Displays "displays.monitor:$screen" {param($p) $p.note -like '*main screen of CI desk*'}
    Assert-True (Row $page 'not_always') 'a screen is marked for every profile, and the main screen stays in its profile'
    [void](Wait-Displays 'displays.delete:CI desk' {param($p) Row $p 'delete'})
    [void](Ask-Pages @{op='setup.do';id='displays.delete:CI desk';key='delete'})
    [void](Wait-Displays 'displays.save' {param($p) Row $p 'save'})
    [void](Wait-Displays 'displays.profiles' {param($p) !(Row $p 'displays.profile:CI desk')})
    Assert-True (@((Invoke-RestMethod "$base/state" -Headers $owner).state.display.profiles|Where-Object name -eq 'CI desk').Count -eq 0) 'and deleted again'
    [void](Ask-Pages @{op='setup.do';id="displays.monitor:$screen";key='not_always'})
    [void](Wait-Displays "displays.monitor:$screen" {param($p) Row $p 'always'})
}else{"      no display information on this machine: $($page.note)"}
# The keys that turn the monitors off. They are not pressed here: nothing would wake this machine's screen again.
$page=Ask-Pages @{op='setup';id='displays.dark'}
Assert-True (($page.settings|Where-Object label -eq 'Keys').value -eq 'Ctrl+Alt+End') 'keys for turning the monitors off'
$page=Ask-Pages @{op='setup.do';id='displays.dark';key='dark_keys';path='m'}
Assert-True (($page.settings|Where-Object label -eq 'Keys').value -eq 'Ctrl+Alt+End') 'a letter alone is refused'
$page=Ask-Pages @{op='setup.do';id='displays.dark';key='dark_keys';path='strg + alt+F9'}
Assert-True (($page.settings|Where-Object label -eq 'Keys').value -eq 'Ctrl+Alt+F9') "other keys: $($page.note)"
$page=Ask-Pages @{op='setup.do';id='displays.dark';key='dark_none'}
Assert-True (!(Row $page 'dark_none')) 'or none'
$page=Ask-Pages @{op='setup.do';id='displays.dark';key='dark_keys';path='Ctrl+Alt+End'}
Assert-True (($page.settings|Where-Object label -eq 'Keys').value -eq 'Ctrl+Alt+End') 'and back'
Expect-Code 401 {Invoke-RestMethod "$base/state"}
Expect-Code 403 {Invoke-RestMethod "$base/state" -Headers @{Authorization="Bearer $token";Origin="http://example.test"}}
Expect-Code 400 {Send-Json commands @{op='system.shutdown'}}
Expect-Code 422 {Send-Json commands @{op='shell';command='noop'}}
$reply = Send-Json commands @{op='app.launch';id='not-approved'}
Assert-True ($reply.error -eq 'not_approved') 'no arbitrary application path'
# A lamp, from finding it to its colour, as a tablet asks for it.
$lamp = Start-Process python -ArgumentList "`"$PSScriptRoot\lamp.py`"" -PassThru -WindowStyle Hidden
try {
    $id='1F:80:C5:32:32:36:72:4E'
    function Wait-Lamp($done,$what) {
        for($i=0;$i -lt 40;$i++){
            [void](Ask-Pages @{op='scan'})
            $found=(Invoke-RestMethod "$base/state" -Headers $owner).state.lighting.lights|Where-Object {$_.id -eq $id}
            if($found -and (& $done $found)){"ok    $what";return}
            Start-Sleep -Milliseconds 500
        }
        throw "Core failed: $what, $($found|ConvertTo-Json -Compress)"
    }
    Wait-Lamp {param($l) $l.online -and !$l.on -and $l.brightness -eq 40} 'finds a lamp and its state'
    Assert-True ((Send-Json commands @{op='lighting.set';id=$id;light=@{color='#FF8000';brightness=70}}).status -eq 'ok') 'sets a lamp'
    Start-Sleep 3 # Until what is shown comes from the lamp again and not from the command.
    Wait-Lamp {param($l) $l.on -and $l.brightness -eq 70 -and $l.color -eq '#FF8000'} 'and the lamp shows it'
    Assert-True ((Send-Json commands @{op='lighting.set';id=$id;light=@{effect='breathe'}}).status -eq 'ok') 'starts an effect'
    Wait-Lamp {param($l) $l.effect -eq 'breathe'} 'which the state names'
    $set=Invoke-RestMethod "$base/lights/$id/effect" -Headers $owner
    Assert-True (($set.settings.key -join ',') -eq 'palette,speed') 'says what can be set about it'
    Assert-True ((Send-Json commands @{op='lighting.set';id=$id;light=@{settings=@{speed=90;palette=@('#FF0000','#0000FF')}}}).status -eq 'ok') 'sets it for this lamp'
    $set=(Invoke-RestMethod "$base/lights/$id/effect" -Headers $owner).settings
    Assert-True ($set[1].value -eq 90 -and ($set[0].value -join ',') -eq '#FF0000,#0000FF') 'and keeps it'
    Assert-True ((Send-Json commands @{op='lighting.set';id=$id;light=@{settings=@{area='Left'}}}).error -eq 'unknown_light_or_effect') 'but nothing the effect does not have'
    Assert-True ((Send-Json commands @{op='lighting.set';id=$id;light=@{ambient=$true}}).status -eq 'ok') 'follows the screen'
    Assert-True ((Send-Json commands @{op='lighting.set';id=$id;light=@{settings=@{area='Left'}}}).status -eq 'ok') 'from its left side'
    Assert-True ((Invoke-RestMethod "$base/lights/$id/effect" -Headers $owner).settings[0].value -eq 'Left') 'which it says'
    Expect-Code 404 {Invoke-RestMethod "$base/lights/nothere/effect" -Headers $owner}
    $file=Join-Path $env:TEMP 'ci-glow.html'
    '<html><head><title>CI glow</title><meta property="size" label="Size" type="number" min="1" max="20" default="5"></head><body><canvas id="c"></canvas></body></html>'|Set-Content $file -Encoding ascii
    [void](Ask-Pages @{op='effect.import';path=$file})
    Assert-True ((Send-Json commands @{op='lighting.set';id=$id;light=@{effect='html:ci-glow.html'}}).status -eq 'ok') 'an HTML effect'
    $set=Invoke-RestMethod "$base/lights/$id/effect" -Headers $owner
    Assert-True (!$set.own -and $set.name -eq 'CI glow' -and $set.settings[0].value -eq 5) 'starts with the settings all lamps share'
    Assert-True ((Send-Json commands @{op='lighting.set';id=$id;light=@{settings=@{size=12}}}).status -eq 'ok') 'gets its own for this lamp'
    $set=Invoke-RestMethod "$base/lights/$id/effect" -Headers $owner
    Assert-True ($set.own -and $set.settings[0].value -eq 12 -and (Ask-Pages @{op='effect.info';id='ci-glow.html'}).settings[0].value -eq 5) 'and leaves the others theirs'
    Assert-True ((Send-Json commands @{op='lighting.set';id=$id;light=@{shared=$true}}).status -eq 'ok') 'goes back to the shared ones'
    Assert-True (!(Invoke-RestMethod "$base/lights/$id/effect" -Headers $owner).own) 'and says so'
    Assert-True ((Send-Json commands @{op='lighting.set';id=$id;light=@{on=$false}}).status -eq 'ok') 'switches it off'
    Assert-True ((Send-Json commands @{op='lighting.set';id=$id;light=@{effect='html:none'}}).error -eq 'unknown_light_or_effect') 'unknown effect rejected'
    [void](Ask-Pages @{op='remove';id=$id})
} finally { Stop-Process -InputObject $lamp -ErrorAction SilentlyContinue }
Assert-True ((Send-Json commands @{op='lighting.set';id='nothere';light=@{on=$true}}).error -eq 'unknown_light_or_effect') 'unknown lamp rejected'
Expect-Code 400 {Send-Json commands @{op='lighting.set';id='x';light=@{brightness=0}}}
Assert-True (@(Invoke-RestMethod "$base/lights/effects" -Headers $owner|ForEach-Object {$_}|Where-Object {$_.id -eq 'breathe'}).Count -eq 1) 'list of effects'
$device = Send-Json devices @{id='ci-reader';scopes=@('read')}
$reader = @{Authorization="Bearer $($device.token)"}
Expect-Code 403 {Invoke-RestMethod "$base/settings" -Headers $reader}
Expect-Code 403 {Send-Json commands @{op='display.apply';id='TV Gaming'} $reader}
Expect-Code 403 {Send-Json commands @{op='display.sleep'} $reader}
Expect-Code 403 {Send-Json commands @{op='audio.select';id='test'} $reader}
Expect-Code 403 {Send-Json commands @{op='media.next'} $reader}
$report = Invoke-RestMethod "$base/activity/report?days=7" -Headers $reader
Assert-True (@($report.daily).Count -eq 7 -and $report.hardware.memory.total -gt 0) 'activity report for a reader'
Assert-True (@($report.now.apps | Where-Object {$_.memory -gt 0}).Count -gt 0) 'programs that run, with their memory'
Expect-Code 400 {Invoke-RestMethod "$base/activity/report?days=0" -Headers $reader}
Expect-Code 401 {Invoke-RestMethod "$base/activity/unusual"}
$recap = Invoke-RestMethod "$base/activity/recap?week=0" -Headers $reader
Assert-True (@($recap.daily).Count -eq 7) 'a week in short'
Expect-Code 400 {Invoke-RestMethod "$base/activity/recap?week=11" -Headers $reader}
$null = Invoke-RestMethod "$base/activity/timeline?kind=games" -Headers $reader
Expect-Code 400 {Invoke-RestMethod "$base/activity/timeline?kind=other" -Headers $reader}
Expect-Code 401 {Invoke-RestMethod "$base/activity/timeline"}
# Luma Server, which this machine does not have.
Assert-True (!(Invoke-RestMethod "$base/server" -Headers $owner).connected) 'no analytics server until one is connected'
Expect-Code 403 {Invoke-RestMethod "$base/server" -Headers $reader}
Expect-Code 404 {Invoke-RestMethod "$base/activity/history?days=30" -Headers $reader}
Expect-Code 400 {Invoke-RestMethod "$base/activity/history?days=0" -Headers $reader}
function Join-Server($address,$code) {
    Invoke-RestMethod "$base/server" -Method Put -Headers $owner -ContentType 'application/json' -Body (@{address=$address;code=$code} | ConvertTo-Json) -TimeoutSec 6
}
Expect-Code 400 {Join-Server 'http://127.0.0.1/' 'AAAAA-AAAAA-AAAAA-AAAAA'}
Expect-Code 400 {Join-Server '127.0.0.1' 'AAAAA'}
Expect-Code 502 {Join-Server '127.0.0.1:9' 'AAAAA-AAAAA-AAAAA-AAAAA'}
Assert-True (!(Invoke-RestMethod "$base/server" -Headers $owner).connected) 'a server that does not answer is not kept'
$socket = New-Object Net.WebSockets.ClientWebSocket
$socket.Options.SetRequestHeader('Authorization',$reader.Authorization)
$deadline = New-Object Threading.CancellationTokenSource
$deadline.CancelAfter(10000)
function Receive-Frame {
    $buffer = New-Object byte[] 262144
    $segment = [ArraySegment[byte]]::new($buffer)
    $result = $socket.ReceiveAsync($segment,$deadline.Token).GetAwaiter().GetResult()
    if (!$result.EndOfMessage) { throw 'Incomplete frame' }
    [Text.Encoding]::UTF8.GetString($buffer,0,$result.Count) | ConvertFrom-Json
}
try {
    $socket.ConnectAsync('ws://127.0.0.1:17643/v1/events',$deadline.Token).GetAwaiter().GetResult() | Out-Null
    $start = Receive-Frame
    Assert-True ($start.event -eq 'snapshot') 'WebSocket initial state'
    $reply = Send-Json commands @{op='lighting.apply';id='unknownscene'}
    Assert-True ($reply.status -eq 'failed') 'unknown scene rejected by lighting engine'
    do { $event = Receive-Frame } until ($event.event -eq 'command.finished')
    Assert-True ($event.revision -gt $start.revision) 'ordered WebSocket event'
} finally { $socket.Dispose(); $deadline.Dispose() }
Invoke-RestMethod "$base/devices/ci-reader" -Method Delete -Headers $owner
Expect-Code 401 {Invoke-RestMethod "$base/state" -Headers $reader}
Send-Json routines @{id='ci';trigger='manual';steps=@(@{op='lighting.apply';id='missing'})}
Assert-True ((Invoke-RestMethod "$base/routines" -Headers $owner)[0].id -eq 'ci') 'routine persisted'
Send-Json routines/ci/run @{}
Invoke-RestMethod "$base/routines/ci" -Method Delete -Headers $owner
Invoke-RestMethod "$base/activity" -Headers $owner | Out-Null
@{'ci-ok'=@{path="$env:SystemRoot\System32\whoami.exe"};'ci-bad'=@{path="$env:SystemRoot\System32\whoami.exe";args=@('/nonsense')}} |
    ConvertTo-Json -Depth 4 | ForEach-Object { [IO.File]::WriteAllText("$homeDir\scripts.json",$_) }
Assert-True ((Send-Json commands @{op='script.run';id='ci-ok'}).status -eq 'ok') 'approved script'
$reply=Send-Json commands @{op='script.run';id='ci-bad'}
Assert-True ($reply.error -eq 'script_failed' -and $reply.detail -ne 0) 'exit code of a failed script'
python -u "$PSScriptRoot\remote.py" $token | Out-Host
if ($LASTEXITCODE) { throw 'Network access checks failed' }
Remove-Item "$homeDir\scripts.json"
# The firewall rule of an installation in Program Files, which this test does not make.
$tree=[Management.Automation.Language.Parser]::ParseFile((Join-Path (Split-Path $PSScriptRoot) 'install\install.ps1'),[ref]$null,[ref]$null)
& {
    $ProgramFiles=$true;$rule='Luma-Core';$to='C:\Luma test'
    foreach($f in $tree.FindAll({param($n) $n -is [Management.Automation.Language.FunctionDefinitionAst] -and $n.Name -in 'Add-Rule','Remove-Rule'},$true)){
        Invoke-Expression $f.Extent.Text
    }
    Add-Rule;Add-Rule
    $made=@(Get-NetFirewallRule -Name $rule)
    $port=($made|Get-NetFirewallPortFilter).LocalPort
    Assert-True ($made.Count -eq 1 -and "$($made.Profile)" -eq 'Domain, Private' -and $port -eq 17644) 'one firewall rule, for private networks'
    Remove-Rule
    Assert-True (!(Get-NetFirewallRule -Name $rule -ErrorAction SilentlyContinue)) 'the firewall rule goes away again'
}
# The panel for all of that, turned on, with a code and a program in it.
[IO.File]::WriteAllText("$homeDir\apps.json",'{"Notepad":"C:\\Windows\\System32\\notepad.exe"}')
$remote=Invoke-RestMethod "$base/remote" -Headers $owner
Invoke-RestMethod "$base/remote" -Method Put -Headers $owner -ContentType 'application/json' -Body (@{enabled=$true;adapter=$remote.adapters[0].id}|ConvertTo-Json)
$page=Ask-Pages @{op='setup';id='devices'}
Assert-True ((Row $page 'enabled').value -and (Row $page 'pair')) 'a device can be paired once access is on'
$profile_=Get-NetConnectionProfile|Where-Object InterfaceAlias -eq $remote.adapters[0].name
$public="$($profile_.NetworkCategory)" -eq 'Public'
for($i=0;$i -lt 20;$i++){ $page=Ask-Pages @{op='setup';id='devices'};if([bool](Row $page 'network') -eq $public){break};Start-Sleep 1 }
Assert-True ([bool](Row $page 'network') -eq $public -and ($page.note -like '*public*') -eq $public) "the page tells a public network ($($profile_.NetworkCategory))"
$page=Ask-Pages @{op='setup.do';id='devices';key='pair'}
Assert-True ((Row $page 'code').label -match '^\w{4}-\w{4}-\w{4}$' -and (Invoke-RestMethod "$base/remote" -Headers $owner).pairing) 'the button makes a code'
$page=Ask-Pages @{op='setup';id='devices'}
Assert-True ((Row $page 'code').label.Length -eq 14) 'the code is still there when the page is opened again'
$page=Ask-Pages @{op='setup.do';id='devices';key='withdraw'}
Assert-True (!(Invoke-RestMethod "$base/remote" -Headers $owner).pairing -and !(Row $page 'code')) 'the code can be withdrawn'
$page=Ask-Pages @{op='setup';id='devices.apps'}
Assert-True ((Row $page 'devices.app:Notepad').hint -like '*notepad.exe') 'the page lists the approved programs'
$page=Ask-Pages @{op='setup.do';id='devices.apps';key='program';path="$env:SystemRoot\System32\whoami.exe"}
Assert-True ($page.picked -and @($page.settings).Count -eq 3) 'a program can be added'
[void](Ask-Pages @{op='setup.do';id='devices.app:Notepad';key='forget'})
Assert-True (!(Get-Content "$homeDir\apps.json" -Raw).Contains('notepad.exe')) 'and removed'
# The desktop's background, for the tablet. Three monitors side by side would see only the middle of this one.
Add-Type -AssemblyName System.Drawing,System.Windows.Forms
Add-Type 'using System.Runtime.InteropServices; public static class Desk { [DllImport("user32.dll",CharSet=CharSet.Unicode)] public static extern bool SystemParametersInfoW(uint a,uint b,string c,uint d); }'
$wide=New-Object Drawing.Bitmap 4000,1000
$draw=[Drawing.Graphics]::FromImage($wide);$draw.Clear([Drawing.Color]::Red);$draw.FillRectangle([Drawing.Brushes]::Lime,1000,0,2000,1000);$draw.Dispose()
$wide.Save("$env:TEMP\luma-wide.png");$wide.Dispose()
$former=(Invoke-RestMethod "$base/state" -Headers $owner).state.wallpaper
Set-ItemProperty 'HKCU:\Control Panel\Desktop' WallpaperStyle 22
Assert-True ([Desk]::SystemParametersInfoW(20,0,"$env:TEMP\luma-wide.png",3)) 'the test sets a background'
$before=$null
for($i=0;$i -lt 20;$i++){
    $seen=(Invoke-RestMethod "$base/state" -Headers $owner).state.wallpaper
    # The same twice: Windows is done with it. Not the one from before, which Core can still name for a while.
    if($seen -and $seen -ne $former -and $seen -eq $before){break};$before=$seen;Start-Sleep 2
}
$picture=Invoke-RestMethod "$base/wallpaper" -Headers $owner -TimeoutSec 15
$look=New-Object Drawing.Bitmap (New-Object IO.MemoryStream (,[Convert]::FromBase64String($picture.jpg)))
$main=[Windows.Forms.Screen]::PrimaryScreen.Bounds
$corner=$look.GetPixel(3,3)
Assert-True ($picture.id -eq $seen -and [Math]::Abs($look.Width/$look.Height-$main.Width/$main.Height) -lt 0.02 -and $corner.G -gt 200 -and $corner.R -lt 60) "devices get the part on the main monitor ($($look.Width) x $($look.Height), $corner, $($picture.id) for $seen, before $former)"
$look.Dispose()
# A hotkey: saved with the page, pressed by a command, and seen by Windows.
Add-Type @'
using System; using System.Runtime.InteropServices; using System.Threading;
public static class Heard {
    [DllImport("user32.dll")] static extern bool RegisterHotKey(IntPtr w,int id,uint mods,uint key);
    [DllImport("user32.dll")] static extern bool UnregisterHotKey(IntPtr w,int id);
    [DllImport("user32.dll")] static extern bool PeekMessage(out Msg m,IntPtr w,uint a,uint b,uint r);
    [DllImport("user32.dll")] static extern short GetAsyncKeyState(int key);
    [StructLayout(LayoutKind.Sequential)] struct Msg { public IntPtr w; public uint what; public IntPtr a,b; public uint time; public int x,y; }
    static volatile int count; static volatile bool ready, over;
    public static int Count { get { return count; } }
    public static bool Held { get { return GetAsyncKeyState(16)<0 || GetAsyncKeyState(17)<0 || GetAsyncKeyState(18)<0 || GetAsyncKeyState(124)<0; } }
    public static bool Start() {
        new Thread(()=>{ ready=RegisterHotKey(IntPtr.Zero,1,7,124); Msg m; while(ready && !over){ while(PeekMessage(out m,IntPtr.Zero,0x312,0x312,1)) count++; Thread.Sleep(20); } UnregisterHotKey(IntPtr.Zero,1); }){IsBackground=true}.Start();
        Thread.Sleep(500); return ready;
    }
    public static void Stop() { over=true; }
}
'@
$page=Ask-Pages @{op='setup.do';id='devices.hotkeys';key='add';path='shift + ctrl+alt+F13'}
$hotkey=$page.settings|Where-Object label -eq 'Ctrl+Alt+Shift+F13'
Assert-True ([bool]$hotkey) "a hotkey can be saved ($($page.note))"
foreach($bad in 'Ctrl+','Ctrl+Nonsense','Ctrl+A+B','Shift','Win+L','Ctrl+Alt+Del','65'){
    Assert-True (@((Ask-Pages @{op='setup.do';id='devices.hotkeys';key='add';path=$bad}).settings).Count -eq 2) "$bad is refused"
}
[void](Ask-Pages @{op='setup.do';id=$hotkey.key;key='name';path='CI hotkey'})
$id=$hotkey.key.Substring('devices.hotkey:'.Length)
for($i=0;$i -lt 20;$i++){ $known=(Invoke-RestMethod "$base/state" -Headers $owner).state.hotkeys|Where-Object id -eq $id;if($known.name -eq 'CI hotkey'){break};Start-Sleep 1 }
Assert-True ($known.name -eq 'CI hotkey') 'devices see it with its name'
Assert-True ([Heard]::Start()) 'the test listens for it'
$reply=Send-Json commands @{op='hotkey.press';id=$id}
for($i=0;$i -lt 20 -and ![Heard]::Count;$i++){ Start-Sleep -Milliseconds 100 }
Assert-True ($reply.status -eq 'ok' -and [Heard]::Count -eq 1) "the keys arrive once ($($reply|ConvertTo-Json -Compress), $([Heard]::Count))"
Assert-True (![Heard]::Held) 'and none stays pressed'
[Heard]::Stop()
[void](Ask-Pages @{op='setup.do';id=$hotkey.key;key='forget'})
Assert-True ((Send-Json commands @{op='hotkey.press';id=$id}).error -eq 'unknown_hotkey') 'a removed one is not pressed'
$page=Ask-Pages @{op='setup.set';id='devices';values=@{enabled=$false}}
Assert-True (!(Row $page 'enabled').value -and !(Invoke-RestMethod "$base/remote" -Headers $owner).enabled) 'access can be turned off'
$page=Ask-Pages @{op='setup.set';id='devices';values=@{enabled=$true}}
Assert-True ((Invoke-RestMethod "$base/remote" -Headers $owner).enabled) 'and on again'
Assert-True ((Ask-Pages @{op='setup.do';id='devices';key='nothing'}).error) 'unknown buttons are refused'
Assert-True ([bool](Row (Ask-Pages @{op='setup';id='server'}) 'connect')) 'the page of the analytics server offers to connect'
# Games and rules: made with the page, carried out by Core.
[void](Ask-Pages @{op='setup.do';id='rules';key='game'})
[void](Ask-Pages @{op='setup.do';id='rules.pick:game:trigger';key='pick:time'})
$at=(Get-Date).AddMinutes(2)
[void](Ask-Pages @{op='setup.set';id='rules.one:game';values=@{hour=$at.Hour}})
$page=Ask-Pages @{op='setup.set';id='rules.one:game';values=@{minute=$at.Minute}}
Assert-True ($page.title -eq "At $($at.ToString('HH:mm'))") "a rule gets its time: $($page.title)"
for($i=0;$i -lt 160;$i++){ $ran=(Invoke-RestMethod "$base/routines/history" -Headers $owner)|Where-Object id -eq 'game';if($ran){break};Start-Sleep 1 }
Assert-True ($ran.status -eq 'completed') 'and runs at that time'
Assert-True ([bool]((Invoke-RestMethod "$base/routines" -Headers $owner)|Where-Object id -eq 'game')) 'the rule is in the list'
[void](Ask-Pages @{op='setup.do';id='rules.one:game';key='delete'})
Assert-True (!((Invoke-RestMethod "$base/routines" -Headers $owner)|Where-Object id -eq 'game')) 'a rule can be deleted'
# A picture of the menu these pages belong to, for the pictures of the run.
Add-Type -AssemblyName System.Drawing,System.Windows.Forms
$shots=Join-Path (Split-Path $PSScriptRoot) 'local\shots'
New-Item -ItemType Directory -Force $shots | Out-Null
$area=[Windows.Forms.SystemInformation]::VirtualScreen
if ($desktop=(Get-Process luma-shell -ErrorAction SilentlyContinue | Select-Object -First 1).Path) {
    & $desktop --open settings
    Start-Sleep 3
    $picture=New-Object Drawing.Bitmap $area.Width,$area.Height
    $paint=[Drawing.Graphics]::FromImage($picture)
    $paint.CopyFromScreen($area.Location,[Drawing.Point]::Empty,$area.Size)
    $picture.Save("$shots\settings.png");$paint.Dispose();$picture.Dispose()
}
Invoke-RestMethod "$base/remote" -Method Put -Headers $owner -ContentType 'application/json' -Body '{"enabled":false}'
Remove-Item "$homeDir\apps.json"
# A program that draws, in a folder where games lie: found as a game, with its frame rate, and shown by the panel.
$play="$env:TEMP\luma-play\steamapps\common\Test"
New-Item -ItemType Directory -Force $play | Out-Null
Set-Content "$env:TEMP\luma-play\steamapps\appmanifest_999999.acf" "`"AppState`"`n{`n`t`"appid`"`t`"999999`"`n`t`"name`"`t`"Luma: Test Game`"`n`t`"installdir`"`t`"Test`"`n}"
$vs=& "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -property installationPath
cmd /c "`"$vs\Common7\Tools\VsDevCmd.bat`" -arch=x64 -no_logo && cl /nologo /MT /EHsc /DUNICODE /D_UNICODE `"$PSScriptRoot\present.cpp`" /Fo`"$play\present.obj`" /Fe`"$play\LumaTestGame.exe`"" | Out-Host
if ($LASTEXITCODE) { throw 'The test game was not built' }
$game=Start-Process "$play\LumaTestGame.exe" -PassThru
try {
    for($i=0;$i -lt 70;$i++){
        $state=(Invoke-RestMethod "$base/state" -Headers $owner).state
        if(@($state.play.recent | Where-Object {$_.fps}).Count -ge 3){break}
        Start-Sleep 1
    }
    "frames: $($state.modules.frames), play: $($state.play | ConvertTo-Json -Compress -Depth 4)"
    Assert-True ($state.game -eq 'LumaTestGame') 'the running game'
    "playing: $($state.playing | ConvertTo-Json -Compress), front: $($state.front | ConvertTo-Json -Compress)"
    Assert-True ($state.playing.title -eq 'Luma: Test Game' -and $state.playing.id -eq 'steam-999999') 'the game by its name in Steam'
    if(!$state.play.average){ # What the reader itself says, for the log.
        "in front: $($state.foreground) $($state.foreground_pid), the game: $($game.Id), ended: $($game.HasExited)"
        Get-Content "$homeDir\core.log" -Tail 10 -ErrorAction SilentlyContinue
        $reader=(Get-CimInstance Win32_Process -Filter "Name='PresentMon.exe'")
        "running: $($reader.CommandLine)"
        $exe=(Get-Process luma-core).Path -replace 'luma-core.exe$','PresentMon.exe'
        foreach($more in @('--v1_metrics'),@('--v1_metrics','--no_track_display'),@()){
            "with $more"
            cmd /c "`"$exe`" --process_id $($game.Id) --output_stdout --no_console_stats --no_track_input --no_track_gpu --timed 4 --terminate_after_timed --session_name LumaTest $more 2>&1" | Select-Object -First 5
        }
    }
    Assert-True ($state.play.average -gt 15 -and $state.play.average -lt 90) 'its frame rate, as Windows reports it'
    if ($desktop=(Get-Process luma-shell -ErrorAction SilentlyContinue | Select-Object -First 1).Path) {
        & $desktop --open activity
        Start-Sleep 5
        $picture=New-Object Drawing.Bitmap $area.Width,$area.Height
        $paint=[Drawing.Graphics]::FromImage($picture)
        $paint.CopyFromScreen($area.Location,[Drawing.Point]::Empty,$area.Size)
        $picture.Save("$shots\activity.png")
        $paint.Dispose();$picture.Dispose()
    }
} finally { Stop-Process $game -ErrorAction SilentlyContinue }
for($i=0;$i -lt 20;$i++){
    if($null -eq (Invoke-RestMethod "$base/state" -Headers $owner).state.play -and !(Get-Process PresentMon -ErrorAction SilentlyContinue)){break}
    Start-Sleep 1
}
Assert-True ($i -lt 20) 'the reader ends with the game'
$report=Invoke-RestMethod "$base/activity/report?days=1" -Headers $owner
"$($report.fps), games: $($report.games | ConvertTo-Json -Compress), frames: $(@($report.frames).Count)"
Assert-True ($report.fps -eq 'ready' -and @($report.games)[0].app -eq 'lumatestgame' -and $report.games[0].fps -gt 15 -and @($report.frames).Count -ge 3) 'the session is kept'
# A tool from a shop's folder is no game. A second game in front takes over, here one that only Windows knows as a game.
# When it closes, the first one is the game again.
function Wait-Game($name) {
    for($i=0;$i -lt 20;$i++){
        $now=(Invoke-RestMethod "$base/state" -Headers $owner).state
        if("$($now.game)" -eq $name){break}
        Start-Sleep 1
    }
    "game: $($now.game), playing: $($now.playing | ConvertTo-Json -Compress), front: $($now.front | ConvertTo-Json -Compress)" | Out-Host
    $now
}
function Start-Copy($path,$left=40) {
    New-Item -ItemType Directory -Force (Split-Path $path) | Out-Null
    Copy-Item "$play\LumaTestGame.exe" $path
    Start-Process $path "$left" -PassThru
}
$listed="HKCU:\System\GameConfigStore\Children\luma-test"
$open=@()
try {
    $open+=Start-Copy "$env:TEMP\luma-play\Epic Games\Some Game\LumaFirst.exe"
    $now=Wait-Game 'LumaFirst'
    Assert-True ($now.playing.title -eq 'Some Game' -and $null -eq $now.playing.id) 'a game from another shop'
    $open+=Start-Copy "$env:TEMP\luma-play\steamapps\common\Lossless Scaling\LumaTool.exe"
    Start-Sleep 5
    $now=Wait-Game 'LumaFirst'
    Assert-True ($now.game -eq 'LumaFirst' -and $now.front.app -eq 'lumatool') 'a tool in front is no game'
    New-Item $listed -Force | Out-Null
    Set-ItemProperty $listed MatchedExeFullPath "$env:USERPROFILE\luma-elsewhere\LumaSecond.exe"
    $open+=Start-Copy "$env:USERPROFILE\luma-elsewhere\LumaSecond.exe" 540
    $now=Wait-Game 'LumaSecond'
    Assert-True ($now.game -eq 'LumaSecond') 'another game in front takes over'
    Start-Sleep 15
    Stop-Process $open[2]
    $now=Wait-Game 'LumaFirst'
    Assert-True ($now.game -eq 'LumaFirst') 'the first game again'
} finally {
    $open | Stop-Process -ErrorAction SilentlyContinue
    Remove-Item $listed -ErrorAction SilentlyContinue
    Start-Sleep 1
    Remove-Item -Recurse "$env:USERPROFILE\luma-elsewhere" -ErrorAction SilentlyContinue
}
$now=Wait-Game ''
Assert-True ($null -eq $now.game -and $null -eq $now.playing) 'no game any more'
$seen=Invoke-RestMethod "$base/activity/report?days=1" -Headers $owner
$seen.apps | Where-Object {$_.app -like 'luma*'} | ForEach-Object {"$($_.app): $($_.seconds) s in front, $($_.visible) s on screen"}
$tool=$seen.apps | Where-Object {$_.app -eq 'lumatool'}
$first=$seen.apps | Where-Object {$_.app -eq 'lumafirst'}
Assert-True ($seen.visible_since -and $tool.visible -ge $tool.seconds+8) 'a program beside the one in front counts as on screen'
Assert-True ($null -ne $first.visible -and $first.visible -le $first.seconds+8) 'a covered one does not'
# Ask Luma, with a small stand-in for llama-server.exe that always has the same answers.
Add-Type -OutputType WindowsApplication -OutputAssembly "$env:TEMP\llama-server.exe" -TypeDefinition @'
using System; using System.IO; using System.Net; using System.Net.Sockets; using System.Text;
static class Fake {
    static void Main(string[] a) {
        var listener = new TcpListener(IPAddress.Loopback, int.Parse(a[Array.IndexOf(a, "--port") + 1]));
        System.Threading.Thread.Sleep(1500); // Loading the model.
        listener.Start();
        while (true) using (var client = listener.AcceptTcpClient()) {
            var s = client.GetStream(); var head = new StringBuilder(); int b;
            while (!head.ToString().EndsWith("\r\n\r\n") && (b = s.ReadByte()) >= 0) head.Append((char)b);
            int length = 0; bool known = false;
            foreach (var line in head.ToString().Split('\n')) {
                if (line.ToLower().StartsWith("content-length:")) length = int.Parse(line.Substring(15));
                if (line.Trim().EndsWith("Bearer " + Environment.GetEnvironmentVariable("LLAMA_API_KEY"))) known = true;
            }
            var body = new byte[length]; for (int at = 0; at < length; ) at += s.Read(body, at, length - at);
            var text = Encoding.UTF8.GetString(body);
            string command = text.Contains("PowerShell refuses this") ? "Get-Date" : text.Contains("test-wrong") ? "Get-Nonsense" : text.Contains("test-write") ? "Set-Content '" + Path.Combine(Path.GetTempPath(), "luma-asked.txt").Replace("\\", "\\\\") + "' 'new'" : text.Contains("test-none") ? "" : "Get-Item 'C:\\\\Windows'";
            string said = ("{\"note\":\"n\",\"command\":\"" + command + "\"}").Replace("\\", "\\\\").Replace("\"", "\\\"");
            var reply = Encoding.UTF8.GetBytes(!known ? "{}" : head.ToString().StartsWith("GET /health") ? "{\"status\":\"ok\"}" : "{\"choices\":[{\"message\":{\"content\":\"" + said + "\"}}]}");
            var top = Encoding.ASCII.GetBytes("HTTP/1.1 " + (known ? "200 OK" : "401 No") + "\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: " + reply.Length + "\r\n\r\n");
            s.Write(top, 0, top.Length); s.Write(reply, 0, reply.Length);
        }
    }
}
'@
function Ask($text) { Invoke-RestMethod "$base/assistant/ask" -Method Post -Headers $owner -ContentType 'application/json' -Body (@{text=$text}|ConvertTo-Json) -TimeoutSec 60 }
function Run($command,$yes) { Invoke-RestMethod "$base/assistant/run" -Method Post -Headers $owner -ContentType 'application/json' -Body (@{command=$command;confirmed=$yes}|ConvertTo-Json) -TimeoutSec 60 }
Expect-Code 409 {Ask 'anything'}
Expect-Code 403 {Invoke-RestMethod "$base/assistant" -Headers @{Authorization="Bearer $((Send-Json devices @{id='asker';scopes=@('read','apps','scripts')}).token)"}}
Invoke-RestMethod "$base/devices/asker" -Headers $owner -Method Delete | Out-Null
$ai="$homeDir\ai"
New-Item -ItemType Directory -Force "$ai\llama-b9222" | Out-Null
Copy-Item "$env:TEMP\llama-server.exe" "$ai\llama-b9222"
Set-Content "$env:TEMP\other.gguf" 'x'
Expect-Code 400 {Invoke-RestMethod "$base/assistant" -Headers $owner -Method Put -ContentType 'application/json' -Body '{"model":"C:\\Windows\\win.ini"}'}
$s=Invoke-RestMethod "$base/assistant" -Headers $owner -Method Put -ContentType 'application/json' -Body (@{model="$env:TEMP\other.gguf"}|ConvertTo-Json)
Assert-True ($s.installed -and $s.model -eq 'other' -and !$s.loaded) 'another model can be chosen'
$a=Ask 'where is windows'
Assert-True ($a.safe -and $a.command -eq "Get-Item 'C:\Windows'") 'a request becomes a command'
$r=Run $a.command $false
Assert-True ($r.count -eq 1 -and $r.files[0].path -eq 'C:\Windows') 'one that only reads runs at once'
$a=Ask 'test-wrong'
Assert-True ($a.command -eq 'Get-Date') 'a wrong command is written again'
Assert-True (!(Ask 'test-none').command) 'the model may say no'
Set-Content "$env:TEMP\luma-asked.txt" 'old'
$a=Ask 'test-write'
Assert-True (!$a.safe -and $a.undo) 'a change is no reading command'
Expect-Code 403 {Run $a.command $false}
Assert-True ((Get-Content "$env:TEMP\luma-asked.txt") -eq 'old') 'Core does not run it without a yes'
$r=Run $a.command $true
Assert-True ((Get-Content "$env:TEMP\luma-asked.txt") -eq 'new' -and $r.kept -eq 1 -and (Get-Content "$($r.keep)\001 luma-asked.txt") -eq 'old') 'with a yes it runs and keeps the old file'
python -u "$PSScriptRoot\remote.py" $token assistant | Out-Host
if ($LASTEXITCODE) { throw 'Luma AI from a tablet failed' }
Ask 'where is windows' | Out-Null
Assert-True (@(Get-Process llama-server).Count -eq 1) 'the model stays loaded for the next request'
$asked=Start-Copy "$env:TEMP\luma-play\Epic Games\Some Game\LumaFirst.exe"
try {
    Wait-Game 'LumaFirst' | Out-Null
    for($i=0;$i -lt 10 -and (Get-Process llama-server -ErrorAction SilentlyContinue);$i++){Start-Sleep 1}
    Assert-True (!(Get-Process llama-server -ErrorAction SilentlyContinue)) 'a game unloads the model'
    Expect-Code 409 {Ask 'where is windows'}
} finally { $asked | Stop-Process -ErrorAction SilentlyContinue }
Wait-Game '' | Out-Null
$choice=Get-Content "$ai\settings.json" -Raw | ConvertFrom-Json
Assert-True ($choice.idle_seconds -eq 30) 'the model goes half a minute after the latest answer'
$choice.idle_seconds=3
$choice | ConvertTo-Json | Set-Content "$ai\settings.json" -Encoding ascii
Assert-True ((Ask 'where is windows').safe -and @(Get-Process llama-server).Count -eq 1) 'a question loads the model again after a game'
for($i=0;$i -lt 15 -and (Get-Process llama-server -ErrorAction SilentlyContinue);$i++){Start-Sleep 1}
Assert-True (!(Get-Process llama-server -ErrorAction SilentlyContinue)) 'the model goes by itself when nobody asks'
Invoke-RestMethod "$base/assistant" -Headers $owner -Method Put -ContentType 'application/json' -Body '{"model":null}' | Out-Null
$s=Invoke-RestMethod "$base/assistant" -Headers $owner -Method Delete
Assert-True (!$s.installed -and !(Test-Path "$ai\llama-b9222")) 'the download can be removed'
# Reconnect to a real Agent after an outage, with Desktop and Core still up.
$coreId = (Get-Process luma-core).Id
Stop-ScheduledTask -TaskName 'Luma Agent'
try {
    for ($i=0; $i -lt 12; $i++) {
        $state = (Invoke-RestMethod "$base/state" -Headers $owner).state
        if ($state.quality -eq 'stale') { break }
        Start-Sleep 1
    }
    Assert-True ($state.quality -eq 'stale') 'disconnected observations become stale'
} finally { Start-ScheduledTask -TaskName 'Luma Agent' }
for ($i=0; $i -lt 30; $i++) {
    $state = (Invoke-RestMethod "$base/state" -Headers $owner).state
    if ($state.quality -eq 'confirmed') { break }
    Start-Sleep 1
}
Assert-True ($state.quality -eq 'confirmed' -and (Get-Process luma-core).Id -eq $coreId) 'Agent reconnects without a Core restart'
# Written with the first measurement after a full minute, and those are up to 30 seconds apart.
for($i=0;$i -lt 60;$i++){
    $trend=(Invoke-RestMethod "$base/activity/report?days=1" -Headers $owner).trend
    $measured=@($trend.points | Where-Object {$null -ne $_.memory})
    if($measured.Count){break}
    Start-Sleep 1
}
"measured: $($measured | ConvertTo-Json -Compress)"
Assert-True ($measured.Count -gt 0 -and $measured[-1].memory -gt 0 -and $trend.step -eq 600000) 'the load of the PC over the day'
python tests\setup.py $token
if($LASTEXITCODE){throw 'A copy of the setup could not be put back'}
'Core API checks passed'
