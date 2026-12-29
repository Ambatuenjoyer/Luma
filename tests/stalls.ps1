# Holds up Windows' window manager for a few seconds, so that the screen takes no new pictures, and looks whether Luma still answers.
# Changes the PC it runs on: made for the throwaway Windows machine of .github/workflows/build.yml.
$ErrorActionPreference='Stop'
if(!$env:CI){throw 'This freezes the screen for a moment. Only for the build machine.'}
$repo=Split-Path $PSScriptRoot;$log="$env:TEMP\luma-stalls.log"
if(Test-Path $log){Remove-Item $log}
Add-Type @'
using System;using System.Diagnostics;using System.Runtime.InteropServices;using System.Threading;
public static class S {
 [DllImport("user32.dll",CharSet=CharSet.Unicode)] public static extern IntPtr FindWindowW(string c,string t);
 [DllImport("user32.dll")] static extern bool PostMessageW(IntPtr h,uint m,IntPtr w,IntPtr l);
 [DllImport("user32.dll")] static extern IntPtr SendMessageTimeoutW(IntPtr h,uint m,IntPtr w,IntPtr l,uint f,uint ms,out IntPtr r);
 [DllImport("ntdll.dll")] static extern int NtSuspendProcess(IntPtr p);
 [DllImport("ntdll.dll")] static extern int NtResumeProcess(IntPtr p);
 // The longest wait for an answer in ms, while the pointer moves over the bar and makes it draw.
 public static long Longest(string bar,int ms){
  IntPtr b=FindWindowW(bar,null),hub=FindWindowW("LumaHub",null),r;long worst=0;var all=Stopwatch.StartNew();
  if(b==IntPtr.Zero||hub==IntPtr.Zero)throw new Exception("Luma is not running");
  for(int i=0;all.ElapsedMilliseconds<ms;i++){
   PostMessageW(b,0x200,IntPtr.Zero,(IntPtr)((12<<16)|(5+i*37%900)));
   var one=Stopwatch.StartNew();SendMessageTimeoutW(hub,0,IntPtr.Zero,IntPtr.Zero,0,20000,out r);worst=Math.Max(worst,one.ElapsedMilliseconds);Thread.Sleep(15);
  }
  return worst;
 }
 public static long Held(string bar,int ms){
  Process.EnterDebugMode();long worst=0;Exception wrong=null;
  var dwm=Process.GetProcessesByName("dwm");int me=Process.GetCurrentProcess().SessionId;bool held=false;
  foreach(var d in dwm)if(d.SessionId==me){
   int e=NtSuspendProcess(d.Handle);if(e!=0)throw new Exception("cannot hold up the window manager: "+e.ToString("x"));held=true;
   var t=new Thread(()=>{try{worst=Longest(bar,ms);}catch(Exception x){wrong=x;}});t.Start();
   t.Join(ms+1000);NtResumeProcess(d.Handle);t.Join();
  }
  if(wrong!=null)throw wrong;if(!held)throw new Exception("no window manager here");return worst;
 }
}
'@
$bar=([regex]'BarClass\[\]\s*=\s*L"(\w+)"').Match((Get-Content "$repo\shell\main.cpp" -Raw)).Groups[1].Value
Get-Process luma-shell -ErrorAction SilentlyContinue|Stop-Process -Force
$slow="$env:LOCALAPPDATA\Luma\slow.txt";$before=@(Get-Content $slow -ErrorAction SilentlyContinue).Count
$run=Start-Process "$repo\local\shell\luma-shell.exe" "--dock --log `"$log`"" -PassThru
try{
 for($i=0;$i -lt 50 -and [S]::FindWindowW($bar,$null) -eq [IntPtr]::Zero;$i++){Start-Sleep -Milliseconds 200}
 Start-Sleep 8
 $calm=[S]::Longest($bar,4000);"ok    longest wait for an answer: $calm ms"
 $held=[S]::Held($bar,5000);"      with the screen held up for 5 s: $held ms"
 if($held -gt 400){throw "FAILED Luma stands still while the screen does: $held ms"}
 "ok    Luma goes on while the screen stands still"
 Start-Sleep 2
 $after=[S]::Longest($bar,3000);if($after -gt 400){throw "FAILED Luma did not recover: $after ms"}
 "ok    and afterwards: $after ms"
 if($run.HasExited){throw 'FAILED Luma has stopped'}
 # Written only once the bar has drawn again.
 $late=Get-Content $slow -ErrorAction SilentlyContinue|Select-Object -Skip $before|Where-Object{$_ -match "^\S+ \S+ $bar .* late (\d+) ms" -and [int]$Matches[1] -gt 3000}
 if(!$late){throw 'FAILED the bar did not draw again'}
 "ok    the bar draws again: $(@($late)[0])"
}catch{Get-Content $log -ErrorAction SilentlyContinue|Select-Object -Last 40;Get-Content $slow -ErrorAction SilentlyContinue|Select-Object -Last 20;throw}
finally{
 & "$repo\local\shell\luma-shell.exe" --exit;Start-Sleep 3
 Get-Process luma-shell -ErrorAction SilentlyContinue|Stop-Process -Force
 & "$repo\local\shell\luma-shell.exe" --restore-taskbar
}
