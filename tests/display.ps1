# Switches the screen to other sizes, as when going from a desk to a TV, and looks where Luma's bar and wallpaper end up.
# Changes the PC it runs on: made for the throwaway Windows machine of .github/workflows/build.yml.
$ErrorActionPreference='Stop'
if(!$env:CI){throw 'This changes the screen and the wallpaper. Only for the build machine.'}
$repo=Split-Path $PSScriptRoot;$t="$env:TEMP\luma-display-test"
if(Test-Path $t){Remove-Item $t -Recurse}
New-Item -ItemType Directory $t|Out-Null
Add-Type -ReferencedAssemblies System.Drawing @'
using System;using System.Collections.Generic;using System.Runtime.InteropServices;using System.Text;
public static class D {
 public struct Box { public int L,T,R,B; public override string ToString(){return L+","+T+","+R+","+B;} }
 [StructLayout(LayoutKind.Sequential,CharSet=CharSet.Unicode)] public struct Mode {
  [MarshalAs(UnmanagedType.ByValTStr,SizeConst=32)] public string Name; public ushort Spec,Driver,Size,Extra; public uint Fields;
  public int X,Y; public uint Turn,Fixed; public short Color,Duplex,YRes,TT,Collate; [MarshalAs(UnmanagedType.ByValTStr,SizeConst=32)] public string Form;
  public ushort Log; public uint Bits,W,H,Flags,Hz,u1,u2,u3,u4,u5,u6,u7,u8; }
 [DllImport("user32.dll",CharSet=CharSet.Unicode)] static extern bool EnumDisplaySettingsW(string d,int i,ref Mode m);
 [DllImport("user32.dll",CharSet=CharSet.Unicode)] static extern int ChangeDisplaySettingsW(ref Mode m,uint f);
 [DllImport("user32.dll",CharSet=CharSet.Unicode)] static extern bool SystemParametersInfoW(uint a,uint b,string p,uint f);
 [DllImport("user32.dll",EntryPoint="SystemParametersInfoW")] static extern bool Area(uint a,uint b,out Box r,uint f);
 [DllImport("user32.dll")] public static extern int GetSystemMetrics(int i);
 [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
 [DllImport("user32.dll")] static extern bool GetWindowRect(IntPtr h,out Box r);
 [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr h);
 [DllImport("user32.dll",CharSet=CharSet.Unicode)] static extern int GetClassNameW(IntPtr h,StringBuilder s,int n);
 delegate bool Each(IntPtr h,IntPtr p);
 [DllImport("user32.dll")] static extern bool EnumWindows(Each e,IntPtr p);
 [DllImport("user32.dll")] static extern bool EnumChildWindows(IntPtr h,Each e,IntPtr p);
 public static Mode Now(){var m=new Mode();m.Size=(ushort)Marshal.SizeOf(m);EnumDisplaySettingsW(null,-1,ref m);return m;}
 public static List<string> Sizes(){var l=new List<string>();var m=new Mode();m.Size=(ushort)Marshal.SizeOf(m);for(int i=0;EnumDisplaySettingsW(null,i,ref m);i++){var s=m.W+"x"+m.H;if(!l.Contains(s))l.Add(s);}return l;}
 public static int Set(uint w,uint h){var m=Now();m.W=w;m.H=h;m.Fields=0x180000;return ChangeDisplaySettingsW(ref m,0);}
 public static bool Wallpaper(string f){return SystemParametersInfoW(20,0,f,3);}
 public static string Work(){Box r;Area(48,0,out r,0);return r.ToString();}
 public static List<string> Find(string c){var l=new List<string>();Each look=(h,p)=>{var s=new StringBuilder(64);GetClassNameW(h,s,64);if(s.ToString()==c&&IsWindowVisible(h)){Box r;GetWindowRect(h,out r);l.Add(r.ToString());}return true;};
  EnumWindows((h,p)=>{look(h,p);EnumChildWindows(h,look,IntPtr.Zero);return true;},IntPtr.Zero);return l;}
}
'@
[void][D]::SetProcessDPIAware()
$bar=([regex]'BarClass\[\]\s*=\s*L"(\w+)"').Match((Get-Content "$repo\shell\main.cpp" -Raw)).Groups[1].Value
if(!$bar){throw 'What is the class of the bar called now?'}
function Until($what,$seconds,$test){
 for($end=(Get-Date).AddSeconds($seconds);(Get-Date) -lt $end;Start-Sleep -Milliseconds 300){if(& $test){"ok    $what";return}}
 "screen $([D]::GetSystemMetrics(0))x$([D]::GetSystemMetrics(1)), work area $([D]::Work()), bar $([D]::Find($bar)), wallpaper $([D]::Find('LumaWallpaper'))"
 foreach($f in 'shell','wallpaper'){"--- $f";Get-Content "$t\$f.log" -ErrorAction SilentlyContinue|Select-Object -Last 40};throw "FAILED $what"
}
function Fits($size){
 $w,$h=$size -split 'x'
 Until "$size`: the wallpaper fills the screen" 25 {(@([D]::Find('LumaWallpaper')) -join ' ') -eq "0,0,$w,$h"}
 Until "$size`: one bar, as wide as the screen" 10 {$b=@([D]::Find($bar));$b.Count -eq 1 -and $b[0] -match "^0,0,$w,\d+$"}
 $tall=([D]::Find($bar)[0] -split ',')[3]
 Until "$size`: programs get the rest of the screen" 10 {[D]::Work() -eq "0,$tall,$w,$h"}
}
Add-Type -AssemblyName System.Drawing
$p=New-Object Drawing.Bitmap 2600,1000;$g=[Drawing.Graphics]::FromImage($p);$g.Clear([Drawing.Color]::SteelBlue);$p.Save("$t\picture.png");$g.Dispose();$p.Dispose()
$first=[D]::Now();$start="$($first.W)x$($first.H)";$all=[D]::Sizes();"screen $start, can do $all"
$others=@($all|Where-Object{$_ -ne $start -and [int]($_ -split 'x')[0] -ge 1024}|Select-Object -Last 3)
if(!$others){throw 'This machine has only one screen size'}
Get-Process luma-shell,luma-wallpaper -ErrorAction SilentlyContinue|Stop-Process -Force
$run=@()
try{
 if(![D]::Wallpaper("$t\picture.png")){throw 'The wallpaper was not set'}
 $run+=Start-Process "$repo\local\shell\luma-shell.exe" "--dock --log `"$t\shell.log`"" -PassThru
 $wall=Start-Process "$repo\local\wallpaper\luma-wallpaper.exe" "--windows --log `"$t\first.log`"" -PassThru
 Until 'the wallpaper tells where it wants its depth' 25 {(Get-Content "$t\first.log" -Raw) -match 'expected in (\S.*?)\r?\n'}
 $scene=([regex]'expected in (\S.*?)\r?\n').Match((Get-Content "$t\first.log" -Raw)).Groups[1].Value
 Start-Process "$repo\local\wallpaper\luma-wallpaper.exe" --exit -Wait;$wall.WaitForExit()
 # A rendered scene for this one size. The other sizes should use it too.
 New-Item -ItemType Directory -Force $scene|Out-Null
 foreach($n in 'color-0','color-1','color-2','depth','depth-1','depth-2'){$p=New-Object Drawing.Bitmap ([int]$first.W+96),([int]$first.H+96);$g=[Drawing.Graphics]::FromImage($p);$g.Clear([Drawing.Color]::DimGray);$p.Save("$scene\$n.png");$g.Dispose();$p.Dispose()}
 $run+=Start-Process "$repo\local\wallpaper\luma-wallpaper.exe" "--windows --log `"$t\wallpaper.log`"" -PassThru
 Fits $start
 foreach($s in $others+$start){$w,$h=$s -split 'x';if([D]::Set($w,$h)){throw "Windows refused $s"};Fits $s}
 # There and back at once, before anything has settled.
 foreach($s in $others[0],$start,$others[0]){$w,$h=$s -split 'x';[void][D]::Set($w,$h);Start-Sleep -Milliseconds 300}
 Fits $others[0]
 $uses=@(Get-Content "$t\wallpaper.log"|Select-String 'screen \d+x\d+ uses (\S+)'|ForEach-Object{$_.Matches[0].Groups[1].Value}|Select-Object -Unique)
 if("$uses" -ne (Split-Path $scene -Leaf)){throw "FAILED the scene is not kept on every size: $uses"};'ok    the scene keeps its depth on every size'
 # Only other monitors restart Explorer, not another size. This machine has one monitor, so the restart itself is asked for.
 function Desktop{(Get-Process explorer -ErrorAction SilentlyContinue|Sort-Object Id|ForEach-Object Id) -join ' '}
 $old=Desktop;Start-Sleep 12
 if((Desktop) -ne $old -or (Get-Content "$t\shell.log" -Raw) -match 'explorer restarts'){throw 'FAILED another size alone restarted Explorer'};'ok    another size alone leaves Explorer running'
 Start-Process "$repo\local\shell\luma-shell.exe" --restart-explorer -Wait
 Until 'Explorer started again' 60 {(Get-Content "$t\shell.log" -Raw) -match 'explorer closed \d+ started \d+, there 1' -and (Desktop) -and (Desktop) -ne $old}
 Get-Content "$t\shell.log"|Select-String 'explorer (closed|restarts)'|Out-Host
 Start-Sleep 3
 Fits $others[0]
 if($run|Where-Object HasExited){throw 'FAILED a part of Luma ended'}
 "ok    both still run";Get-Content "$t\wallpaper.log"|Select-String 'screen|attached|FAILED|moved|changed|know'|Out-Host
}finally{
 [void][D]::Set($first.W,$first.H)
 Start-Process "$repo\local\wallpaper\luma-wallpaper.exe" --exit -Wait;Start-Process "$repo\local\shell\luma-shell.exe" --exit -Wait
}
