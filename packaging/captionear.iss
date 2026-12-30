; The Windows installer, made by build-packages.ps1.
[Setup]
AppId={{6B0E0B0F-6C1C-4B0B-9B63-6A5D1C6E7C41}
AppName=Captionear
AppVersion={#Version}
AppVerName=Captionear {#Version}
AppPublisher=The Captionear authors
AppPublisherURL=https://github.com/maltium/captionear
AppSupportURL=https://github.com/maltium/captionear/issues
VersionInfoVersion={#Version}
OutputBaseFilename=Captionear-{#Version}-x64-setup
; For this user only, so without a password. Someone who can may choose everyone.
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
DefaultDirName={autopf}\Captionear
DefaultGroupName=Captionear
DisableProgramGroupPage=yes
; Listening to one app needs Windows 10 version 2004.
MinVersion=10.0.19041
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
SetupIconFile={#Source}\icons\captionear.ico
UninstallDisplayIcon={app}\captionear.exe
UninstallDisplayName=Captionear
WizardStyle=modern
Compression=lzma2/max
SolidCompression=yes
CloseApplications=yes
RestartApplications=no

[Tasks]
Name: desktop; Description: "{cm:CreateDesktopIcon}"; Flags: unchecked

[InstallDelete]
; What an earlier version brought along and this one may not need.
Type: files; Name: "{app}\*.dll"
Type: filesandordirs; Name: "{app}\translations"

[Files]
Source: "{#App}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{autoprograms}\Captionear"; Filename: "{app}\captionear.exe"; Comment: "Live subtitles for whatever your PC is playing"
Name: "{autodesktop}\Captionear"; Filename: "{app}\captionear.exe"; Tasks: desktop

[Registry]
; The app itself adds these, for "Start on login".
Root: HKCU; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueType: none; ValueName: "Captionear"; Flags: uninsdeletevalue dontcreatekey
Root: HKCU; Subkey: "Software\Microsoft\Windows\CurrentVersion\Explorer\StartupApproved\Run"; ValueType: none; ValueName: "Captionear"; Flags: uninsdeletevalue dontcreatekey

[Run]
Filename: "{app}\captionear.exe"; Description: "{cm:LaunchProgram,Captionear}"; Flags: nowait postinstall skipifsilent

[Code]
{ Asks a copy that is running to quit, and gives it a moment to do so. }
procedure QuitRunningCopy;
var
  Code: Integer;
begin
  if FileExists(ExpandConstant('{app}\captionear.exe')) then
    if Exec(ExpandConstant('{app}\captionear.exe'), '--quit', '', SW_HIDE, ewWaitUntilTerminated, Code) then
      Sleep(1500);
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
begin
  QuitRunningCopy;
  Result := '';
end;

procedure CurUninstallStepChanged(Step: TUninstallStep);
begin
  if Step = usUninstall then
    QuitRunningCopy;
  if (Step = usPostUninstall) and DirExists(ExpandConstant('{localappdata}\captionear\models')) then
    if SuppressibleMsgBox('Also remove the models that Captionear downloaded, and its settings? The models can take up several gigabytes.',
                          mbConfirmation, MB_YESNO or MB_DEFBUTTON2, IDNO) = IDYES then
    begin
      DelTree(ExpandConstant('{localappdata}\captionear'), True, True, True);
      DelTree(ExpandConstant('{userappdata}\captionear'), True, True, True);
    end;
end;
