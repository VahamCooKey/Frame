#define AppName "Frame"
#define AppVersion GetEnv("FRAME_VERSION")
#define StageDir "..\build\stage\Frame " + AppVersion

[Setup]
AppId={{FB829B86-44D9-4F2D-BAF2-49D54D793E15}
AppName={#AppName}
AppVersion={#AppVersion}
AppPublisher=VahamCooKey
AppPublisherURL=https://github.com/VahamCooKey/Frame
AppSupportURL=https://github.com/VahamCooKey/Frame/issues
DefaultDirName={autopf}\Frame
DefaultGroupName=Frame
UninstallDisplayIcon={app}\Frame.ico
OutputDir=..\build
OutputBaseFilename=Frame-Setup-{#AppVersion}
ArchitecturesInstallIn64BitMode=x64
WizardStyle=modern
PrivilegesRequired=lowest
LicenseFile={#StageDir}\LICENSE
Compression=lzma2/ultra64
SolidCompression=yes
CloseApplications=yes
RestartApplications=no
ArchitecturesAllowed=x64
ChangesAssociations=yes
SetupIconFile=..\assets\app.ico
UsePreviousTasks=no

[Tasks]
Name: "desktopicon"; Description: "Create a desktop shortcut"; Flags: unchecked
Name: "defaultvideo"; Description: "Use Frame for all supported video files"
Name: "defaultaudio"; Description: "Also use Frame for audio files"; Flags: unchecked

[Files]
Source: "{#StageDir}\*"; DestDir: "{app}"; Excludes: "frame-portable.ini,frame-portable.files.json,frame-portable-update.exe,frame-portable-launcher.exe"; Flags: recursesubdirs ignoreversion
Source: "..\build\vc_redist.x64.exe"; DestDir: "{tmp}"; Flags: deleteafterinstall
; The folder is versioned because Explorer caches icons by path and index;
; a redrawn icon at the same path would keep showing the old artwork.
Source: "..\assets\file-icons\*.ico"; DestDir: "{app}\icons\3"; Flags: ignoreversion
Source: "..\assets\file-icons\Inter-OFL.txt"; DestDir: "{app}\icons\3"; Flags: ignoreversion
Source: "..\assets\app.ico"; DestDir: "{app}"; DestName: "Frame.ico"; Flags: ignoreversion

[InstallDelete]
Type: files; Name: "{app}\frame-portable.ini"
Type: files; Name: "{app}\frame-portable.files.json"
Type: files; Name: "{app}\frame-portable-update.exe"
Type: files; Name: "{app}\icons\*.ico"
Type: files; Name: "{app}\icons\Inter-OFL.txt"
Type: filesandordirs; Name: "{app}\icons\2"

[Registry]
#include "MediaAssociations.iss"

[Icons]
Name: "{group}\Frame"; Filename: "{app}\frame.exe"; IconFilename: "{app}\Frame.ico"
Name: "{autodesktop}\Frame"; Filename: "{app}\frame.exe"; IconFilename: "{app}\Frame.ico"; Check: NeedsDesktopShortcut

[Run]
Filename: "{app}\frame.exe"; Description: "Open Frame"; Flags: postinstall nowait skipifsilent
Filename: "ms-settings:defaultapps?registeredAppUser=Frame"; Description: "Manage file types in Windows settings"; Flags: postinstall shellexec unchecked skipifsilent

[UninstallRun]
Filename: "{app}\frame-associations.exe"; Parameters: "--restore"; Flags: runhidden waituntilterminated; RunOnceId: "RestoreFrameFileDefaults"

[Code]
function NeedsVCRedist: Boolean; forward;

var
  UpdateModePage, UpdateFrequencyPage: TInputOptionWizardPage;
  PreviousUpdateMode, PreviousFrequency: String;

function ValidUpdateMode(const Value: String): Boolean;
begin
  Result := (Value = 'automatic') or (Value = 'notify') or (Value = 'offline') or (Value = 'keep');
end;

function ValidUpdateFrequency(const Value: String): Boolean;
begin
  Result := (Value = 'daily') or (Value = 'weekly') or (Value = 'monthly') or (Value = 'keep');
end;

function InitializeSetup: Boolean;
begin
  Result := ValidUpdateMode(ExpandConstant('{param:UPDATEMODE|keep}')) and
    ValidUpdateFrequency(ExpandConstant('{param:UPDATEFREQUENCY|keep}'));
  if not Result then
    SuppressibleMsgBox('Choose automatic, notify or offline for UPDATEMODE and daily, weekly or monthly for UPDATEFREQUENCY.', mbError, MB_OK, IDOK);
end;

procedure InitializeWizard;
var
  Prefs, Mode, Frequency: String;
begin
  Prefs := ExpandConstant('{userappdata}\Frame\Frame.ini');
  if not FileExists(Prefs) then Prefs := ExpandConstant('{userappdata}\GDPlayer\GDPlayer.ini');
  PreviousUpdateMode := GetIniString('settings', 'updates\mode', 'automatic', Prefs);
  PreviousFrequency := GetIniString('settings', 'updates\frequency', 'daily', Prefs);
  Mode := ExpandConstant('{param:UPDATEMODE|keep}');
  Frequency := ExpandConstant('{param:UPDATEFREQUENCY|keep}');
  if Mode = 'keep' then Mode := PreviousUpdateMode;
  if Frequency = 'keep' then Frequency := PreviousFrequency;

  UpdateModePage := CreateInputOptionPage(wpSelectTasks, 'Frame updates',
    'How should Frame handle updates from GitHub?',
    'You can change this in Settings > General > Updates.', True, False);
  UpdateModePage.Add('Automatic (download in the background and ask before installing)');
  UpdateModePage.Add('Notify me (ask before downloading)');
  UpdateModePage.Add('Fully offline (local files only)');
  if Mode = 'offline' then UpdateModePage.SelectedValueIndex := 2
  else if Mode = 'notify' then UpdateModePage.SelectedValueIndex := 1
  else UpdateModePage.SelectedValueIndex := 0;

  UpdateFrequencyPage := CreateInputOptionPage(UpdateModePage.ID, 'Check frequency',
    'How often should Frame check for a new version?',
    'Applies whenever Automatic or Notify me is enabled.', True, False);
  UpdateFrequencyPage.Add('Daily');
  UpdateFrequencyPage.Add('Weekly');
  UpdateFrequencyPage.Add('Monthly');
  if Frequency = 'monthly' then UpdateFrequencyPage.SelectedValueIndex := 2
  else if Frequency = 'weekly' then UpdateFrequencyPage.SelectedValueIndex := 1
  else UpdateFrequencyPage.SelectedValueIndex := 0;
end;

procedure ApplyUpdateChoices;
var
  Mode, Frequency: String;
  ResultCode: Integer;
begin
  Mode := ExpandConstant('{param:UPDATEMODE|keep}');
  Frequency := ExpandConstant('{param:UPDATEFREQUENCY|keep}');
  if not WizardSilent then begin
    case UpdateModePage.SelectedValueIndex of
      1: Mode := 'notify';
      2: Mode := 'offline';
    else Mode := 'automatic';
    end;
    case UpdateFrequencyPage.SelectedValueIndex of
      1: Frequency := 'weekly';
      2: Frequency := 'monthly';
    else Frequency := 'daily';
    end;
    if Mode = PreviousUpdateMode then Mode := 'keep';
    if Frequency = PreviousFrequency then Frequency := 'keep';
  end;
  if (Mode = 'keep') and (Frequency = 'keep') then Exit;
  if (not Exec(ExpandConstant('{app}\frame.exe'), '--installer-updates ' + Mode + ' ' + Frequency,
      '', SW_HIDE, ewWaitUntilTerminated, ResultCode)) or (ResultCode <> 0) then
    RaiseException('Frame could not save the selected update preferences.');
end;

procedure SHChangeNotify(EventId: Integer; Flags: Cardinal; Item1, Item2: Integer);
  external 'SHChangeNotify@shell32.dll stdcall';

procedure RefreshShellIcons;
begin
  { SHCNE_ASSOCCHANGED: Explorer re-reads DefaultIcon for the registered types. }
  SHChangeNotify($08000000, 0, 0, 0);
end;

function NeedsDesktopShortcut: Boolean;
begin
  Result := WizardIsTaskSelected('desktopicon') or FileExists(ExpandConstant('{autodesktop}\Frame.lnk'));
end;

procedure CurStepChanged(CurStep: TSetupStep);
var
  Selection: String;
  ResultCode: Integer;
begin
  if CurStep = ssDone then RefreshShellIcons;
  if CurStep <> ssPostInstall then Exit;
  { The native association helper needs the runtime too. }
  if NeedsVCRedist then begin
    WizardForm.StatusLabel.Caption := 'Installing the Microsoft Visual C++ runtime...';
    if (not Exec(ExpandConstant('{tmp}\vc_redist.x64.exe'), '/install /quiet /norestart',
        '', SW_HIDE, ewWaitUntilTerminated, ResultCode))
        or ((ResultCode <> 0) and (ResultCode <> 3010)) then
      RaiseException('Microsoft Visual C++ runtime installation did not complete.');
  end;
  ApplyUpdateChoices;
  Selection := '';
  if WizardSilent then begin
    { Silent deployments must explicitly request changing user defaults. }
    Selection := ExpandConstant('{param:MAKEDEFAULTS|}');
    if (Selection <> 'video') and (Selection <> 'audio') and (Selection <> 'all') then Exit;
  end else begin
    if WizardIsTaskSelected('defaultvideo') then Selection := 'video';
    if WizardIsTaskSelected('defaultaudio') then begin
      if Selection = 'video' then Selection := 'all' else Selection := 'audio';
    end;
  end;
  if Selection = '' then Exit;
  WizardForm.StatusLabel.Caption := 'Setting Frame as your media player...';
  if (not Exec(ExpandConstant('{app}\frame-associations.exe'),
      '--set ' + Selection + ' --user-consent', '', SW_HIDE, ewWaitUntilTerminated, ResultCode))
      or (ResultCode <> 0) then begin
    if not WizardSilent then begin
      MsgBox('Windows did not accept the complete default-player change. Your previous choices have been kept where possible. Windows settings will open so you can review them.', mbInformation, MB_OK);
      ShellExec('', 'ms-settings:defaultapps?registeredAppUser=Frame', '', '', SW_SHOWNORMAL, ewNoWait, ResultCode);
    end;
  end;
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
begin
  if CurUninstallStep = usPostUninstall then RefreshShellIcons;
end;

function NeedsVCRedist: Boolean;
var
  Version: String;
begin
  Result := not RegQueryStringValue(HKLM64,
    'SOFTWARE\Microsoft\VisualStudio\14.0\VC\Runtimes\x64', 'Version', Version);
end;
