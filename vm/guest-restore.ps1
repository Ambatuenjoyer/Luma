# Runs on the guest's signed-in desktop: gives the Windows taskbar back.
if($env:COMPUTERNAME -ne 'LUMA-XAML-LAB'){throw 'Guest only.'}
Start-Process C:\LumaLab\shell\luma-shell.exe -ArgumentList '--restore-taskbar' -Wait
'done' | Set-Content C:\LumaLab\results\restored.done
