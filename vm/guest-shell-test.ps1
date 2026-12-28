# Runs inside the lab guest, in the signed-in user's desktop session.
$ErrorActionPreference='Stop'
if($env:COMPUTERNAME -ne 'LUMA-XAML-LAB'){throw 'Guest only.'}
$root='C:\LumaLab'
$out="$root\results"
$exe="$root\shell\luma-shell.exe"
$log=[ordered]@{}
try{
 Add-Type -AssemblyName System.Drawing,System.Windows.Forms
 Add-Type @"
using System;using System.Runtime.InteropServices;
public static class U{
 public struct R{public int L,T,Rt,B;}
 [DllImport("user32.dll",CharSet=CharSet.Unicode)] public static extern IntPtr FindWindow(string c,string t);
 [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h,out R r);
 [DllImport("user32.dll")] public static extern bool SystemParametersInfo(int a,int b,out R r,int c);
 [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h,int n);
 [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
 [DllImport("user32.dll")] static extern bool SetCursorPos(int x,int y);
 [DllImport("user32.dll")] static extern void mouse_event(uint f,int x,int y,int d,IntPtr e);
 public static void Click(int x,int y){SetCursorPos(x,y);System.Threading.Thread.Sleep(200);mouse_event(2,0,0,0,IntPtr.Zero);System.Threading.Thread.Sleep(60);mouse_event(4,0,0,0,IntPtr.Zero);System.Threading.Thread.Sleep(900);}
 [DllImport("user32.dll")] static extern void keybd_event(byte k,byte s,uint f,IntPtr e);
 public static void Chord(params byte[] k){foreach(var c in k)keybd_event(c,0,(c==0x5B||c==0x27)?1u:0u,IntPtr.Zero);System.Threading.Thread.Sleep(80);for(int i=k.Length;i-->0;)keybd_event(k[i],0,(k[i]==0x5B||k[i]==0x27)?3u:2u,IntPtr.Zero);}
 [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr h);
 public static void Move(int x,int y){SetCursorPos(x,y);mouse_event(1,1,0,0,IntPtr.Zero);System.Threading.Thread.Sleep(50);mouse_event(1,-1,0,0,IntPtr.Zero);}
 public static bool Seen(string c){return IsWindowVisible(FindWindow(c,null));}
 public static bool Tray(){return IsWindowVisible(FindWindow("Shell_TrayWnd",null));}
 public static string Work(){R r;SystemParametersInfo(48,0,out r,0);return r.L+","+r.T+","+r.Rt+","+r.B;}
 public static string Rect(string c){R r;var h=FindWindow(c,null);if(h==IntPtr.Zero)return "none";GetWindowRect(h,out r);return r.L+","+r.T+","+r.Rt+","+r.B;}
}
"@
 [void][U]::SetProcessDPIAware()
 function Shot($name){
  $b=[Windows.Forms.SystemInformation]::VirtualScreen
  $i=[Drawing.Bitmap]::new($b.Width,$b.Height);$g=[Drawing.Graphics]::FromImage($i)
  $g.CopyFromScreen($b.Location,[Drawing.Point]::Empty,$b.Size);$i.Save("$out\$name.png");$g.Dispose();$i.Dispose()
 }
 $log.work_before=[U]::Work()
 Shot '0-before'
 $p=Start-Process $exe -ArgumentList "--dock","--log","$out\shell.log" -PassThru
 Start-Sleep 4
 $log.running=!$p.HasExited
 $log.bar=[U]::Rect('LumaTopBar')
 $log.dock=[U]::Rect('LumaDock')
 $log.windows_taskbar_visible=[U]::Tray()
 $log.work_with_bar=[U]::Work()
 Shot '1-bar'
 $n=Start-Process notepad -PassThru -WindowStyle Maximized
 Start-Sleep 4
 Shot '2-maximized'
 # Real mouse clicks, as a person would use it.
 $bar=$log.bar.Split(',');$px=764;$py=18 # The one button that opens the panel.
 function Open-Flyout{[U]::Click($px,$py);$script:f=[U]::Rect('LumaFlyout');if($f -eq 'none'){throw 'Clicking quick settings opened nothing'};$script:f=$f.Split(',')}
 $log.dock_hidden_with_window=![U]::Seen('LumaDock')
 [U]::Move(512,767);Start-Sleep 1;$log.dock_back_at_edge=[U]::Seen('LumaDock');Shot '2-dock-back'
 [U]::Move(512,300);Start-Sleep 2;$log.dock_hidden_again=![U]::Seen('LumaDock')
 Open-Flyout;$log.flyout_overview=$f -join ',';Shot '3-overview'
 [Windows.Forms.SendKeys]::SendWait('{ESC}');Start-Sleep -Milliseconds 500
 $log.closed_by_escape=[U]::Rect('LumaFlyout') -eq 'none'
 if(!$log.closed_by_escape){[U]::Click($px,$py)}
 Open-Flyout;[U]::Click([int]$f[0]+100,[int]$f[1]+224);$log.flyout_lights=[U]::Rect('LumaFlyout');Shot '3-lights'
 [U]::Click([int]$f[0]-120,[int]$f[1]+350)
 $log.closed_by_click_away=[U]::Rect('LumaFlyout') -eq 'none'
 if(!$log.closed_by_click_away){[U]::Click($px,$py)}
 Open-Flyout;[U]::Click([int]$f[0]+114,[int]$f[1]+416);$log.flyout_restart_asks=[U]::Rect('LumaFlyout');Shot '3-restart-asks' # One click only asks.
 [U]::Click($px,$py);$log.closed_by_button=[U]::Rect('LumaFlyout') -eq 'none'
 # Workspaces: two more, then back to the first by clicking its dot.
 function Desk{$k='HKCU:\Software\Microsoft\Windows\CurrentVersion\Explorer\VirtualDesktops';if(!(Get-ItemProperty $k).CurrentVirtualDesktop){return '1 of 1'};$i=[BitConverter]::ToString((Get-ItemProperty $k).CurrentVirtualDesktop);$a=[BitConverter]::ToString((Get-ItemProperty $k).VirtualDesktopIDs);"$([int]($a.IndexOf($i)/48)+1) of $(($a.Length+1)/48)"}
 $log.workspace_before=Desk
 [U]::Click(531,18);Start-Sleep 2;[U]::Chord(0x11,0x5B,0x44);Start-Sleep 2
 $log.workspace_new=Desk;Shot '3-workspaces'
 [U]::Click(466,18);Start-Sleep 1;$log.workspace_after_click=Desk;Shot '3-workspaces-first'
 [U]::Chord(0x11,0x5B,0x27);Start-Sleep 1;[U]::Chord(0x11,0x5B,0x27);Start-Sleep 1
 [U]::Chord(0x11,0x5B,0x73);Start-Sleep 1;[U]::Chord(0x11,0x5B,0x73);Start-Sleep 1;$log.workspace_end=Desk
 # Own notifications, calendar and downloads. A toast sent here, as any program would.
 [void][Windows.UI.Notifications.ToastNotificationManager,Windows.UI.Notifications,ContentType=WindowsRuntime]
 $x=[Windows.UI.Notifications.ToastNotificationManager]::GetTemplateContent(1);$t=$x.GetElementsByTagName('text');[void]$t.Item(0).AppendChild($x.CreateTextNode('Sample title'));if($t.Count -gt 1){[void]$t.Item(1).AppendChild($x.CreateTextNode('Sample text'))}
 try{[Windows.UI.Notifications.ToastNotificationManager]::CreateToastNotifier('{1AC14E77-02E7-4E5D-B744-2EB1AE5198B7}\WindowsPowerShell\v1.0\powershell.exe').Show([Windows.UI.Notifications.ToastNotification]::new($x))}catch{$log.toast_error=$_.Exception.Message}
 Start-Sleep 11;Shot '3-bell'
 function Panel($x,$name){[U]::Click($x,18);$log[$name]=[U]::Rect('LumaFlyout');Shot "3-$name"}
 Panel 862 'notifications';Panel 832 'downloads_empty'
 $dl=(New-Object -ComObject Shell.Application).NameSpace('shell:Downloads').Self.Path
 'x' * 5000 | Set-Content "$dl\sample.txt";'x' * 90000 | Set-Content "$dl\setup.exe.crdownload";Start-Sleep 1;Shot '3-downloads'
 Remove-Item "$dl\sample.txt","$dl\setup.exe.crdownload"
 Panel 950 'calendar'
 $f=[U]::Rect('LumaFlyout').Split(',');[U]::Click([int]$f[0]+100,[int]$f[3]-38)
 [Windows.Forms.SendKeys]::SendWait((Get-Date).AddMinutes(1).ToString('HH:mm')+' Dinner{ENTER}');Start-Sleep 1;Shot '3-calendar-entry'
 for($i=0;$i -lt 35 -and [U]::Rect('LumaPopup') -eq 'none';$i++){Start-Sleep 2};$log.reminder=[U]::Rect('LumaPopup');Shot '3-reminder'
 Panel 113 'plugin'
 [U]::Click(113,18);$log.plugin_closed=[U]::Rect('LumaFlyout') -eq 'none'
 # Start: the bar's button, then the Windows key.
 [U]::Click(27,18);Start-Sleep 2;$log.start_by_button=[U]::Rect('LumaSearch');Shot '3-start'
 [Windows.Forms.SendKeys]::SendWait('note');Start-Sleep 1;Shot '3-start-search'
 [U]::Chord(0x5B);Start-Sleep 1;$log.start_closed_by_key=[U]::Rect('LumaSearch') -eq 'none'
 [U]::Chord(0x5B);Start-Sleep 2;$log.start_by_key=[U]::Rect('LumaSearch');Shot '3-start-key'
 [Windows.Forms.SendKeys]::SendWait('{ESC}');Start-Sleep 1
 [U]::Chord(0x5B,0x4E);Start-Sleep 1;$log.win_n=[U]::Rect('LumaFlyout');Shot '3-win-n';[U]::Chord(0x5B,0x4E);Start-Sleep 1
 [U]::Chord(0x5B,0x53);Start-Sleep 1;$log.win_s=[U]::Rect('LumaSearch');[Windows.Forms.SendKeys]::SendWait('{ESC}');Start-Sleep 1
 [U]::Chord(0x5B,0x45);Start-Sleep 3;$log.win_e_still_windows=[bool]((New-Object -ComObject Shell.Application).Windows().Count);Shot '3-win-e'
 (New-Object -ComObject Shell.Application).Windows() | ForEach-Object {$_.Quit()};Start-Sleep 1
 # Search: shortcut, typing, and starting an app with Enter.
 [Windows.Forms.SendKeys]::SendWait('% ');Start-Sleep 1
 $log.search_by_shortcut=[U]::Rect('LumaSearch')
 if($log.search_by_shortcut -eq 'none'){[U]::Click(66,18)}
 [Windows.Forms.SendKeys]::SendWait('se');Start-Sleep 2;Shot '3-search'
 [Windows.Forms.SendKeys]::SendWait('{BACKSPACE}{BACKSPACE}calc');Start-Sleep 1;Shot '3-search-app'
 [Windows.Forms.SendKeys]::SendWait('{ENTER}');Start-Sleep 4
 $log.search_started_app=[bool](Get-Process Calculator*,win32calc -ErrorAction SilentlyContinue);$log.search_closed=[U]::Rect('LumaSearch') -eq 'none'
 Shot '3-active-border'
 Get-Process Calculator* -ErrorAction SilentlyContinue | Where-Object StartTime -ge $n.StartTime | Stop-Process -Force
 Get-Process notepad -ErrorAction SilentlyContinue | Where-Object StartTime -ge $n.StartTime | Stop-Process -Force
 $p.Refresh();$c=$p.TotalProcessorTime.TotalMilliseconds
 Start-Sleep 15
 $p.Refresh()
 $log.idle_cpu_ms_in_15s=$p.TotalProcessorTime.TotalMilliseconds-$c
 $log.private_mb=[int]($p.PrivateMemorySize64/1MB)
 # The lab guest is disposable: restart Explorer and check the bar reserves its space again.
 Stop-Process -Name explorer -Force
 Start-Sleep 12
 if(!(Get-Process explorer -ErrorAction SilentlyContinue)){Start-Process explorer;Start-Sleep 8}
 $log.survived_explorer_restart=!$p.HasExited
 $log.windows_taskbar_visible_after_restart=[U]::Tray()
 $log.work_after_restart=[U]::Work()
 Shot '4-after-explorer-restart'
 Start-Process $exe -ArgumentList '--exit' -Wait
 Start-Sleep 2
 $log.exited=$p.HasExited
 $log.windows_taskbar_back_after_exit=[U]::Tray()
 $log.work_after_exit=[U]::Work()
 # Leave it running so it can be tried by hand.
 Start-Process $exe -ArgumentList "--dock"
 Start-Sleep 3
 $log.left_running=[bool](Get-Process luma-shell -ErrorAction SilentlyContinue)
 Get-Process notepad -ErrorAction SilentlyContinue | Out-Null;Shot '5-left-running'
}catch{$log.error="line $($_.InvocationInfo.ScriptLineNumber): $($_.Exception.Message)";Start-Process $exe -ArgumentList '--exit' -Wait;Start-Sleep 2} # Also lets go of the log file.
finally{
 $log | ConvertTo-Json | Set-Content "$out\result.json" -Encoding utf8
 'done' | Set-Content "$out\done.txt"
}
