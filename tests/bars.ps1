# The bar and the dock with a fullscreen window: one that grows, a change of screens, a restart of Explorer.
# Restarts Explorer: made for the throwaway Windows machine of .github/workflows/build.yml.
$ErrorActionPreference='Stop'
if(!$env:CI){throw 'This restarts Explorer. Only for the build machine.'}
$repo=Split-Path $PSScriptRoot;$t="$env:TEMP\luma-bars-test";$exe="$repo\local\shell\luma-shell.exe"
if(Test-Path $t){Remove-Item $t -Recurse}
New-Item -ItemType Directory $t|Out-Null
Add-Type @'
using System;using System.Runtime.InteropServices;
public static class Bars {
 [DllImport("user32.dll",CharSet=CharSet.Unicode)] public static extern IntPtr FindWindowW(string c,string t);
 [DllImport("user32.dll",CharSet=CharSet.Unicode)] public static extern IntPtr FindWindowExW(IntPtr p,IntPtr a,string c,string t);
 [DllImport("user32.dll")] public static extern IntPtr GetWindow(IntPtr h,uint c);
 [DllImport("user32.dll")] public static extern int GetWindowLongW(IntPtr h,int i);
 [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
 [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h,int c);
 [DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr h,uint m,IntPtr w,IntPtr l);
 [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h,IntPtr a,int x,int y,int w,int t,uint f);
 [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h,out uint p);
 public static IntPtr Find(string c){return FindWindowW(c,null);}
 public static bool Top(string c){var h=Find(c);return h!=IntPtr.Zero&&(GetWindowLongW(h,-20)&8)!=0;}
 public static bool Above(IntPtr a,IntPtr b){for(var h=a;h!=IntPtr.Zero;h=GetWindow(h,2))if(h==b)return true;return false;}
 public static IntPtr Native(){for(var h=IntPtr.Zero;(h=FindWindowExW(IntPtr.Zero,h,"Shell_TrayWnd",null))!=IntPtr.Zero;){uint p;GetWindowThreadProcessId(h,out p);
  try{if(System.Diagnostics.Process.GetProcessById((int)p).ProcessName.ToLower()=="explorer")return h;}catch(ArgumentException){}}return IntPtr.Zero;}
}
'@
# Follows mode.txt: small or full. It keeps the focus and tells nobody when it changes.
Add-Type -OutputType WindowsApplication -OutputAssembly "$t\Full.exe" -ReferencedAssemblies System.Windows.Forms,System.Drawing -TypeDefinition @'
using System;using System.IO;using System.Drawing;using System.Windows.Forms;
static class Full { [STAThread] static void Main() {
 var f=new Form{Text="Luma fullscreen test",FormBorderStyle=FormBorderStyle.None,StartPosition=FormStartPosition.Manual,Bounds=new Rectangle(200,200,300,200)};
 var was="small";var t=new Timer{Interval=100};
 t.Tick+=delegate{string m;try{m=File.ReadAllText(AppDomain.CurrentDomain.BaseDirectory+"mode.txt").Trim();}catch(IOException){return;}
  if(m==was)return;was=m;
  if(m=="full")f.Bounds=Screen.PrimaryScreen.Bounds;else f.Bounds=new Rectangle(200,200,300,200);};
 t.Start();f.Shown+=delegate{f.Activate();};Application.Run(f);
} }
'@
function Mode($m){Set-Content "$t\mode.txt" $m}
function Until($what,$seconds,$test){
 for($end=(Get-Date).AddSeconds($seconds);(Get-Date) -lt $end;Start-Sleep -Milliseconds 200){if(& $test){"ok    $what";return}}
 Get-Content "$t\luma.log" -ErrorAction SilentlyContinue|Select-Object -Last 60|Out-Host;throw "FAILED $what"
}
function Game{[Bars]::FindWindowW([NullString]::Value,'Luma fullscreen test')}
function Behind{!([Bars]::Top('LumaTopBar')) -and !([Bars]::Top('LumaDock')) -and [Bars]::Above((Game),[Bars]::Find('LumaTopBar'))}
function InFront{[Bars]::Top('LumaTopBar') -and [Bars]::Top('LumaDock')}
function Stays($what,$test){for($i=0;$i -lt 20;$i++){if(!(& $test)){throw "FAILED $what"};Start-Sleep -Milliseconds 200};"ok    $what"}
function Hidden{$n=[Bars]::Native();$n -ne [IntPtr]::Zero -and ![Bars]::IsWindowVisible($n)}

Mode small
$luma=Start-Process $exe "--dock --keep-windows-key --log `"$t\luma.log`"" -PassThru;Start-Sleep 5
try{
 Start-Process "$t\Full.exe"
 Until 'the bar stays in front of a small window' 10 {(Game) -ne [IntPtr]::Zero -and (InFront)}
 Start-Sleep 1
 Mode full
 Until 'a window that grows to fullscreen covers the bar' 5 {Behind}
 function Rebuilds{@(Get-Content "$t\luma.log"|Select-String '^\d+ screens ').Count}
 $n=Rebuilds
 [void][Bars]::PostMessageW([Bars]::Find('LumaHub'),0x7E,[IntPtr]32,[IntPtr]::Zero)
 Until 'the bars are built again' 10 {(Rebuilds) -gt $n} # About a second later, once the screens have settled.
 Start-Sleep -Milliseconds 500
 Stays 'it still does after a change of screens' {Behind}
 Mode small
 Until 'the bar comes back' 5 {InFront}
 [void][Bars]::SetWindowPos([Bars]::Find('LumaTopBar'),[IntPtr]1,0,0,0,0,0x13)
 Until 'a bar that was put behind comes back by itself' 6 {InFront}

 if([Bars]::Native() -eq [IntPtr]::Zero){throw 'FAILED Explorer has no taskbar here'}
 Until 'the Windows taskbar is hidden' 5 {Hidden}
 [void][Bars]::ShowWindow([Bars]::Native(),8)
 Until 'and hidden again when it comes back' 5 {Hidden}

 Mode full
 Until 'fullscreen again' 5 {Behind}
 $old=[Bars]::Native()
 Get-Process explorer|Stop-Process -Force
 Start-Sleep 3
 if(!(Get-Process explorer -ErrorAction SilentlyContinue)){Start-Process explorer.exe}
 Until 'Explorer is back' 40 {$n=[Bars]::Native();$n -ne [IntPtr]::Zero -and $n -ne $old}
 Until 'its taskbar is hidden' 10 {Hidden}
 Start-Sleep 3
 Get-Process Full|Stop-Process -Force
 Until 'the bar is there when the fullscreen window closes' 6 {InFront}
 Stays 'the Windows taskbar stays away' {(Hidden) -and (InFront)}
 if($luma.HasExited){throw 'FAILED Luma ended'}
}finally{
 Get-Process Full -ErrorAction SilentlyContinue|Stop-Process -Force
 Start-Process $exe '--exit' -Wait
}
