# Presses the Windows key on the running desktop and reports which window answers. Takes about 15 s and takes the focus.
Add-Type -AssemblyName System.Windows.Forms,System.Drawing
Add-Type @"
using System;using System.Text;using System.Runtime.InteropServices;
public static class K{[DllImport("user32.dll")] public static extern void keybd_event(byte v,byte s,uint f,IntPtr e);[DllImport("user32.dll")] static extern IntPtr WindowFromPoint(System.Drawing.Point p);[DllImport("user32.dll",CharSet=CharSet.Unicode)] static extern int GetClassName(IntPtr h,StringBuilder s,int n);[DllImport("user32.dll")] static extern IntPtr GetForegroundWindow();[DllImport("user32.dll",CharSet=CharSet.Unicode)] static extern IntPtr FindWindowEx(IntPtr p,IntPtr a,string c,string t);public static int Count(string c){int n=0;for(var h=FindWindowEx(IntPtr.Zero,IntPtr.Zero,c,null);h!=IntPtr.Zero;h=FindWindowEx(IntPtr.Zero,h,c,null))n++;return n;}[DllImport("user32.dll")] static extern IntPtr GetAncestor(IntPtr h,uint f);[DllImport("user32.dll")] public static extern bool SetProcessDPIAware();[DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h,out int p);
static string N(IntPtr h){var s=new StringBuilder(64);GetClassName(h,s,64);return s.ToString().Split('.')[0];}
public static string At(int x,int y){return N(GetAncestor(WindowFromPoint(new System.Drawing.Point(x,y)),2));}
public static string Front(){int p;var h=GetForegroundWindow();GetWindowThreadProcessId(h,out p);try{return N(h)+"/"+System.Diagnostics.Process.GetProcessById(p).ProcessName;}catch{return N(h);}}}
"@ -ReferencedAssemblies System.Drawing
[void][K]::SetProcessDPIAware()
$screen=[Windows.Forms.Screen]::PrimaryScreen.Bounds; $mid=[int]($screen.Width/2)
$bad=0
function Tap([byte[]]$k){foreach($x in $k){[K]::keybd_event($x,0,0,[IntPtr]::Zero)};[array]::Reverse($k);foreach($x in $k){[K]::keybd_event($x,0,2,[IntPtr]::Zero)}}
function Pump($ms){$e=(Get-Date).AddMilliseconds($ms);while((Get-Date) -lt $e){[Windows.Forms.Application]::DoEvents();Start-Sleep -Milliseconds 15}}
function Is($name,$got,$want){$ok=$got -like $want;if(!$ok){$script:bad++};"$(if($ok){'ok  '}else{'FAIL'}) $name ($got)"}
if([K]::Front() -like 'LumaSearch*'){Tap @(0x5B);Pump 600}
Tap @(0x5B);Pump 900;Is 'Windows key opens Luma Start' ([K]::Front()) 'LumaSearch*'
Is 'with the taskbar' ([K]::At($mid,$screen.Height-40)) 'LumaDock'
Pump 3000;Is 'which stays while Start is open' ([K]::At($mid,$screen.Height-40)) 'LumaDock'
Tap @(0x5B);Pump 700;Is 'and closes it completely' ([K]::Count('LumaSearch')) '0'
1..7|%{Tap @(0x5B);Pump 130};Pump 900;Is 'seven quick presses never show Windows Start' ([K]::Front() -notlike '*Host') 'True'
Is 'and leave at most one Start open' ([K]::Count('LumaSearch') -le 1) 'True'
if([K]::Front() -like 'LumaSearch*'){Tap @(0x5B);Pump 700}
Tap @(0x11,0x1B);Pump 1600;Is 'Windows Start is replaced' ([K]::Front()) 'LumaSearch*'
if([K]::Front() -like 'LumaSearch*'){Tap @(0x5B)}else{Tap @(0x1B)};Pump 900
$f=New-Object Windows.Forms.Form;$f.FormBorderStyle='None';$f.StartPosition='Manual';$f.Bounds=$screen;$f.BackColor='DarkSlateGray';$f.Show();Tap @(0x12);$f.Activate();Pump 1800
Is 'test window has the focus' ([K]::Front()) 'WindowsForms*'
Is 'fullscreen window covers the bar' ([K]::At(300,10)) 'WindowsForms*'
Tap @(0x5B);Pump 1100
Is 'Windows key brings the bar' ([K]::At(300,10)) 'LumaTopBar'
Is 'and the taskbar' ([K]::At($mid,$screen.Height-40)) 'LumaDock'
Pump 3000;Is 'which stays' ([K]::At($mid,$screen.Height-40)) 'LumaDock'
Tap @(0x5B);Pump 1200
Is 'closing hides the bar again' ([K]::At(300,10)) 'WindowsForms*'
Is 'and the taskbar' ([K]::At($mid,$screen.Height-40)) 'WindowsForms*'
$f.Close();Pump 900;Is 'bar is back afterwards' ([K]::At(300,10)) 'LumaTopBar'
"$bad failed"
