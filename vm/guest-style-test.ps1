# Runs on the guest's signed-in desktop. Opens each Windows surface and records what happened.
param([int]$Stage)
$ErrorActionPreference='Stop'
if($env:COMPUTERNAME -ne 'LUMA-XAML-LAB'){throw 'Guest only.'}
$out='C:\LumaLab\results'; $log=[ordered]@{stage=$Stage}; $since=Get-Date
try{
 Add-Type -AssemblyName System.Drawing,System.Windows.Forms
 Add-Type @"
using System;using System.Runtime.InteropServices;using System.Threading;
public static class K{
 [DllImport("user32.dll")] static extern void keybd_event(byte k,byte s,uint f,IntPtr e);
 [DllImport("user32.dll")] static extern bool SetCursorPos(int x,int y);
 [DllImport("user32.dll")] static extern void mouse_event(uint f,int x,int y,int d,IntPtr e);
 [DllImport("user32.dll",CharSet=CharSet.Unicode)] static extern IntPtr FindWindow(string c,string t);
 [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr h);
 public static bool Exists(){return FindWindow("Shell_TrayWnd",null)!=IntPtr.Zero;}
 public static bool Tray(){var h=FindWindow("Shell_TrayWnd",null);return h!=IntPtr.Zero&&IsWindowVisible(h);}
 public static void Left(int x,int y){SetCursorPos(x,y);Thread.Sleep(200);mouse_event(2,0,0,0,IntPtr.Zero);mouse_event(4,0,0,0,IntPtr.Zero);Thread.Sleep(600);}
 public static void Chord(params byte[] k){foreach(var c in k)keybd_event(c,0,0,IntPtr.Zero);Thread.Sleep(60);for(int i=k.Length;i-->0;)keybd_event(k[i],0,2,IntPtr.Zero);}
 public static void Move(int x,int y){for(int i=30;i-->0;){SetCursorPos(x-i,y);Thread.Sleep(12);}}
 public static void Right(int x,int y){SetCursorPos(x,y);Thread.Sleep(200);mouse_event(8,0,0,0,IntPtr.Zero);mouse_event(16,0,0,0,IntPtr.Zero);}
}
"@
 function Shot($name){
  $b=[Windows.Forms.SystemInformation]::VirtualScreen
  $i=[Drawing.Bitmap]::new($b.Width,$b.Height);$g=[Drawing.Graphics]::FromImage($i)
  $g.CopyFromScreen($b.Location,[Drawing.Point]::Empty,$b.Size);$i.Save("$out\s$Stage-$name.png");$g.Dispose();$i.Dispose()
 }
 for($i=0;!(Get-Process explorer -ErrorAction SilentlyContinue) -and $i -lt 15;$i++){Start-Sleep 1}
 if(!(Get-Process explorer -ErrorAction SilentlyContinue)){Start-Process explorer}
 $sw=[Diagnostics.Stopwatch]::StartNew()
 while(![K]::Exists() -and $sw.Elapsed.TotalSeconds -lt 45){Start-Sleep -Milliseconds 500}
 $log.taskbar_created_after_s=if([K]::Exists()){[Math]::Round($sw.Elapsed.TotalSeconds,1)}else{'not within 45 s'}
 Start-Sleep 6
 if(!(Get-Process luma-shell -ErrorAction SilentlyContinue)){Start-Process C:\LumaLab\shell\luma-shell.exe -ArgumentList "--dock";Start-Sleep 3}
 $log.windows_taskbar_visible=[K]::Tray()
 # An elevated window in front would swallow the keys below, so focus the desktop first.
 [K]::Left(760,300)
 Shot 'desktop'
 if($Stage -eq 1){
  [K]::Chord(0x5B);Start-Sleep 5;Shot 'start';[K]::Chord(0x1B);Start-Sleep 1
  [K]::Chord(0x5B,0x4E);Start-Sleep 4;Shot 'notifications';[K]::Chord(0x1B);Start-Sleep 1
  [K]::Chord(0x5B,0x41);Start-Sleep 4;Shot 'quick-settings';[K]::Chord(0x1B);Start-Sleep 1
 }else{
  [K]::Move(500,742);Start-Sleep 1;Shot 'dock-hover'
  [K]::Right(760,300);Start-Sleep 3;Shot 'desktop-menu';[K]::Chord(0x1B);Start-Sleep 1
  [K]::Chord(0x5B,0x45);Start-Sleep 6;[K]::Chord(0x11,0x54);Start-Sleep 3;Shot 'explorer'
  [K]::Chord(0x10,0x79);Start-Sleep 3;Shot 'classic-menu';[K]::Chord(0x1B);Start-Sleep 1
  [K]::Chord(0x12,0x73);Start-Sleep 1
 }
 $log.loaded=@(foreach($p in Get-Process explorer,StartMenuExperienceHost,ShellHost,SearchHost,ShellExperienceHost -ErrorAction SilentlyContinue){
  try{$p.Modules | Where-Object ModuleName -like '*_luma.dll' | ForEach-Object {"$($p.ProcessName): $($_.ModuleName)"}}catch{"$($p.ProcessName): $($_.Exception.Message)"}})
}catch{$log.error="line $($_.InvocationInfo.ScriptLineNumber): $($_.Exception.Message)"}
finally{
 $log.crashes=@(Get-WinEvent -FilterHashtable @{LogName='Application';Id=1000,1002;StartTime=$since.AddSeconds(-30)} -ErrorAction SilentlyContinue | ForEach-Object {"$($_.TimeCreated.ToString('HH:mm:ss')) "+(($_.Message -split "`r?`n")[0..1] -join ' ')})
 $log | ConvertTo-Json | Set-Content "$out\style-$Stage.json" -Encoding utf8
 'done' | Set-Content "$out\style-$Stage.done"
}
