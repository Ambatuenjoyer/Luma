# Runs inside the lab guest, in the signed-in user's desktop session: depth wallpaper and right-click menu.
$ErrorActionPreference='Stop'
if($env:COMPUTERNAME -ne 'LUMA-XAML-LAB'){throw 'Guest only.'}
$lab='C:\LumaLab'; $out="$lab\results"; $log=[ordered]@{}
try{
 Add-Type -AssemblyName System.Drawing,System.Windows.Forms
 Add-Type @"
using System;using System.Text;using System.Runtime.InteropServices;using System.Threading;
public static class D{
 [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
 [DllImport("user32.dll")] public static extern bool SetCursorPos(int x,int y);
 [DllImport("user32.dll")] static extern void mouse_event(uint f,int x,int y,int d,IntPtr e);
 [DllImport("user32.dll")] static extern void keybd_event(byte k,byte s,uint f,IntPtr e);
 [DllImport("user32.dll",CharSet=CharSet.Unicode)] static extern IntPtr FindWindow(string c,string t);
 [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr h);
 [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h,out uint p);
 public static void Glide(int x,int y,int n){var p=System.Windows.Forms.Cursor.Position;for(int i=1;i<=n;i++){SetCursorPos(p.X+(x-p.X)*i/n,p.Y+(y-p.Y)*i/n);Thread.Sleep(15);}}
 public static void Right(int x,int y){Glide(x,y,12);Thread.Sleep(150);mouse_event(8,0,0,0,IntPtr.Zero);Thread.Sleep(60);mouse_event(16,0,0,0,IntPtr.Zero);}
 public static void Left(int x,int y){Glide(x,y,12);Thread.Sleep(150);mouse_event(2,0,0,0,IntPtr.Zero);Thread.Sleep(60);mouse_event(4,0,0,0,IntPtr.Zero);}
 public static void Down(byte k){keybd_event(k,0,0,IntPtr.Zero);} public static void Up(byte k){keybd_event(k,0,2,IntPtr.Zero);}
 public static uint MenuOwner(){var h=FindWindow("#32768",null);uint p=0;if(h!=IntPtr.Zero&&IsWindowVisible(h))GetWindowThreadProcessId(h,out p);return p;}
}
"@ -ReferencedAssemblies System.Windows.Forms,System.Drawing
 [void][D]::SetProcessDPIAware()
 function Snap{$b=[Windows.Forms.SystemInformation]::VirtualScreen;$i=[Drawing.Bitmap]::new($b.Width,$b.Height);$g=[Drawing.Graphics]::FromImage($i);$g.CopyFromScreen($b.Location,[Drawing.Point]::Empty,$b.Size);$g.Dispose();$i}
 function Shot($n){$i=Snap;$i.Save("$out\$n.png");$i.Dispose()}
 function Differ($a,$b){$n=0;for($y=60;$y -lt 660;$y+=12){for($x=140;$x -lt 1000;$x+=12){$p=$a.GetPixel($x,$y);$q=$b.GetPixel($x,$y);if([Math]::Abs($p.R-$q.R)+[Math]::Abs($p.G-$q.G)+[Math]::Abs($p.B-$q.B) -gt 12){$n++}}};$n}
 function Keys($k){[Windows.Forms.SendKeys]::SendWait($k)}
 $shell=New-Object -ComObject Shell.Application
 $shell.Windows() | ForEach-Object {$_.Quit()}; $shell.MinimizeAll(); Start-Sleep 1
 $before=(Get-ItemProperty 'HKCU:\Control Panel\Desktop').WallPaper
 Shot 'd0-before'
 $w=Start-Process "$lab\wallpaper\luma-wallpaper.exe" -ArgumentList "$lab\wallpaper\lake","--log","$out\wallpaper.log" -PassThru
 $m=Start-Process "$lab\menu\luma-menu.exe" -ArgumentList '--log',"$out\menu.log" -PassThru
 [void]$w.Handle;[void]$m.Handle
 [void][D]::SetCursorPos(300,400);Start-Sleep 6; Shot 'd1-wallpaper'
 $log.wallpaper_running=!$w.HasExited;$log.menu_running=!$m.HasExited
 [D]::Glide(150,300,20);Start-Sleep 5;$a=Snap;[D]::Glide(1000,300,20);Start-Sleep 5;$b=Snap;$log.points_moved_by_mouse=Differ $a $b;$b.Save("$out\d2-right.png")
 $w.Refresh();$c=$w.TotalProcessorTime.TotalMilliseconds;Start-Sleep 8;$w.Refresh();$log.idle_cpu_ms_in_8s=$w.TotalProcessorTime.TotalMilliseconds-$c;$log.wallpaper_private_mb=[int]($w.PrivateMemorySize64/1MB)
 # Right-click on empty space, then on an icon, then on a file in Explorer.
 [D]::Right(560,300);Start-Sleep 3;Shot 'm1-desktop';$log.desktop_menu_is_luma=[D]::MenuOwner() -eq $m.Id
 [D]::Glide(600,318,6);Start-Sleep 1;Shot 'm1-submenu';Keys '{ESC}{ESC}';Start-Sleep 1;$log.closed_by_escape=[D]::MenuOwner() -eq 0
 [D]::Right(45,70);Start-Sleep 3;Shot 'm2-icon';$log.icon_menu_is_luma=[D]::MenuOwner() -eq $m.Id;Keys '{ESC}';Start-Sleep 1
 [D]::Down(0x10);[D]::Right(560,300);[D]::Up(0x10);Start-Sleep 3;Shot 'm3-shift';$log.shift_opens_windows_menu=[D]::MenuOwner() -ne $m.Id;Keys '{ESC}{ESC}';Start-Sleep 1
 $f="$lab\sample";Remove-Item $f -Recurse -Force -ErrorAction SilentlyContinue;New-Item -ItemType Directory "$f\Folder" -Force | Out-Null;'a' | Set-Content "$f\alpha.txt";'b' | Set-Content "$f\beta.txt"
 $shell.Open($f);Start-Sleep 5
 Add-Type -AssemblyName UIAutomationClient,UIAutomationTypes
 function Spot($n){$c=[Windows.Automation.AndCondition]::new([Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::ControlTypeProperty,[Windows.Automation.ControlType]::ListItem),[Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::NameProperty,$n));$r=[Windows.Automation.AutomationElement]::RootElement.FindFirst('Descendants',$c);if($r){$q=$r.Current.BoundingRectangle;@([int]($q.X+40),[int]($q.Y+$q.Height/2))}}
 $n=if(Spot 'alpha.txt'){'alpha.txt'}else{'alpha'};$p=Spot $n;$log.file_found=[bool]$p
 if($p){
  [D]::Right($p[0],$p[1]);Start-Sleep 4;Shot 'm4-file';$log.file_menu_is_luma=[D]::MenuOwner() -eq $m.Id
  Keys 'm';Start-Sleep 2;Shot 'm4-rename';Keys 'gamma{ENTER}';Start-Sleep 2;$log.renamed=Test-Path "$f\gamma.txt";Keys '{ESC}';Start-Sleep 1
  $p=Spot 'Folder';[D]::Right($p[0],$p[1]);Start-Sleep 3;Keys 'c';Start-Sleep 1;$log.copied=[Windows.Forms.Clipboard]::ContainsFileDropList();Keys '{ESC}'
  [D]::Right(600,600);Start-Sleep 3;Shot 'm5-empty';$log.explorer_empty_menu_is_luma=[D]::MenuOwner() -eq $m.Id;Keys 'p';Start-Sleep 3;Shot 'm5-pasted';$log.files_after=(Get-ChildItem $f).Name -join ', '
 }
 $shell.Windows() | ForEach-Object {$_.Quit()};Start-Sleep 1
 Stop-Process -Name explorer -Force;Start-Sleep 8;if(!(Get-Process explorer -ErrorAction SilentlyContinue)){Start-Process explorer;Start-Sleep 5}
 $log.wallpaper_after_explorer_restart=!$w.HasExited;Start-Sleep 3;Shot 'd3-after-restart';[D]::Right(560,300);Start-Sleep 3;$log.menu_after_restart=[D]::MenuOwner() -eq $m.Id;Shot 'd3-menu';Keys '{ESC}'
 & "$lab\wallpaper\luma-wallpaper.exe" --exit;Start-Sleep 2;Shot 'd4-after-exit';$log.wallpaper_exited=$w.HasExited;$log.windows_setting_unchanged=(Get-ItemProperty 'HKCU:\Control Panel\Desktop').WallPaper -eq $before
 Start-Process "$lab\wallpaper\luma-wallpaper.exe" -ArgumentList "$lab\wallpaper\lake"
 if(!(Get-Process luma-shell -ErrorAction SilentlyContinue)){Start-Process "$lab\shell\luma-shell.exe" -ArgumentList '--dock'}
 $log.menu_still_running=!$m.HasExited
 & "$lab\menu\luma-menu.exe" --exit;Start-Sleep 1;$log.menu_exited=$m.HasExited;Start-Process "$lab\menu\luma-menu.exe"
}catch{$log.error="line $($_.InvocationInfo.ScriptLineNumber): $($_.Exception.Message)"}
finally{$log | ConvertTo-Json | Set-Content "$out\desktop.json" -Encoding utf8;'done' | Set-Content "$out\desktop.done"}
