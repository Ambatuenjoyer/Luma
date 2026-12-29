# New > Text Document in Luma's right-click menu makes the file, in a folder window and on the desktop.
# Moves the mouse and writes to the desktop: made for the throwaway Windows machine of .github/workflows/build.yml.
$ErrorActionPreference='Stop'
if(!$env:CI){throw 'This clicks and types on the desktop. Only for the build machine.'}
$repo=Split-Path $PSScriptRoot;$t="$env:TEMP\luma-new-test";$log="$env:TEMP\luma-new-test.log"
if(Test-Path $t){Remove-Item $t -Recurse}
New-Item -ItemType Directory $t|Out-Null
$t=(Get-Item $t).FullName
Add-Type -AssemblyName System.Windows.Forms,System.Drawing,UIAutomationClient,UIAutomationTypes
Add-Type @'
using System;using System.Runtime.InteropServices;
public static class Win {
 [DllImport("user32.dll",CharSet=CharSet.Unicode)] public static extern IntPtr FindWindowW(string c,string t);
 [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
 [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
 [DllImport("user32.dll")] public static extern bool SetCursorPos(int x,int y);
 [DllImport("user32.dll")] public static extern void mouse_event(uint f,int x,int y,uint d,UIntPtr e);
}
'@
[void][Win]::SetProcessDPIAware()
function Picture($name){New-Item -ItemType Directory "$repo\local\pictures" -Force|Out-Null;$s=[Windows.Forms.SystemInformation]::VirtualScreen;$b=New-Object Drawing.Bitmap $s.Width,$s.Height;$g=[Drawing.Graphics]::FromImage($b);$g.CopyFromScreen($s.X,$s.Y,0,0,$b.Size);$b.Save("$repo\local\pictures\$name.png");$g.Dispose();$b.Dispose()}
function Dialog{ # the words of a message box, if one is open
 $c=[Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::ClassNameProperty,'#32770')
 foreach($d in [Windows.Automation.AutomationElement]::RootElement.FindAll('Children',$c)){$d.Current.Name;foreach($e in $d.FindAll('Descendants',[Windows.Automation.Condition]::TrueCondition)){$e.Current.Name}}
}
function Menu{$h=[Win]::FindWindowW('#32768',[NullString]::Value);$h -ne [IntPtr]::Zero -and [Win]::IsWindowVisible($h)}
function New-Text($what,$folder,$x,$y){
 $before=@(Get-ChildItem $folder -Filter *.txt|ForEach-Object Name)
 [void][Win]::SetCursorPos($x,$y);Start-Sleep -Milliseconds 300
 [Win]::mouse_event(8,0,0,0,[UIntPtr]::Zero);Start-Sleep -Milliseconds 50;[Win]::mouse_event(16,0,0,0,[UIntPtr]::Zero)
 for($i=0;$i -lt 60 -and !(Menu);$i++){Start-Sleep -Milliseconds 100}
 if(!(Menu)){Picture "$what-no-menu";Get-Content $log|Out-Host;throw "FAILED $what`: no menu"}
 Start-Sleep -Milliseconds 700;[Windows.Forms.SendKeys]::SendWait('w');Start-Sleep 2;Picture "$what-menu"
 [Windows.Forms.SendKeys]::SendWait('t')
 for($i=0;$i -lt 50;$i++){
  $made=@(Get-ChildItem $folder -Filter *.txt|Where-Object{$_.Name -notin $before})
  if($made){"ok    $what`: $($made[0].Name)";return}
  Start-Sleep -Milliseconds 200
 }
 Picture "$what-failed";Get-Content $log|Out-Host
 throw "FAILED $what`: no file. On screen: $(@(Dialog) -join ' | ')"
}
$luma=Start-Process "$repo\local\menu\luma-menu.exe" "--log `"$log`"" -PassThru
try{
 Start-Sleep 2
 $shell=New-Object -ComObject Shell.Application;$shell.MinimizeAll();Start-Sleep 1
 $shell.Open($t);$w=$null
 for($i=0;$i -lt 100 -and !$w;$i++){Start-Sleep -Milliseconds 200;$w=$shell.Windows()|Where-Object{$_.Document.Folder.Self.Path -eq $t}|Select-Object -First 1}
 if(!$w){throw 'FAILED no folder window'}
 $w.Left=60;$w.Top=40;$w.Width=850;$w.Height=600;Start-Sleep 2
 New-Text 'folder' $t 600 480
 $w.Quit();Start-Sleep 1
 $area=[Windows.Forms.Screen]::PrimaryScreen.WorkingArea
 New-Text 'desktop' ([Environment]::GetFolderPath('Desktop')) ([int]($area.Width*.6)) ([int]($area.Height*.6))
}finally{
 if(!$luma.HasExited){Stop-Process $luma -Force}
}
