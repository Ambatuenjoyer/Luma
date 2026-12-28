# Presses the Windows key with Task Manager and with another administrator window in front, and reports what opens.
# Needs administrator rights itself, or it could not press keys there. Takes about 20 s and takes the focus.
param([string]$Out)
Add-Type -AssemblyName System.Windows.Forms
Add-Type @"
using System;using System.Collections.Generic;using System.Diagnostics;using System.Runtime.InteropServices;using System.Text;
public static class A{[DllImport("user32.dll")] public static extern void keybd_event(byte v,byte s,uint f,IntPtr e);[DllImport("user32.dll")] static extern IntPtr GetForegroundWindow();[DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h,out int p);[DllImport("user32.dll",CharSet=CharSet.Unicode)] static extern int GetClassName(IntPtr h,StringBuilder s,int n);[DllImport("user32.dll")] static extern bool SetForegroundWindow(IntPtr h);[DllImport("user32.dll")] static extern short GetAsyncKeyState(int k);
public static string Front(){int p;var h=GetForegroundWindow();GetWindowThreadProcessId(h,out p);var s=new StringBuilder(64);GetClassName(h,s,64);try{return s+"/"+Process.GetProcessById(p).ProcessName;}catch{return s.ToString();}}
public static void To(IntPtr h){keybd_event(0x12,0,0,IntPtr.Zero);keybd_event(0x12,0,2,IntPtr.Zero);SetForegroundWindow(h);}
public static bool Stuck(){foreach(int k in new[]{0x5B,0x5C,0x10,0x11,0x12,0x1B})if(GetAsyncKeyState(k)<0)return true;return false;}
public static string Watch(int ms){var l=new List<string>();var t=Stopwatch.StartNew();while(t.ElapsedMilliseconds<ms){var f=Front();if(l.Count==0||l[l.Count-1]!=f)l.Add(f);System.Windows.Forms.Application.DoEvents();System.Threading.Thread.Sleep(4);}return string.Join(" > ",l.ToArray());}}
"@ -ReferencedAssemblies System.Windows.Forms
$lines=@();$bad=0
function Tap([byte[]]$k){foreach($x in $k){[A]::keybd_event($x,0,0,[IntPtr]::Zero)};[array]::Reverse($k);foreach($x in $k){[A]::keybd_event($x,0,2,[IntPtr]::Zero)}}
function Is($name,$got,$ok){if(!$ok){$script:bad++};$script:lines+="$(if($ok){'ok  '}else{'FAIL'}) $name ($got)"}
# Nothing is pressed or typed unless the test's own window is in front.
function Front-Is([IntPtr]$h,$class){for($i=0;$i -lt 5;$i++){[A]::To($h);$null=[A]::Watch(400);if([A]::Front() -like "$class*"){return $true}};$false}
function Try-Key($name,$keys,[IntPtr]$h,$class,$want){
 if(!(Front-Is $h $class)){Is "$name - window not in front" ([A]::Front()) $false;return}
 Tap $keys;$seen=[A]::Watch(1400)
 Is $name $seen (($seen -like "*$want*") -and ($seen -notmatch 'StartMenuExperienceHost|SearchHost'))
 if([A]::Front() -match 'LumaSearch|StartMenu|SearchHost'){Tap @(0x1B);$null=[A]::Watch(700)}
}
$had=Get-Process Taskmgr -ErrorAction SilentlyContinue
$tm=if($had){$had[0]}else{Start-Process taskmgr.exe -PassThru};for($i=0;$i -lt 40 -and !$tm.MainWindowHandle;$i++){Start-Sleep -Milliseconds 100;$tm.Refresh()}
$null=[A]::Watch(1200)
if($tm.MainWindowHandle){
 Try-Key 'Task Manager, Windows key' @(0x5B) $tm.MainWindowHandle 'TaskManager' 'LumaSearch'
 Try-Key 'Task Manager, Windows key again' @(0x5B) $tm.MainWindowHandle 'TaskManager' 'LumaSearch'
 Try-Key 'Task Manager, Ctrl+Esc' @(0x11,0x1B) $tm.MainWindowHandle 'TaskManager' 'LumaSearch'
 Try-Key 'Task Manager, Win+S' @(0x5B,0x53) $tm.MainWindowHandle 'TaskManager' 'LumaSearch'
}else{Is 'Task Manager opens' 'no window' $false}
if(!$had){Stop-Process $tm.Id -Force}
$f=New-Object Windows.Forms.Form;$f.Text='Luma key test';$b=New-Object Windows.Forms.TextBox;$f.Controls.Add($b);$f.TopMost=$true;$f.Show();$b.Focus()|Out-Null
Try-Key 'Administrator window, Windows key' @(0x5B) $f.Handle 'WindowsForms' 'LumaSearch'
if(Front-Is $f.Handle 'WindowsForms'){$b.Focus()|Out-Null;foreach($c in 0x4C,0x55,0x4D,0x41){Tap @($c)};$null=[A]::Watch(300);Is 'typing arrives unchanged' $b.Text ($b.Text -eq 'luma')}else{Is 'typing - window not in front' ([A]::Front()) $false}
Is 'no key is left held down' ([A]::Stuck()) (![A]::Stuck())
$f.Close()
$lines+="$bad failed";if($Out){$lines|Set-Content $Out -Encoding utf8}else{$lines}
