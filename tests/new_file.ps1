# Every file type under New in Luma's right-click menu makes its file in a folder window, and a text document on the desktop too.
# Moves the mouse and writes to the desktop: made for the throwaway Windows machine of .github/workflows/build.yml.
$ErrorActionPreference='Stop'
if(!$env:CI){throw 'This clicks and types on the desktop. Only for the build machine.'}
$repo=Split-Path $PSScriptRoot;$t="$env:TEMP\luma-new-test";$log="$env:TEMP\luma-new-test.log"
if(Test-Path $t){Remove-Item $t -Recurse}
New-Item -ItemType Directory $t|Out-Null
$t=(Get-Item $t).FullName
Add-Type -AssemblyName System.Windows.Forms,UIAutomationClient,UIAutomationTypes
Add-Type @'
using System;using System.Collections.Generic;using System.Runtime.InteropServices;using System.Text;
public static class Win {
 [DllImport("user32.dll",CharSet=CharSet.Unicode)] static extern IntPtr FindWindowW(string c,string t);
 [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr h);
 [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
 [DllImport("user32.dll")] public static extern bool SetCursorPos(int x,int y);
 [DllImport("user32.dll")] public static extern void mouse_event(uint f,int x,int y,uint d,UIntPtr e);
 [DllImport("user32.dll")] static extern IntPtr SendMessageW(IntPtr h,uint m,IntPtr w,IntPtr l);
 [DllImport("user32.dll")] static extern int GetMenuItemCount(IntPtr m);
 [DllImport("user32.dll")] static extern IntPtr GetSubMenu(IntPtr m,int i);
 [DllImport("user32.dll",CharSet=CharSet.Unicode)] static extern int GetMenuStringW(IntPtr m,uint i,StringBuilder s,int n,uint f);
 [StructLayout(LayoutKind.Sequential)] struct P { public int X,Y; }
 [DllImport("user32.dll")] static extern IntPtr WindowFromPoint(P p);
 [DllImport("user32.dll")] static extern IntPtr GetAncestor(IntPtr h,uint f);
 [DllImport("user32.dll",CharSet=CharSet.Unicode)] static extern int GetClassNameW(IntPtr h,StringBuilder s,int n);
 public static string At(int x,int y){var p=new P();p.X=x;p.Y=y;var s=new StringBuilder(64);GetClassNameW(GetAncestor(WindowFromPoint(p),2),s,64);return s.ToString();} // the class of the window there
 static string Text(IntPtr m,int i){var s=new StringBuilder(256);GetMenuStringW(m,(uint)i,s,256,0x400);return s.ToString().Replace("&","");}
 static IntPtr Top(){var h=FindWindowW("#32768",null);return h!=IntPtr.Zero&&IsWindowVisible(h)?h:IntPtr.Zero;}
 public static bool Open(){return Top()!=IntPtr.Zero;}
 public static IntPtr Menu(){var h=Top();return h==IntPtr.Zero?h:SendMessageW(h,0x1E1,IntPtr.Zero,IntPtr.Zero);} // MN_GETHMENU
 public static string[] Offers(IntPtr menu){ // what New offers, without the lines between; filled once it has been opened
  var o=new List<string>();
  for(int i=0;i<GetMenuItemCount(menu);i++)if(Text(menu,i)=="New"){var s=GetSubMenu(menu,i);for(int k=0;k<GetMenuItemCount(s);k++){var n=Text(s,k);if(n!="")o.Add(n);}}
  return o.ToArray();
 }
}
'@
[void][Win]::SetProcessDPIAware()
function Keys($k){[Windows.Forms.SendKeys]::SendWait($k)}
function Dialog{ # the words of a message box, if one is open
 $c=[Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::ClassNameProperty,'#32770')
 foreach($d in [Windows.Automation.AutomationElement]::RootElement.FindAll('Children',$c)){$d.Current.Name;foreach($e in $d.FindAll('Descendants',[Windows.Automation.Condition]::TrueCondition)){$e.Current.Name}}
}
function Open-New($x,$y){ # opens New and returns what it offers
 for($i=0;$i -lt 20 -and [Win]::Open();$i++){Keys '{ESC}';Start-Sleep -Milliseconds 150}
 [void][Win]::SetCursorPos($x,$y);Start-Sleep -Milliseconds 200
 [Win]::mouse_event(8,0,0,0,[UIntPtr]::Zero);Start-Sleep -Milliseconds 50;[Win]::mouse_event(16,0,0,0,[UIntPtr]::Zero)
 for($i=0;$i -lt 80 -and ![Win]::Open();$i++){Start-Sleep -Milliseconds 100}
 if(![Win]::Open()){throw 'FAILED no menu'}
 Start-Sleep -Milliseconds 400;$menu=[Win]::Menu();Keys 'w'
 for($i=0;$i -lt 30;$i++){Start-Sleep -Milliseconds 100;$n=[Win]::Offers($menu);if($n.Count -gt 2){break}}
 Start-Sleep -Milliseconds 300;$n
}
$script:bad=0
function Make($where,$folder,$x,$y,$type){
 $before=@(Get-ChildItem $folder -Force|ForEach-Object Name)
 $at=[Array]::IndexOf(@(Open-New $x $y),$type);if($at -lt 0){throw "FAILED $where`: $type is not offered"}
 if($at){Keys "{DOWN $at}"};Keys '{ENTER}'
 for($i=0;$i -lt 40;$i++){
  Start-Sleep -Milliseconds 150
  $made=@(Get-ChildItem $folder -Force|Where-Object{$_.Name -notin $before})
  if($made){"ok    $where, $type`: $($made[0].Name)";return}
 }
 $script:bad++;"FAILED $where, $type`: no file. On screen: $(@(Dialog) -join ' | ')";Keys '{ESC}'
}
$luma=Start-Process "$repo\local\menu\luma-menu.exe" "--log `"$log`"" -PassThru
try{
 Start-Sleep 1
 $shell=New-Object -ComObject Shell.Application;$shell.MinimizeAll();Start-Sleep 1
 $shell.Open($t);$w=$null
 for($i=0;$i -lt 100 -and !$w;$i++){Start-Sleep -Milliseconds 200;$w=$shell.Windows()|Where-Object{$_.Document.Folder.Self.Path -eq $t}|Select-Object -First 1}
 if(!$w){throw 'FAILED no folder window'}
 $w.Left=60;$w.Top=40;$w.Width=850;$w.Height=600;Start-Sleep 1
 $all=@(Open-New 600 520);"New offers: $($all -join ', ')"
 $types=@($all|Where-Object{$_ -notin 'Folder','Shortcut'})
 if($types.Count -lt 2){throw 'FAILED fewer than two file types to try'}
 foreach($type in $types){Make 'folder' $t 600 520 $type}
 $w.Quit();$shell.MinimizeAll();Start-Sleep 1
 $area=[Windows.Forms.Screen]::PrimaryScreen.WorkingArea;$spot=$null;$seen=@()
 foreach($fy in .6,.8,.4,.2){foreach($fx in .6,.8,.4,.95){if(!$spot){$x=[int]($area.Width*$fx);$y=[int]($area.Height*$fy);$c=[Win]::At($x,$y);$seen+=$c;if($c -in 'Progman','WorkerW'){$spot=$x,$y}}}}
 if(!$spot){throw "FAILED the desktop is covered by: $(($seen|Select-Object -Unique) -join ', ')"}
 "desktop at $spot, on the way there: $(($seen|Select-Object -Unique) -join ', ')"
 Make 'desktop' ([Environment]::GetFolderPath('Desktop')) $spot[0] $spot[1] 'Text Document'
 if($luma.HasExited){throw 'FAILED the menu program ended'}
 if($bad){throw "FAILED $bad"}
}catch{Get-Content $log|Select-Object -Last 60|Out-Host;throw}
finally{if(!$luma.HasExited){Stop-Process $luma -Force}}
