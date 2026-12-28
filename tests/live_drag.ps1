# Drags icons on the taskbar, the top bar and in the tray panel, and opens the taskbar's menu. Puts everything back.
# For a 100 % scaled primary monitor at least 2560 wide. About 25 s, moves the mouse.
Add-Type -AssemblyName System.Drawing
Add-Type @"
using System;using System.Text;using System.Runtime.InteropServices;using System.Threading;
public static class G{
 [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();[DllImport("user32.dll")] public static extern bool SetCursorPos(int x,int y);[DllImport("user32.dll")] public static extern int GetSystemMetrics(int i);
 [DllImport("user32.dll")] static extern void mouse_event(uint f,int x,int y,int d,IntPtr e);[DllImport("user32.dll")] static extern void keybd_event(byte v,byte s,uint f,IntPtr e);
 [DllImport("user32.dll",CharSet=CharSet.Unicode)] static extern IntPtr FindWindow(string c,string t);[DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr h);[DllImport("user32.dll")] static extern bool GetWindowRect(IntPtr h,out R r);[DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h,out uint p);[DllImport("user32.dll")] static extern bool GetCursorPos(out P p);
 struct R{public int l,t,r,b;} public struct P{public int x,y;} public static P At(){P p;GetCursorPos(out p);return p;}
 public static int[] Rect(string c){var h=FindWindow(c,null);R r;if(h==IntPtr.Zero||!IsWindowVisible(h)||!GetWindowRect(h,out r))return null;return new[]{r.l,r.t,r.r,r.b};}
 public static string Menu(){var h=FindWindow("#32768",null);uint p=0;if(h==IntPtr.Zero||!IsWindowVisible(h))return "none";GetWindowThreadProcessId(h,out p);return System.Diagnostics.Process.GetProcessById((int)p).ProcessName;}
 public static void Move(int x,int y){var p=At();for(int i=1;i<=14;i++){SetCursorPos(p.x+(x-p.x)*i/14,p.y+(y-p.y)*i/14);Thread.Sleep(12);}Thread.Sleep(120);}
 public static void Click(bool right){mouse_event(right?8u:2u,0,0,0,IntPtr.Zero);Thread.Sleep(50);mouse_event(right?16u:4u,0,0,0,IntPtr.Zero);}
 public static void Drag(int x,int y,int u,int v){Move(x,y);mouse_event(2,0,0,0,IntPtr.Zero);Thread.Sleep(80);Move(u,v);Thread.Sleep(150);mouse_event(4,0,0,0,IntPtr.Zero);Thread.Sleep(300);}
 public static void Esc(){keybd_event(27,0,0,IntPtr.Zero);keybd_event(27,0,2,IntPtr.Zero);}
}
"@
[void][G]::SetProcessDPIAware();$old=[G]::At();$bad=0;$w=[G]::GetSystemMetrics(0);$h=[G]::GetSystemMetrics(1)
$at="$env:LOCALAPPDATA\Luma"
function File($n){if(Test-Path "$at\$n.txt"){(Get-Content "$at\$n.txt" -Encoding UTF8) -join '|'}else{''}}
function Is($n,$ok,$more=''){if(!$ok){$script:bad++};"$(if($ok){'ok  '}else{'FAIL'}) $n $more"}
function Shot($n,$r){$b=New-Object Drawing.Bitmap ($r[2]-$r[0]),($r[3]-$r[1]);$g=[Drawing.Graphics]::FromImage($b);$g.CopyFromScreen($r[0],$r[1],0,0,$b.Size);$b.Save("$PWD\local\$n.png");$b.Dispose()}
# Taskbar
[G]::Move([int]($w/2),$h-1);Start-Sleep -Milliseconds 700;$d=[G]::Rect('LumaDock');Is 'taskbar comes up at the edge' ($d -ne $null -and $d[1] -lt $h-40) "$d"
$n=[math]::Round(($d[2]-$d[0]-24)/54)-1;$y=[int](($d[1]+$d[3])/2);function Icon($i){[int]($d[0]+6+54+11+54*$i+27)}
Shot 'dock' @(($d[0]-60),($h-140),($d[2]+60),$h)
$a=File 'dock';[G]::Drag((Icon 0),$y,(Icon 2),$y);$b=File 'dock';Is 'taskbar icon moves by dragging' ($a -ne $b -and $b) "$n icons"
[G]::Drag((Icon 2),$y,(Icon 0),$y);$c=File 'dock';Is 'and back' ($c -ne $b)
[G]::Move((Icon 0),$y);[G]::Click($true);Start-Sleep -Milliseconds 700;Is 'taskbar menu is Luma''s' ([G]::Menu() -eq 'luma-shell') ([G]::Menu());Shot 'dockmenu' @(((Icon 0)-250),($h-520),((Icon 0)+350),$h);[G]::Esc();Start-Sleep -Milliseconds 400
# Top bar: Steam before the tray button and back
$x0=[int](($w-[math]::Min($w,2560))/2)+8+84+4+17;function Slot($i){$x0+34*$i}
$s=File 'shelf';Is 'no icon twice' (@($s -split '\|'|group|?{$_.Count -gt 1}).Count -eq 0) $s
[G]::Drag((Slot 1),18,((Slot 0)-12),18);$t=File 'shelf';Is 'Steam icon moves on the bar' ($t -ne $s) $t
[G]::Drag((Slot 0),18,((Slot 1)+12),18);Is 'and back' ((File 'shelf') -eq $s)
# Tray panel: an icon out to the bar and back in
$k=[array]::IndexOf(($s -split '\|'),'tray');if($k -lt 0){$k=0};$tray=$k
[G]::Move((Slot $tray),18);[G]::Click($false);Start-Sleep -Milliseconds 700;$f=[G]::Rect('LumaFlyout');Is 'tray panel opens' ($f -ne $null) "$f"
if($f){Shot 'tray' $f;$ix=$f[0]+14+80;$iy=$f[1]+48+28
 [G]::Drag($ix,$iy,(Slot 3),18);$u=File 'shelf';Is 'tray icon moves onto the bar' ($u -ne $s) $u;Shot 'bar' @(($x0-140),0,($x0+400),400)
 $k=[array]::IndexOf(($u -split '\|'),(($u -split '\|')|?{($s -split '\|') -notcontains $_}|select -First 1))
 if($k -ge 0){[G]::Drag((Slot $k),18,$ix,$iy);Is 'and back into the panel' ((File 'shelf') -eq $s) (File 'shelf')}
 [G]::Esc()}
if([G]::Rect('LumaFlyout')){[G]::Move((Slot $tray),18);[G]::Click($false)}
[void][G]::SetCursorPos($old.x,$old.y);"$bad failed"
