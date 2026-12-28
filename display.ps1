$ErrorActionPreference='Stop'
Add-Type -AssemblyName System.Drawing
Add-Type -AssemblyName System.Windows.Forms
Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class Probe {
 [DllImport("user32.dll",CharSet=CharSet.Unicode)] static extern bool EnumDisplaySettings(string n,int index,IntPtr mode);
 [DllImport("user32.dll",CharSet=CharSet.Unicode)] static extern IntPtr FindWindow(string cls,string title);
 [DllImport("user32.dll")] static extern bool GetWindowRect(IntPtr h,out RECT r);
 [DllImport("user32.dll")] static extern IntPtr SetThreadDpiAwarenessContext(IntPtr c);
 [DllImport("user32.dll")] static extern uint GetDpiForWindow(IntPtr h);
 [DllImport("dwmapi.dll")] static extern int DwmGetCompositionTimingInfo(IntPtr h,IntPtr data);
 public struct RECT {public int left,top,right,bottom;}
 public static void Dpi(){SetThreadDpiAwarenessContext(new IntPtr(-4));}
 public static int Hz(string device){
 var p=Marshal.AllocHGlobal(220);
 try {Marshal.Copy(new byte[220],0,p,220);Marshal.WriteInt16(p,68,220);
 return EnumDisplaySettings(device,-1,p)?Marshal.ReadInt32(p,184):0;}finally{Marshal.FreeHGlobal(p);}
 }
 public static RECT Tray(){RECT r;if(!GetWindowRect(FindWindow("Shell_TrayWnd",null),out r))throw new Exception();return r;}
 public static uint Scale(){return GetDpiForWindow(FindWindow("Shell_TrayWnd",null));}
}
"@
[Probe]::Dpi()
$displays=foreach($s in [Windows.Forms.Screen]::AllScreens){
 [pscustomobject]@{Screen=$s.DeviceName;Bounds=$s.Bounds.ToString();Hz=[Probe]::Hz($s.DeviceName);Primary=$s.Primary}
}
$r=[Probe]::Tray()
$info=[ordered]@{Screens=$displays;Tray=$r;TrayDpi=[Probe]::Scale();ExplorerModules=@((Get-Process explorer).Modules | Where-Object ModuleName -match 'StartAllBack|Windhawk|Patcher|DisplayFusion|Taskbar.View' | Select-Object ModuleName,@{n='Version';e={$_.FileVersionInfo.FileVersion}})}
$info | ConvertTo-Json -Depth 4 | Tee-Object -FilePath local/display.json
if($r.top -ge 0 -and $r.bottom -le 1440 -and ($r.bottom-$r.top) -in 15..120){
 $w=[math]::Min(800,$r.right-$r.left)
 $b=[Drawing.Bitmap]::new($w,$r.bottom-$r.top)
 $g=[Drawing.Graphics]::FromImage($b)
 $g.CopyFromScreen([int](($r.left+$r.right-$w)/2),$r.top,0,0,$b.Size)
 $b.Save("$PWD\local\tray.png")
 $g.Dispose();$b.Dispose()
}
