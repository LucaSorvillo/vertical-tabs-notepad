; Installer for Vertical Tabs for Notepad (VTabsNotepad) - Inno Setup 6
; Build:  build.ps1 -Installer
; Per-user install: no administrator rights needed.

; (tools\test\Test-Update.ps1 builds a copy with another name and AppId: it never touches a real installation)
#ifndef AppName
  #define AppName "Vertical Tabs for Notepad"
#endif
#ifndef AppGuid
  #define AppGuid "1CC7AB8D-EE86-4696-94C9-68CF30CC9C15"
#endif
#define AppShortName "VTabsNotepad"
; The only place with the version number: CMakeLists.txt and the tools read it from here
#define AppVersion "1.4.1"
#define AppPublisher "LucaSorvillo"
#define AppRepo "https://github.com/LucaSorvillo/vertical-tabs-notepad"
#define AppSite "https://lucasorvillo.github.io/vertical-tabs-notepad/"
#define AppExe "VTabsNotepad.exe"
#define AppMod "VTabsNotepadMod.dll"
; Held by the tray while it runs (main.cpp)
#define AppMutex "Local\VTabsNotepad.Launcher"
#define BinDir "..\build\bin"
; How long an update waits for the app to exit, in milliseconds: it may be finishing something
#ifndef UpdateWait
  #define UpdateWait 120000
#endif

[Setup]
AppId={{{#AppGuid}}
AppName={#AppName}
AppVersion={#AppVersion}
AppVerName={#AppName} {#AppVersion}
AppPublisher={#AppPublisher}
AppPublisherURL={#AppSite}
AppSupportURL={#AppRepo}/issues
AppUpdatesURL={#AppRepo}/releases
AppCopyright=Copyright (c) 2026 {#AppPublisher} - MIT License
VersionInfoVersion={#AppVersion}.0
VersionInfoProductTextVersion={#AppVersion}
VersionInfoDescription={#AppName} setup
DefaultDirName={localappdata}\Programs\{#AppShortName}
DefaultGroupName={#AppName}
DisableProgramGroupPage=yes
DisableDirPage=auto
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
; Windows 11 (the Notepad with tabs)
MinVersion=10.0.22000
OutputDir=..\dist
OutputBaseFilename={#AppShortName}-{#AppVersion}-setup
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
ShowLanguageDialog=no
UninstallDisplayIcon={app}\{#AppExe}
SetupIconFile=..\src\launcher\VTabsNotepad.ico
UninstallDisplayName={#AppName}
LicenseFile=..\LICENSE
CloseApplications=no

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"
Name: "italian"; MessagesFile: "compiler:Languages\Italian.isl"

[CustomMessages]
english.AutoStart=Start {#AppName} when Windows starts
italian.AutoStart=Avvia {#AppName} all'avvio di Windows
english.RemoveData=Do you also want to delete the settings and saved data (tab colors, closed tabs history)?
italian.RemoveData=Vuoi eliminare anche le impostazioni e i dati salvati (colori delle schede, cronologia delle schede chiuse)?
english.StillRunning={#AppName} is still closing, or another program is using its files. Wait a few seconds, then try again.
italian.StillRunning={#AppName} si sta ancora chiudendo, o un altro programma sta usando i suoi file. Aspetta qualche secondo e riprova.
english.TrayNote=The app runs in the notification area (tray): right-click its icon for the options.
italian.TrayNote=L'app resta nell'area di notifica (tray): clic destro sulla sua icona per le opzioni.

[Tasks]
Name: "autostart"; Description: "{cm:AutoStart}"

[Files]
; Before copying, PrepareToInstall checks that the exe and the module can be replaced: never a new module next to an old exe
Source: "..\LICENSE"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#BinDir}\{#AppMod}"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#BinDir}\{#AppExe}"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{autoprograms}\{#AppName}"; Filename: "{app}\{#AppExe}"; Comment: "{#AppName}"; Check: not IsUpdate

[Registry]
; Same value the app writes from its tray menu ("Avvia con Windows")
Root: HKCU; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueType: string; ValueName: "{#AppShortName}"; ValueData: """{app}\{#AppExe}"""; Flags: uninsdeletevalue; Tasks: autostart; Check: not IsUpdate

[Run]
Filename: "{app}\{#AppExe}"; Description: "{cm:LaunchProgram,{#AppName}}"; Flags: nowait postinstall skipifsilent
Filename: "{app}\{#AppExe}"; Parameters: "--updated"; Flags: nowait; Check: IsUpdate

[UninstallRun]
Filename: "{app}\{#AppExe}"; Parameters: "--exit"; Flags: runhidden waituntilterminated; RunOnceId: "StopTray"

[Code]
var
  StoppedExe: String; // the copy that was running here
  Installed: Boolean;

// /UPDATE=1: the app is updating itself (Updater.cpp). The options chosen in its menu stay as they are.
function IsUpdate(): Boolean;
begin
  Result := ExpandConstant('{param:UPDATE|0}') = '1';
end;

function CanReplace(FileName: String): Boolean;
var
  Stream: TFileStream;
begin
  Result := True;
  if FileExists(FileName) then
    try
      Stream := TFileStream.Create(FileName, fmOpenReadWrite or fmShareExclusive);
      Stream.Free;
    except
      Result := False;
    end;
end;

// Installing over a copy that is already there: its tray exits first. If it takes too long, or a file can't be replaced, nothing changes.
function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  ResultCode, Waited, MaxWait: Integer;
  Exe: String;
begin
  Result := '';
  Exe := ExpandConstant('{app}\{#AppExe}');
  if not FileExists(Exe) then
    Exit;
  StoppedExe := Exe;
  Exec(Exe, '--exit', '', SW_HIDE, ewWaitUntilTerminated, ResultCode);
  MaxWait := 30000;
  if IsUpdate() then
    MaxWait := {#UpdateWait};
  Waited := 0;
  while CheckForMutexes('{#AppMutex}') or not CanReplace(Exe) or not CanReplace(ExpandConstant('{app}\{#AppMod}')) do
  begin
    if Waited >= MaxWait then
    begin
      Result := CustomMessage('StillRunning');
      Exit;
    end;
    Sleep(100);
    Waited := Waited + 100;
  end;
end;

procedure CurStepChanged(CurStep: TSetupStep);
begin
  if CurStep = ssPostInstall then
    Installed := True;
end;

// An update that didn't work: the version that was here starts again (it waits if its old tray is still closing), and says so.
procedure DeinitializeSetup();
var
  ResultCode: Integer;
begin
  if IsUpdate() and (StoppedExe <> '') and (not Installed) then
    Exec(StoppedExe, '--update-failed', '', SW_SHOWNORMAL, ewNoWait, ResultCode);
end;

procedure CurPageChanged(CurPageID: Integer);
begin
  if CurPageID = wpFinished then
    WizardForm.FinishedLabel.Caption := WizardForm.FinishedLabel.Caption + #13#10#13#10 + CustomMessage('TrayNote');
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  Data: String;
begin
  if CurUninstallStep = usPostUninstall then
  begin
    Data := ExpandConstant('{localappdata}\{#AppShortName}');
    if DirExists(Data) and (not UninstallSilent) then
      if MsgBox(CustomMessage('RemoveData'), mbConfirmation, MB_YESNO or MB_DEFBUTTON2) = IDYES then
        DelTree(Data, True, True, True);
  end;
end;
