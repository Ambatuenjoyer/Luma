# The Games menu with a stand-in for Nexus that misses answers, sends nonsense, closes and starts again.
# Changes the PC it runs on: made for the throwaway Windows machine of .github/workflows/build.yml.
$ErrorActionPreference='Stop'
if(!$env:CI){throw 'This replaces where Luma looks for Nexus. Only for the build machine.'}
$repo=Split-Path $PSScriptRoot;$t="$env:TEMP\luma-games-test";$exe="$repo\local\shell\luma-shell.exe"
if(Test-Path $t){Remove-Item $t -Recurse}
New-Item -ItemType Directory $t|Out-Null
Add-Type @'
using System;using System.Runtime.InteropServices;
public static class Win {
 public struct Box { public int L,T,R,B; }
 [DllImport("user32.dll",CharSet=CharSet.Unicode)] public static extern IntPtr FindWindowW(string c,string t);
 [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h,out Box r);
 [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
 [DllImport("user32.dll")] public static extern bool SetCursorPos(int x,int y);
 [DllImport("user32.dll")] public static extern void mouse_event(uint f,int x,int y,uint d,UIntPtr e);
}
'@
[void][Win]::SetProcessDPIAware()
# mode.txt: ok, drop (hangs up without an answer), nonsense. Knows its games only three seconds after it started.
Add-Type -OutputType WindowsApplication -OutputAssembly "$t\Nexus.exe" -ReferencedAssemblies System.Core -TypeDefinition @'
using System;using System.IO;using System.IO.Pipes;using System.Text;
static class Nexus { static void Main() {
 var here=AppDomain.CurrentDomain.BaseDirectory;var start=DateTime.UtcNow;
 for(;;) using(var pipe=new NamedPipeServerStream("Nexus.v1",PipeDirection.InOut,1,PipeTransmissionMode.Message)) try {
  pipe.WaitForConnection();
  var b=new byte[4096];var ask=Encoding.UTF8.GetString(b,0,pipe.Read(b,0,b.Length));
  var mode=File.ReadAllText(here+"mode.txt").Trim();
  if(mode=="drop")continue;
  bool ready=DateTime.UtcNow-start>TimeSpan.FromSeconds(3);
  if(ask.Contains("launch")&&ready)File.AppendAllText(here+"launched.txt",ask+"\n");
  string games="";for(int i=1;i<=5;i++)games+=(i>1?",":"")+"{\"key\":\"game:"+i+"\",\"name\":\"Game "+i+"\",\"platform\":\"Steam\",\"last\":0,\"icon\":null}";
  var reply=mode=="nonsense"?"{\"games\":[{":ask.Contains("launch")?(ready?"{\"ok\":true}":"{\"error\":\"Nexus does not have this game.\"}"):
   ask.Contains("list")?"{\"total\":5,\"games\":["+games+"],\"playing\":null}":"{\"playing\":null}";
  var o=Encoding.UTF8.GetBytes(reply);pipe.Write(o,0,o.Length);pipe.WaitForPipeDrain();
 }catch(IOException){} } }
'@
function Mode($m){Set-Content "$t\mode.txt" $m}
function Lines{@(Get-Content "$t\luma.log" -ErrorAction SilentlyContinue)}
function Shown{$l=@(Lines)-match 'games shown';if($l){($l[-1] -replace '^\d+ ','')}else{''}}
function Until($what,$seconds,$test){
 for($end=(Get-Date).AddSeconds($seconds);(Get-Date) -lt $end;Start-Sleep -Milliseconds 300){if(& $test){"ok    $what";return}}
 Lines|Select-Object -Last 60|Out-Host;throw "FAILED $what"
}
function Menu{$h=[Win]::FindWindowW('LumaFlyout',[NullString]::Value);if($h -eq [IntPtr]::Zero){return $null};$b=New-Object Win+Box;[void][Win]::GetWindowRect($h,[ref]$b);$b}
function Open-Menu{if(!(Menu)){Start-Process $exe '--open plugin' -Wait};Until 'the menu is open' 10 {Menu}}
function Luma{$script:luma=Start-Process $exe "--log `"$t\luma.log`"" -PassThru;Start-Sleep 5}
function Nexus{Start-Process "$t\Nexus.exe" -PassThru|Out-Null}
function Stop-Nexus{Get-Process Nexus -ErrorAction SilentlyContinue|Stop-Process -Force;Start-Sleep 1}
function Tall{$b=Menu;if($b){$b.B-$b.T}else{0}}

New-Item HKCU:\Software\Nexus -Force|Out-Null
Set-ItemProperty HKCU:\Software\Nexus Path "$t\Nexus.exe"
try{
 Mode ok;Nexus;Luma;Open-Menu
 Until 'the five games are there' 15 {(Shown) -eq 'games shown 5 online 1'}
 Start-Sleep 1;$full=Tall

 Mode drop;$n=(Lines).Count
 Until 'an answer was missed' 25 {(Lines|Select-Object -Skip $n) -match 'games list online 0'}
 Mode ok
 if((Tall) -ne $full){throw 'FAILED one missed answer changed the menu'}
 Until 'the next answer arrives' 10 {(Lines|Select-Object -Skip $n) -match 'games list online 1'}
 if((Lines|Select-Object -Skip $n) -match 'shown \d+ online 0'){throw 'FAILED one missed answer closed the menu'}
 'ok    one missed answer changes nothing'

 Mode nonsense
 Until 'after three Nexus counts as closed, and the games stay' 40 {(Shown) -eq 'games shown 5 online 0'}
 if((Tall) -ne $full){throw 'FAILED the menu shrank'}
 Mode ok
 Until 'it comes back by itself' 10 {(Shown) -eq 'games shown 5 online 1'}

 Stop-Nexus
 Until 'Nexus closed: the games stay' 40 {(Shown) -eq 'games shown 5 online 0'}
 Start-Process $exe '--exit' -Wait;[void]$luma.WaitForExit(10000)
 Remove-Item "$t\luma.log";Luma;Open-Menu
 Until 'also after Luma starts again' 15 {(Shown) -eq 'games shown 5 online 0'}
 Start-Sleep 1
 if((Tall) -ne $full){throw "FAILED the menu is $(Tall) high instead of $full"}

 $b=Menu;$k=($b.R-$b.L)/368
 [void][Win]::SetCursorPos($b.L+100*$k,$b.T+(10+54+46+22)*$k);Start-Sleep -Milliseconds 400
 [Win]::mouse_event(2,0,0,0,[UIntPtr]::Zero);[Win]::mouse_event(4,0,0,0,[UIntPtr]::Zero)
 Until 'a click starts Nexus, and then the game' 30 {(Get-Content "$t\launched.txt" -ErrorAction SilentlyContinue) -match 'game:2'}
 Start-Sleep 3
 if(@(Get-Content "$t\launched.txt").Count -ne 1){throw 'FAILED the game was started more than once'}
 if($luma.HasExited){throw 'FAILED Luma ended'}
 'ok    it is started once'
}finally{
 Start-Process $exe '--exit' -Wait;Stop-Nexus
 Remove-Item HKCU:\Software\Nexus -Recurse;Remove-Item "$env:LOCALAPPDATA\Luma\games.json" -ErrorAction SilentlyContinue
}
