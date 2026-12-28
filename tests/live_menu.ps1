# Right-clicks the desktop and files in a folder made for this, and reports whose menu answers. About 25 s, moves the mouse.
Add-Type -AssemblyName System.Windows.Forms,System.Drawing,UIAutomationClient,UIAutomationTypes
Add-Type @"
using System;using System.Text;using System.Runtime.InteropServices;using System.Threading;
public static class D{
 [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();[DllImport("user32.dll")] public static extern bool SetCursorPos(int x,int y);
 [DllImport("user32.dll")] static extern void mouse_event(uint f,int x,int y,int d,IntPtr e);[DllImport("user32.dll",CharSet=CharSet.Unicode)] static extern IntPtr FindWindow(string c,string t);
 [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr h);[DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h,out uint p);
 [DllImport("user32.dll",CharSet=CharSet.Unicode)] static extern int GetClassName(IntPtr h,StringBuilder s,int n);[DllImport("user32.dll")] static extern IntPtr WindowFromPoint(System.Drawing.Point p);[DllImport("user32.dll")] static extern IntPtr GetParent(IntPtr h);
 public static string Chain(int x,int y){var o="";for(var h=WindowFromPoint(new System.Drawing.Point(x,y));h!=IntPtr.Zero;h=GetParent(h)){var s=new StringBuilder(64);GetClassName(h,s,64);o+=s+" < ";}return o;}
 public static void Right(int x,int y){SetCursorPos(x,y);Thread.Sleep(200);mouse_event(8,0,0,0,IntPtr.Zero);Thread.Sleep(50);mouse_event(16,0,0,0,IntPtr.Zero);}
 public static void Slip(int x,int y){SetCursorPos(x,y);Thread.Sleep(200);mouse_event(8,0,0,0,IntPtr.Zero);Thread.Sleep(30);SetCursorPos(x+25,y+12);Thread.Sleep(30);mouse_event(16,0,0,0,IntPtr.Zero);}
 public static string Menu(){var h=FindWindow("#32768",null);uint p=0;if(h==IntPtr.Zero||!IsWindowVisible(h))return "none";GetWindowThreadProcessId(h,out p);return System.Diagnostics.Process.GetProcessById((int)p).ProcessName;}
}
"@ -ReferencedAssemblies System.Drawing
[void][D]::SetProcessDPIAware(); $bad=0; $old=[Windows.Forms.Cursor]::Position
function Is($n,$g,$w){$ok=$g -like $w;if(!$ok){$script:bad++};"$(if($ok){'ok  '}else{'FAIL'}) $n ($g)"}
function Keys($k){[Windows.Forms.SendKeys]::SendWait($k);Start-Sleep -Milliseconds 700}
function Wait-Menu{for($i=0;$i -lt 40 -and [D]::Menu() -eq 'none';$i++){Start-Sleep -Milliseconds 100};"$([D]::Menu())"}
$d=Join-Path $PWD 'local\menu-test'; New-Item -ItemType Directory "$d\Folder" -Force|Out-Null; Remove-Item "$d\gamma.txt" -ErrorAction SilentlyContinue; 'a'|Set-Content "$d\alpha.txt"
$sh=New-Object -ComObject Shell.Application
$sh.Open($d); $win=$null; for($i=0;$i -lt 50 -and !$win;$i++){Start-Sleep -Milliseconds 100;$win=$sh.Windows()|?{$_.Document.Folder.Self.Path -eq $d}|select -First 1}
$win.Left=600;$win.Top=300;$win.Width=1100;$win.Height=700;Start-Sleep -Milliseconds 1200
$root=[Windows.Automation.AutomationElement]::FromHandle([IntPtr]$win.HWND)
function Spot($n){$c=[Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::ControlTypeProperty,[Windows.Automation.ControlType]::ListItem);foreach($e in $root.FindAll('Descendants',$c)){if($e.Current.Name -like "$n*"){$r=$e.Current.BoundingRectangle;return [int]($r.X+$r.Width/4),[int]($r.Y+$r.Height/2)}}}
$p=Spot 'alpha'; "file at $p : $([D]::Chain($p[0],$p[1]))"
[D]::Right($p[0],$p[1]);Is 'menu on a file is Luma''s' (Wait-Menu) 'luma-menu';Keys '{ESC}{ESC}'
$p=Spot 'Folder';[D]::Right($p[0],$p[1]);Is 'menu on a folder' (Wait-Menu) 'luma-menu';Keys '{ESC}{ESC}'
$r=$root.Current.BoundingRectangle;[D]::Right([int]($r.X+$r.Width*.6),[int]($r.Y+$r.Height*.8));Is 'menu on empty space' (Wait-Menu) 'luma-menu';Keys '{ESC}{ESC}'
$win.Quit()
$sh.ToggleDesktop();Start-Sleep 1;"desktop: $([D]::Chain(2600,900))"
[D]::Right(2600,900);Is 'menu on the desktop' (Wait-Menu) 'luma-menu'
$b=New-Object Drawing.Bitmap 760,760;$g=[Drawing.Graphics]::FromImage($b);$g.CopyFromScreen(2500,600,0,0,$b.Size);$b.Save("$PWD\local\menu.png")
[D]::Right(1500,900);Start-Sleep -Milliseconds 700;Is 'second click opens a new one' (Wait-Menu) 'luma-menu';Keys '{ESC}{ESC}'
$others=0;for($i=0;$i -lt 8;$i++){[D]::Slip((900+$i*400),900);if((Wait-Menu) -ne 'luma-menu'){$others++};Keys '{ESC}{ESC}'};Is 'quick clicks with a moving mouse, not Luma''s' "$others" '0'
Keys '{ESC}{ESC}';$sh.ToggleDesktop();[void][D]::SetCursorPos($old.X,$old.Y)
"$bad failed"
