# Lets a file grow in a full Downloads folder, as a browser does, and looks whether Luma still answers at once.
# Fills the Downloads folder of the PC it runs on: made for the throwaway Windows machine of .github/workflows/build.yml.
$ErrorActionPreference='Stop'
if(!$env:CI){throw 'This fills the Downloads folder. Only for the build machine.'}
$repo=Split-Path $PSScriptRoot;$log="$env:TEMP\luma-downloads.log";if(Test-Path $log){Remove-Item $log}
Add-Type @'
using System;using System.Diagnostics;using System.IO;using System.Runtime.InteropServices;using System.Threading;
public static class Pace {
 [DllImport("user32.dll",CharSet=CharSet.Unicode)] public static extern IntPtr FindWindowW(string c,string t);
 [DllImport("user32.dll")] static extern IntPtr SendMessageTimeoutW(IntPtr h,uint m,IntPtr w,IntPtr l,uint f,uint ms,out IntPtr r);
 public static void Fill(string dir,int n){for(int i=0;i<n;i++)File.WriteAllText(Path.Combine(dir,"luma-test-"+i+".txt"),"x");}
 // {longest wait in ms, share of the time in % that Luma did not answer within 15 ms}
 public static long[] Answers(string file,int ms){
  IntPtr hub=FindWindowW("LumaHub",null),r;if(hub==IntPtr.Zero)throw new Exception("Luma is not running");
  bool stop=false;Thread t=null;Exception wrong=null;
  if(!string.IsNullOrEmpty(file)){t=new Thread(()=>{try{var part=new byte[262144];using(var f=new FileStream(file,FileMode.Create,FileAccess.Write,FileShare.ReadWrite|FileShare.Delete))while(!stop){f.Write(part,0,part.Length);f.Flush();Thread.Sleep(30);}}catch(Exception x){wrong=x;}});t.Start();}
  long worst=0,slow=0;var all=Stopwatch.StartNew();
  while(all.ElapsedMilliseconds<ms){var one=Stopwatch.StartNew();SendMessageTimeoutW(hub,0,IntPtr.Zero,IntPtr.Zero,0,20000,out r);long w=one.ElapsedMilliseconds;worst=Math.Max(worst,w);if(w>15)slow+=w;Thread.Sleep(5);}
  long total=all.ElapsedMilliseconds;stop=true;if(t!=null)t.Join();if(wrong!=null)throw new Exception("cannot write: "+wrong.Message);return new long[]{worst,slow*100/total};
 }
}
'@
$dir=(New-Object -ComObject Shell.Application).NameSpace('shell:Downloads').Self.Path
Get-Process luma-shell -ErrorAction SilentlyContinue|Stop-Process -Force
Write-Host "fills $dir";[Pace]::Fill($dir,8000);Write-Host 'starts Luma'
$run=Start-Process "$repo\local\shell\luma-shell.exe" "--dock --log `"$log`"" -PassThru
function Said($what,$pattern){for($i=0;$i -lt 40;$i++){if(Select-String -Path $log -Pattern $pattern -Quiet){"ok    $what";return};Start-Sleep -Milliseconds 250};throw "FAILED $what"}
try{
 for($i=0;$i -lt 50 -and [Pace]::FindWindowW('LumaHub',$null) -eq [IntPtr]::Zero;$i++){Start-Sleep -Milliseconds 200}
 Write-Host 'Luma is up';Start-Sleep 8
 $calm=[Pace]::Answers($null,3000);Write-Host "      at rest: longest wait $($calm[0]) ms, held up $($calm[1]) % of the time"
 $busy=[Pace]::Answers("$dir\luma-test.iso.part",10000);Write-Host "      during a download: longest wait $($busy[0]) ms, held up $($busy[1]) % of the time"
 if($busy[1] -gt 10 -or $busy[0] -gt 150){throw 'FAILED a download holds Luma up'}
 'ok    a download does not hold Luma up'
 Said 'Luma sees the running download' 'downloads \d+ running 1'
 Rename-Item "$dir\luma-test.iso.part" 'luma-test.iso'
 for($i=0;$i -lt 40 -and @(Select-String -Path $log -Pattern 'downloads \d+ running')[-1].Line -notmatch 'running 0';$i++){Start-Sleep -Milliseconds 250}
 if($i -eq 40){throw 'FAILED the download is still shown as running'};'ok    and that it is done'
 if($run.HasExited){throw 'FAILED Luma has stopped'}
}catch{Get-Content $log -ErrorAction SilentlyContinue|Select-Object -Last 30;throw}
finally{
 Start-Process "$repo\local\shell\luma-shell.exe" '--exit' -Wait;Start-Sleep 3
 Get-Process luma-shell -ErrorAction SilentlyContinue|Stop-Process -Force
 Start-Process "$repo\local\shell\luma-shell.exe" '--restore-taskbar' -Wait
 Get-ChildItem $dir -Filter 'luma-test*'|Remove-Item -Force
}
