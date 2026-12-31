# Keeps an installed Luma up to date. The scheduled task "Luma update" runs it every half hour.
#   update.ps1               look for a new version; install it while nobody is at the PC
#   update.ps1 -Now          install it right away
#   update.ps1 -Source DIR   look there instead of at GitHub, for tests
# GitHub builds and publishes every change to the branch the installed copy came from (.github/workflows/build.yml).
# If the new version does not stay up, the one before comes back and that build is not tried again.
# In Program Files it runs with administrator rights. What it is about to run must then lie where only an administrator can
# change it, so the download goes beside Luma ($to.new) and not to the person's own folders.
# What happened is in %LOCALAPPDATA%\Luma\update\log.txt.
param([switch]$Now,[string]$Source)
$ErrorActionPreference='Stop';$ProgressPreference='SilentlyContinue'
[Net.ServicePointManager]::SecurityProtocol=[Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12
$to=$PSScriptRoot;$exe="$to\shell\luma-shell.exe"
$work="$env:LOCALAPPDATA\Luma\update";$log="$work\log.txt";$skip="$work\skip.txt";$asked="$work\now";$stage="$to.new";$new="$stage\files"
$place=@(if($to -eq "$env:ProgramFiles\Luma"){'-ProgramFiles'})
New-Item -ItemType Directory -Force $work|Out-Null
if((Test-Path $log) -and (Get-Item $log).Length -gt 200KB){Remove-Item $log}
function Note($t){Add-Content $log "$(Get-Date -Format 'yyyy-MM-dd HH:mm:ss') $t"}
# "Update Luma" in the search leaves this file, also while a run is already waiting for a quiet moment.
function Test-Asked{if(Test-Path $asked){Remove-Item $asked -Force;$script:Now=$true};[bool]$Now}
# Versions before 1.1 had only a build number.
function Name($v){if($v.version){"$($v.version) (build $($v.build))"}else{"build $($v.build)"}}
function Tell($how){if($Now -and (Test-Path $exe)){& $exe --told $how|Out-Null}}
function Invoke-Installer($file,$mode){
 $ErrorActionPreference='Continue' # Or the first line the installer writes as an error would end this script.
 $out=& powershell.exe -NoProfile -ExecutionPolicy Bypass -File $file $mode @place 2>&1|Out-String
 Note $out.Trim()
 if($LASTEXITCODE){throw "The installer stopped (code $LASTEXITCODE)."}
}
$one=New-Object Threading.Mutex($false,'Local\Luma.Update')
try{if(!$one.WaitOne(0)){return}}catch [Threading.AbandonedMutexException]{}
Set-Location $env:TEMP
$web=New-Object Net.WebClient;$web.Headers['User-Agent']='Luma'
try{
 $null=Test-Asked
 $have=Get-Content "$to\version.json" -Raw|ConvertFrom-Json
 if(!$Source){
  $Source='https://github.com/Ambatuenjoyer/Luma/releases/'+$(if($have.channel -eq 'nightly'){'download/nightly'}else{'latest/download'})
 }
 try{$next=$web.DownloadString("$Source/version.json")|ConvertFrom-Json}catch{Note "Could not look for updates: $($_.Exception.Message)";Tell failed;return}
 if([int]$next.build -le [int]$have.build){Tell current;return}
 if(!$Now -and (Test-Path $skip) -and (Get-Content $skip -TotalCount 1) -eq "$($next.build)"){return}

 if(Test-Path $stage){Remove-Item $stage -Recurse -Force}
 New-Item -ItemType Directory $stage|Out-Null
 $zip="$stage\Luma.zip"
 $web.DownloadFile("$Source/Luma.zip",$zip)
 if((Get-FileHash $zip -Algorithm SHA256).Hash -ne $next.sha256){throw "$(Name $next) did not arrive whole."}
 Expand-Archive $zip $new
 Remove-Item $zip

 Add-Type -Namespace Luma -Name Win -MemberDefinition @'
public struct Input { public uint size, time; }
[DllImport("user32.dll")] static extern bool GetLastInputInfo(ref Input i);
[DllImport("shell32.dll")] static extern int SHQueryUserNotificationState(out int s);
[DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern IntPtr FindWindowW(string c, string t);
[DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr w, out uint pid);
[DllImport("user32.dll")] static extern IntPtr SendMessageTimeoutW(IntPtr w, uint m, IntPtr a, IntPtr b, uint flags, uint ms, out IntPtr r);
public static uint Idle() { var i = new Input { size = 8 }; GetLastInputInfo(ref i); return unchecked((uint)Environment.TickCount - i.time) / 1000; }
// 2, 3, 4 and 7: a game, a film or a presentation fills the screen.
public static bool Fullscreen() { int s; return SHQueryUserNotificationState(out s) == 0 && (s == 2 || s == 3 || s == 4 || s == 7); }
// The process whose bar is up and answers, or 0.
public static uint Shell() { uint pid = 0; IntPtr r, w = FindWindowW("LumaHub", null); if (w == IntPtr.Zero || SendMessageTimeoutW(w, 0, IntPtr.Zero, IntPtr.Zero, 2, 3000, out r) == IntPtr.Zero) return 0; GetWindowThreadProcessId(w, out pid); return pid; }
'@
 # A quiet moment: three minutes without mouse or keyboard and nothing in fullscreen. If there is none, the next run looks again.
 $until=(Get-Date).AddMinutes(25)
 while(!(Test-Asked) -and ([Luma.Win]::Idle() -lt 180 -or [Luma.Win]::Fullscreen())){
  if((Get-Date) -gt $until){return}
  Start-Sleep 10
 }

 # Up, and still the same process a while later: the guard starts a crashed Luma again under a new number.
 function Test-Shell{
  for($i=0;!($first=[Luma.Win]::Shell()) -and $i -lt 20;$i++){Start-Sleep 1}
  if(!$first){return $false}
  Start-Sleep 20
  $first -eq [Luma.Win]::Shell()
 }
 Note "$(Name $have) -> $(Name $next)"
 try{
  Invoke-Installer "$new\install\install.ps1" '-Update'
  if(!(Test-Shell)){throw 'The new version did not stay up.'}
  Note "$(Name $next) runs."
  Tell updated
 }catch{
  Note "$($_.Exception.Message) Going back to $(Name $have)."
  Set-Content $skip $next.build
  $back=if(Test-Path "$to.old\install.ps1"){"$to.old\install.ps1"}else{"$to\install.ps1"}
  try{Invoke-Installer $back '-Back'}catch{Note $_.Exception.Message}
  if(!(Test-Shell)){Note 'Luma does not run. The Windows taskbar comes back.';& $exe --restore-taskbar|Out-Null}
  Tell failed
 }
}catch{Note $_.Exception.Message;Tell failed}
finally{
 foreach($d in $stage,"$to.old"){if(Test-Path $d){Remove-Item $d -Recurse -Force -ErrorAction SilentlyContinue}}
 $web.Dispose();$one.ReleaseMutex()
}
