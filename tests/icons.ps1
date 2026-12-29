# Which icon a program gets in the taskbar: its line icon or logo, else its own, simplified, else the same sign for all. Never a letter.
$ErrorActionPreference='Stop'
$repo=Split-Path $PSScriptRoot;$t="$env:TEMP\luma-icons-test"
if(Test-Path $t){Remove-Item $t -Recurse}
New-Item -ItemType Directory $t|Out-Null
$csc="$env:WINDIR\Microsoft.NET\Framework64\v4.0.30319\csc.exe"
Set-Content "$t\a.cs" 'static class A { static void Main() {} }'
& $csc /nologo /target:winexe "/win32icon:$repo\assets\Luma.ico" "/out:$t\Alpha.exe" "$t\a.cs";if($LASTEXITCODE){throw 'csc'}
Copy-Item "$t\Alpha.exe" "$t\Nexus Launcher.exe"
Copy-Item "$t\Alpha.exe" "$t\obs64.exe"
Copy-Item "$t\Alpha.exe" "$t\OBS Studio 31.0 (64-bit).exe"
# Without /win32icon the compiler adds none.
& $csc /nologo /target:winexe "/out:$t\Bravo.exe" "$t\a.cs";if($LASTEXITCODE){throw 'csc'}
Copy-Item "$t\Bravo.exe" "$t\Charlie.exe"
$all='Alpha','Nexus Launcher','Bravo','Charlie','obs64','OBS Studio 31.0 (64-bit)'|ForEach-Object{"$t\$_.exe"}
$p=Start-Process "$repo\local\shell\luma-shell.exe" "--preview `"$t`" --programs `"$($all -join '|')`"" -Wait -PassThru
if($p.ExitCode){throw "luma-shell ended with $($p.ExitCode)"}
Add-Type -AssemblyName System.Drawing
$pic=New-Object Drawing.Bitmap "$t\dock-programs.png"
# At twice the size: 12 before the first cell, which is Start's and 108 wide, then 22 to the first program. See Painter::dock.
function Cell($i){$s='';for($y=10;$y -lt 90;$y+=2){for($x=0;$x -lt 108;$x+=2){$s+=$pic.GetPixel(142+108*$i+$x,$y).ToArgb().ToString('x8')}};$s}
$own,$nexus,$bare,$other,$logo,$same=0..5|ForEach-Object{Cell $_}
$pic.Dispose()
if($bare -ne $other){throw 'FAILED two programs without an icon look different'}
if(($bare -replace $bare.Substring(0,8)) -eq ''){throw 'FAILED a program without an icon shows nothing'}
if($own -eq $bare){throw 'FAILED a program does not show its own icon'}
if($nexus -eq $own -or $nexus -eq $bare){throw 'FAILED Nexus does not have its line icon'}
if($logo -in $own,$bare,$nexus){throw 'FAILED a known program does not show its logo'}
if($logo -ne $same){throw 'FAILED the logo is not found by the full name'}
'ok    line icon, logo, own icon, sign for any app'
