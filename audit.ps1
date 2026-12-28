$ErrorActionPreference='Continue'
New-Item -ItemType Directory -Force local | Out-Null
function Save-Inventory($name,$rows){ConvertTo-Json -InputObject @($rows) -Depth 5 | Set-Content "local/$name.json" -Encoding utf8}
$os=Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion'
Save-Inventory build ($os | Select-Object DisplayVersion,CurrentBuild,UBR,EditionID,BuildLabEx)
Save-Inventory cpu (Get-CimInstance Win32_Processor | Select-Object Name,NumberOfLogicalProcessors)
Save-Inventory system (Get-CimInstance Win32_OperatingSystem | Select-Object Caption,TotalVisibleMemorySize,LastBootUpTime)
Save-Inventory gpu (Get-CimInstance Win32_VideoController | Select-Object Name,DriverVersion,CurrentHorizontalResolution,CurrentVerticalResolution,CurrentRefreshRate)
Add-Type -AssemblyName System.Windows.Forms
Save-Inventory screens ([Windows.Forms.Screen]::AllScreens | Select-Object DeviceName,Primary,Bounds,WorkingArea)
Save-Inventory monitors (Get-CimInstance -Namespace root/wmi WmiMonitorID | ForEach-Object { [Text.Encoding]::ASCII.GetString($_.UserFriendlyName).Trim([char]0) })
Save-Inventory apps (Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\*','HKLM:\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\*','HKCU:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\*' -ErrorAction SilentlyContinue | Where-Object DisplayName | Sort-Object DisplayName -Unique | Select-Object DisplayName,DisplayVersion)
Save-Inventory packages (Get-AppxPackage | Select-Object Name,@{n='Version';e={$_.Version.ToString()}})
Save-Inventory services (Get-CimInstance Win32_Service | Select-Object Name,State,StartMode)
Save-Inventory tasks (Get-ScheduledTask | Select-Object TaskName,TaskPath,@{n='Status';e={$_.State.ToString()}})
Save-Inventory startup (Get-CimInstance Win32_StartupCommand | Select-Object Name,Location)
Save-Inventory desktop (Get-ItemProperty 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Themes\Personalize','HKCU:\Software\Microsoft\Windows\DWM','HKCU:\Software\Microsoft\Windows\CurrentVersion\Explorer\Advanced','HKCU:\Software\Microsoft\Windows\CurrentVersion\Search','HKCU:\Control Panel\Desktop' | Select-Object PSChildName,AppsUseLightTheme,SystemUsesLightTheme,EnableTransparency,ColorPrevalence,AccentColor,TaskbarAl,TaskbarDa,ShowTaskViewButton,SearchboxTaskbarMode,Wallpaper)
Save-Inventory shell (Get-Item "$env:windir\explorer.exe","$env:windir\System32\dwm.exe","$env:windir\System32\Taskbar.View.dll" -ErrorAction SilentlyContinue | Select-Object Name,@{n='Version';e={$_.VersionInfo.FileVersion}})
$boot=Get-WinEvent -FilterHashtable @{LogName='Microsoft-Windows-Diagnostics-Performance/Operational';Id=100} -MaxEvents 3 -ErrorAction SilentlyContinue
if($boot){Save-Inventory boot ($boot | ForEach-Object {([xml]$_.ToXml()).Event.EventData.Data | Where-Object Name -eq BootTime | Select-Object Name,'#text'})}
Get-ChildItem local -Filter *.json | ForEach-Object { "$($_.BaseName) $(@(Get-Content $_ -Raw | ConvertFrom-Json).Count)" }
Get-Content local/cpu.json,local/system.json,local/gpu.json,local/monitors.json,local/shell.json
Get-Content local/apps.json | Select-String 'Windhawk|Seelen|komorebi|YASB|Patcher|VMware|VirtualBox|PowerToys|StartAllBack|PresentMon|TranslucentTB|Rainmeter'

