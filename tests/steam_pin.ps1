# A pin made from Steam's window, whose helper program opens nothing by itself, starts Steam; an open window still belongs to it.
# With stand-ins for both programs. Replaces the taskbar's pins: made for the throwaway Windows machine of .github/workflows/build.yml.
$ErrorActionPreference='Stop'
if(!$env:CI){throw 'This replaces the pins. Only for the build machine.'}
$repo=Split-Path $PSScriptRoot;$t="$env:TEMP\luma-steam-test";$exe="$repo\local\shell\luma-shell.exe";$dock="$env:LOCALAPPDATA\Luma\dock.txt"
if(Test-Path $t){Remove-Item $t -Recurse}
$cef="$t\Steam\bin\cef\cef.win64"
New-Item -ItemType Directory $cef,(Split-Path $dock) -Force|Out-Null
Add-Type @'
using System;using System.Runtime.InteropServices;
public static class Pin {
 [DllImport("user32.dll",CharSet=CharSet.Unicode)] static extern IntPtr FindWindowW(string c,string t);
 [DllImport("user32.dll")] static extern bool PostMessageW(IntPtr h,uint m,IntPtr w,IntPtr l);
 [DllImport("user32.dll")] static extern bool IsIconic(IntPtr h);
 [DllImport("user32.dll")] public static extern bool SetCursorPos(int x,int y);
 [DllImport("user32.dll")] public static extern int GetSystemMetrics(int i);
 public static IntPtr Window(){return FindWindowW(null,"Luma Steam test");}
 public static bool Small(){return IsIconic(Window());}
 public static void Click(){var h=FindWindowW("LumaDock",null);if(h==IntPtr.Zero)throw new Exception("no dock");
  var at=new IntPtr(29<<16|98);PostMessageW(h,0x201,new IntPtr(1),at);PostMessageW(h,0x202,IntPtr.Zero,at);} // The first icon after Start. See Painter::dock.
}
'@
Add-Type -OutputType WindowsApplication -OutputAssembly "$t\Steam\steam.exe" -TypeDefinition @'
static class Steam { static void Main() { System.IO.File.AppendAllText(System.AppDomain.CurrentDomain.BaseDirectory+"started.txt","x"); } }
'@
Add-Type -OutputType WindowsApplication -OutputAssembly "$cef\steamwebhelper.exe" -ReferencedAssemblies System.Windows.Forms -TypeDefinition @'
using System.Windows.Forms;
static class Helper { static void Main(string[] a) { if(a.Length==0)return;var f=new Form{Text="Luma Steam test"};f.Shown+=delegate{f.Activate();};Application.Run(f); } }
'@
function Starts{if(Test-Path "$t\Steam\started.txt"){(Get-Content "$t\Steam\started.txt" -Raw).Length}else{0}}
function Until($what,$seconds,$test){
 for($end=(Get-Date).AddSeconds($seconds);(Get-Date) -lt $end;Start-Sleep -Milliseconds 200){if(& $test){"ok    $what";return}}
 throw "FAILED $what"
}
$before=if(Test-Path $dock){[IO.File]::ReadAllBytes($dock)}
$helper="$cef\steamwebhelper.exe".ToLower()
[IO.File]::WriteAllText($dock,"`nsteamwebhelper.exe`t$helper`tvalve.steam.client`t$helper`n")
$luma=Start-Process $exe "--dock --keep-windows-key --log `"$t\luma.log`"" -PassThru;Start-Sleep 5
try{
 [void][Pin]::SetCursorPos([int]([Pin]::GetSystemMetrics(0)/2),[Pin]::GetSystemMetrics(1)-1);Start-Sleep 1
 [Pin]::Click()
 Until 'a closed Steam is started, not its helper' 10 {(Starts) -eq 1}
 Start-Process "$cef\steamwebhelper.exe" window
 Until 'the window is there' 10 {[Pin]::Window() -ne [IntPtr]::Zero}
 Start-Sleep 2
 [Pin]::Click();Start-Sleep 1
 if(![Pin]::Small()){[Pin]::Click()} # The first click only brings it forward where Windows did not let it come to the front.
 Until 'the icon belongs to the open window' 5 {[Pin]::Small()}
 if((Starts) -ne 1){throw 'FAILED Steam was started again although its window is open'}
 if($luma.HasExited){throw 'FAILED Luma ended'}
}finally{
 Get-Process steamwebhelper -ErrorAction SilentlyContinue|Where-Object Path -eq "$cef\steamwebhelper.exe"|Stop-Process -Force
 Start-Process $exe '--exit' -Wait
 if($before){[IO.File]::WriteAllBytes($dock,$before)}else{Remove-Item $dock -ErrorAction SilentlyContinue}
}
