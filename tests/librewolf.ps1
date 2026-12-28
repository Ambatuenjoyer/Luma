# Puts Luma's look into a made-up LibreWolf profile and takes it out again. Touches only a folder under TEMP.
$ErrorActionPreference='Stop'
$repo=Split-Path $PSScriptRoot;$t=Join-Path ([IO.Path]::GetTempPath()) 'luma-librewolf-test'
if(Test-Path $t){Remove-Item $t -Recurse}
$theme=Join-Path $repo 'plugins/librewolf/theme.ps1'
$dir=Join-Path $t 'librewolf/Profiles/used';$chrome=Join-Path $dir 'chrome';$other=Join-Path $t 'librewolf/Profiles/other'
function Check($what,$ok){if($ok){"ok    $what"}else{throw "FAILED $what"}}
function Text($f){[IO.File]::ReadAllText((Join-Path $dir $f))}
New-Item -ItemType Directory -Force $chrome,$other|Out-Null
[IO.File]::WriteAllText((Join-Path $t 'librewolf/profiles.ini'),"[Install1]`r`nDefault=Profiles/used`r`n`r`n[Profile0]`r`nPath=Profiles/other`r`nDefault=1`r`n")
[IO.File]::WriteAllText((Join-Path $chrome 'userChrome.css'),'mine')
[IO.File]::WriteAllText((Join-Path $dir 'user.js'),'user_pref("mine", 1);') # No line end, as editors leave it.
[IO.File]::WriteAllText((Join-Path $dir 'prefs.js'),"user_pref(`"ui.systemUsesDarkTheme`", 1);`nuser_pref(`"other`", 1);`n")
$before=$env:APPDATA;$env:APPDATA=$t
try{
 & $theme;& $theme # Twice: the second time replaces Luma's own files only.
 Check 'the look is on' ((Text 'chrome/userChrome.css') -like '*luma.css*' -and (Test-Path (Join-Path $chrome 'icons/back.svg')))
 Check 'every icon it names is there' (!([regex]::Matches((Text 'chrome/userChrome.css'),'icons/[\w-]+\.svg')|Where-Object{!(Test-Path (Join-Path $chrome $_.Value))}))
 Check 'user.js has it once, and the line from before' ([regex]::Matches((Text 'user.js'),'legacyUserProfileCustomizations').Count -eq 1 -and (Text 'user.js').StartsWith("user_pref(`"mine`", 1);`r`n"))
 Check 'the folder from before is kept' ((Text 'chrome-before-luma/userChrome.css') -eq 'mine')
 Check 'the other profile is left alone' (!(Get-ChildItem $other))
 & $theme -Remove
 Check 'the look is off, the folder from before is back' ((Text 'chrome/userChrome.css') -eq 'mine' -and !(Test-Path (Join-Path $dir 'chrome-before-luma')))
 Check 'user.js is as before' ((Text 'user.js').Trim() -eq 'user_pref("mine", 1);')
 Check 'the dark setting is gone' ((Text 'prefs.js') -eq "user_pref(`"other`", 1);`n")
}finally{$env:APPDATA=$before}
Remove-Item $t -Recurse

# The menu entries of the plugin.
$p=Get-Content (Join-Path $repo 'plugins/librewolf.json') -Raw|ConvertFrom-Json
Check 'the plugin runs a script that exists' (@($p.items|Where-Object{$_.args -like '*%PLUGINS%\librewolf\theme.ps1*'}).Count -eq 2 -and (Test-Path $theme))
