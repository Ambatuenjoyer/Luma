; Luma-Setup.exe: installs Luma in Program Files, with an entry under Installed apps to remove it again.
; package.ps1 -Setup builds it. It carries the same Luma.zip the updater fetches, and install.ps1 in there does the work,
; so a first install, an update and a removal all go the same way.
#ifndef Version
  #define Version "0"
#endif
#ifndef Numbers
  #define Numbers "0.0.0.0"
#endif
#ifndef Zip
  #define Zip "..\local\package\Luma.zip"
#endif
[Setup]
; install.ps1 looks for this name to keep the version under Installed apps right.
AppId=Luma
AppName=Luma
AppVersion={#Version}
AppVerName=Luma
AppPublisher=Ambatuenjoyer
AppPublisherURL=https://github.com/Ambatuenjoyer/Luma
; Windows takes only four numbers here. The last one is the build.
VersionInfoVersion={#Numbers}
VersionInfoTextVersion={#Version}
ArchitecturesAllowed=x64
ArchitecturesInstallIn64BitMode=x64
PrivilegesRequired=admin
; The scripts expect Luma here.
DefaultDirName={autopf}\Luma
DisableDirPage=yes
UsePreviousAppDir=no
DisableProgramGroupPage=yes
DisableWelcomePage=no
UninstallFilesDir={app}\uninstall
UninstallDisplayIcon={app}\shell\Luma.ico
SetupIconFile=..\assets\Luma.ico
OutputBaseFilename=Luma-Setup
Compression=lzma2
WizardStyle=modern
; install.ps1 closes a running Luma itself, and brings the Windows taskbar back while it does.
CloseApplications=no
[Messages]
WelcomeLabel2=This installs Luma in Program Files. It replaces the Windows taskbar, Start menu and right-click menu, starts when you sign in and keeps itself up to date.%n%nA Luma that is already installed is replaced. Your pins and calendar entries stay.%n%nCore and Agent run after the desktop closes and keep local app and game history, CPU and memory samples.
FinishedLabelNoIcons=Luma is installed and running.
FinishedLabel=Luma is installed and running. To remove it and get the Windows taskbar back, open Settings, Apps, Installed apps.
[Files]
Source: "{#Zip}"; DestName: "Luma.zip"; Flags: dontcopy
[Icons]
Name: "{autoprograms}\Luma"; Filename: "{app}\shell\luma-shell.exe"; Parameters: "--dock"; WorkingDir: "{app}\shell"; IconFilename: "{app}\shell\Luma.ico"; Comment: "Start Luma after closing it"
[Code]
// Runs PowerShell without a window. Empty if it worked, otherwise what went wrong.
function PowerShell(Command, Folder, Output: String): String;
var
  Code: Integer;
  Text: AnsiString;
begin
  Result := '';
  if not Exec(ExpandConstant('{sys}\WindowsPowerShell\v1.0\powershell.exe'),
    '-NoProfile -ExecutionPolicy Bypass -Command "$ErrorActionPreference=''Stop''; try{& {' + Command + '} *>&1 | Out-File .\' + Output + ' -Encoding ascii}catch{$_.Exception.Message | Set-Content .\' + Output + '; exit 1}"',
    Folder, SW_HIDE, ewWaitUntilTerminated, Code) then
    Result := SysErrorMessage(Code)
  else begin
    if LoadStringFromFile(AddBackslash(Folder) + Output, Text) then Log(String(Text));
    if Code <> 0 then begin
      Result := Trim(String(Text));
      if Result = '' then Result := 'PowerShell stopped with code ' + IntToStr(Code) + '.';
    end;
  end;
end;
function InitializeSetup: Boolean;
var
  V: TWindowsVersion;
begin
  GetWindowsVersionEx(V);
  // Windows Server is let through: the build machine runs it.
  Result := (V.ProductType <> VER_NT_WORKSTATION) or (V.Build >= 22000);
  if not Result then SuppressibleMsgBox('Luma needs Windows 11.', mbCriticalError, MB_OK, IDOK);
end;
// Here and not later: what goes wrong now is shown, and Luma is not listed as installed.
function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  Page: TOutputMarqueeProgressWizardPage;
begin
  Page := CreateOutputMarqueeProgressPage('Installing', 'Luma is being installed. The Windows taskbar may show for a moment.');
  Page.Show;
  try
    ExtractTemporaryFile('Luma.zip');
    Result := PowerShell('Expand-Archive .\Luma.zip .\luma -Force; .\luma\install\install.ps1 -ProgramFiles', ExpandConstant('{tmp}'), 'install.txt');
  finally
    Page.Hide;
  end;
  if Result <> '' then Result := 'Luma could not be installed.' + #13#10#13#10 + Result;
end;
procedure CurUninstallStepChanged(Step: TUninstallStep);
var
  Problem: String;
begin
  if Step = usDone then RemoveDir(ExpandConstant('{app}')); // Only if empty. Inno Setup leaves it, because install.ps1 made it.
  if (Step <> usUninstall) or not FileExists(ExpandConstant('{app}\install.ps1')) then exit;
  // From a copy, because install.ps1 removes itself.
  FileCopy(ExpandConstant('{app}\install.ps1'), ExpandConstant('{tmp}\install.ps1'), False);
  Problem := PowerShell('.\install.ps1 -Remove -ProgramFiles', ExpandConstant('{tmp}'), 'remove.txt');
  if Problem <> '' then begin
    SuppressibleMsgBox('Luma could not be removed.' + #13#10#13#10 + Problem, mbCriticalError, MB_OK, IDOK);
    Abort;
  end;
end;
