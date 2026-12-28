#define AppName "Light Control"
#ifndef OmniLedSource
  #define OmniLedSource "OLED"
#endif
[Setup]
AppId=LightControl.GoveeDreamView
AppName={#AppName}
AppVersion=1.2
ArchitecturesInstallIn64BitMode=x64
DefaultDirName={autopf}\Light Control
DefaultGroupName=Light Control
DisableProgramGroupPage=yes
PrivilegesRequired=admin
OutputDir=installer-output
OutputBaseFilename=LightControl-Setup
SetupIconFile=LightControl.ico
UninstallDisplayIcon={app}\Light Control.exe
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
CloseApplications=yes
RestartApplications=no
[Tasks]
Name: desktopicon; Description: "Create a desktop shortcut"; Flags: unchecked
[Files]
Source: "bin\Release\net48\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "{#OmniLedSource}\*"; DestDir: "{app}\OLED"; Flags: ignoreversion recursesubdirs createallsubdirs
[Icons]
Name: "{group}\Light Control"; Filename: "{app}\Light Control.exe"; WorkingDir: "{app}"
Name: "{group}\Uninstall Light Control"; Filename: "{uninstallexe}"
Name: "{commondesktop}\Light Control"; Filename: "{app}\Light Control.exe"; Tasks: desktopicon
[Run]
Filename: "{app}\Light Control.exe"; Description: "Launch Light Control"; Flags: nowait postinstall skipifsilent runasoriginaluser
