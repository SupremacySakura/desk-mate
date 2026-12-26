; DeskMate Windows Host Installer (Inno Setup 6)
; Build via: apps\windows-host\installer\build-installer.ps1

#ifndef AppVersion
  #define AppVersion "2.4.0"
#endif
#ifndef SourceDir
  #define SourceDir "..\..\..\dist\windows"
#endif
#ifndef OutputDir
  #define OutputDir "..\..\..\dist\windows"
#endif

#define MyAppName "桌伴副屏"
#define MyAppUninstallName "桌伴副屏 (DeskMate)"
#define MyAppExeName "桌伴副屏.exe"
#define MyAppPublisher "SupremacySakura"
#define MyAppURL "https://github.com/SupremacySakura/desk-mate"
#define MyAppId "{{9C7A3E4F-5E1B-4D88-9F42-8B2E6E2B1190}"

[Setup]
AppId={#MyAppId}
AppName={#MyAppName}
AppVersion={#AppVersion}
AppVerName={#MyAppName} v{#AppVersion}
AppPublisher={#MyAppPublisher}
AppPublisherURL={#MyAppURL}
AppSupportURL={#MyAppURL}/issues
AppUpdatesURL={#MyAppURL}/releases
UninstallDisplayName={#MyAppUninstallName}
UninstallDisplayIcon={app}\{#MyAppExeName}
VersionInfoVersion={#AppVersion}
VersionInfoProductName={#MyAppName}
VersionInfoCompany={#MyAppPublisher}
VersionInfoDescription={#MyAppUninstallName} 安装程序
DefaultDirName={autopf}\DeskMate
DefaultGroupName={#MyAppUninstallName}
DisableProgramGroupPage=yes
DisableWelcomePage=no
AllowNoIcons=yes
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
PrivilegesRequired=admin
OutputDir={#OutputDir}
OutputBaseFilename=DeskMate-v{#AppVersion}-windows-x64-setup
SetupIconFile=..\resources\AppIcon.ico
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
CloseApplications=yes
CloseApplicationsFilter=*.exe
RestartApplications=no
MinVersion=10.0.17763

[Languages]
Name: "chinesesimp"; MessagesFile: "compiler:Default.isl,ChineseSimplified.isl"

[Tasks]
Name: "installparsecvdd"; Description: "{cm:TaskInstallParsecVdd}"; GroupDescription: "{cm:TaskGroupDrivers}"
Name: "desktopicon"; Description: "{cm:TaskDesktopIcon}"; GroupDescription: "{cm:TaskGroupShortcuts}"
Name: "startmenuicon"; Description: "{cm:TaskStartMenuIcon}"; GroupDescription: "{cm:TaskGroupShortcuts}"
Name: "autostart"; Description: "{cm:TaskAutoStart}"; GroupDescription: "{cm:TaskGroupStartup}"; Flags: unchecked

[Files]
Source: "{#SourceDir}\{#MyAppExeName}"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourceDir}\README.txt"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourceDir}\drivers\*"; DestDir: "{app}\drivers"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{autoprograms}\{#MyAppUninstallName}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"; Tasks: startmenuicon
Name: "{autoprograms}\{#MyAppUninstallName}\卸载 {#MyAppName}"; Filename: "{uninstallexe}"; Tasks: startmenuicon
Name: "{autodesktop}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"; Tasks: desktopicon

[Registry]
Root: HKCU; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueType: string; ValueName: "DeskMate"; ValueData: """{app}\{#MyAppExeName}"""; Flags: uninsdeletevalue; Tasks: autostart

[Run]
Filename: "{app}\{#MyAppExeName}"; Description: "{cm:LaunchProgram,{#MyAppName}}"; Flags: nowait postinstall skipifsilent runasoriginaluser

[UninstallDelete]
Type: files; Name: "{app}\*.old"
Type: files; Name: "{app}\*.bak"

[Code]
const
  WM_QUERYENDSESSION = $0011;
  WM_ENDSESSION = $0016;

var
  ParsecVddDetectedAtStart: Boolean;
  ParsecTaskInitialized: Boolean;
  ShouldUninstallParsecVdd: Boolean;
  CachedParsecUninstaller: String;

function HasParsecEnumDeviceInHive(): Boolean;
var
  Subkeys: TArrayOfString;
  I: Integer;
  HwId: String;
  KeyPath: String;
begin
  Result := False;
  if RegGetSubkeyNames(HKLM, 'SYSTEM\CurrentControlSet\Enum\ROOT\DISPLAY', Subkeys) then
  begin
    for I := 0 to GetArrayLength(Subkeys) - 1 do
    begin
      KeyPath := 'SYSTEM\CurrentControlSet\Enum\ROOT\DISPLAY\' + Subkeys[I];
      HwId := '';
      if not RegQueryMultiStringValue(HKLM, KeyPath, 'HardwareID', HwId) then
        RegQueryStringValue(HKLM, KeyPath, 'HardwareID', HwId);
      if Pos('root\parsec\vda', Lowercase(HwId)) > 0 then
      begin
        Result := True;
        Exit;
      end;
    end;
  end;
end;

function FindParsecUninstallerInRoot(const RootKey: Integer; const UninstallPath: String): String;
var
  Subkeys: TArrayOfString;
  I: Integer;
  KeyPath, DisplayName, Uninst, QuietUninst: String;
begin
  Result := '';
  if not RegGetSubkeyNames(RootKey, UninstallPath, Subkeys) then
    Exit;
  for I := 0 to GetArrayLength(Subkeys) - 1 do
  begin
    KeyPath := UninstallPath + '\' + Subkeys[I];
    DisplayName := '';
    RegQueryStringValue(RootKey, KeyPath, 'DisplayName', DisplayName);
    if (Pos('parsec virtual display', Lowercase(DisplayName)) > 0) or
       (Pos('parsec vdd', Lowercase(DisplayName)) > 0) or
       (Pos('parsec virtual display', Lowercase(Subkeys[I])) > 0) then
    begin
      QuietUninst := '';
      Uninst := '';
      RegQueryStringValue(RootKey, KeyPath, 'QuietUninstallString', QuietUninst);
      RegQueryStringValue(RootKey, KeyPath, 'UninstallString', Uninst);
      if QuietUninst <> '' then
        Result := QuietUninst
      else if Uninst <> '' then
        Result := Uninst;
      if Result <> '' then
        Exit;
    end;
  end;
end;

function FindParsecVddUninstaller(): String;
begin
  Result := '';
  if IsWin64 then
  begin
    Result := FindParsecUninstallerInRoot(HKLM64, 'SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall');
    if Result <> '' then Exit;
    Result := FindParsecUninstallerInRoot(HKLM32, 'SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall');
    if Result <> '' then Exit;
  end
  else
  begin
    Result := FindParsecUninstallerInRoot(HKLM, 'SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall');
    if Result <> '' then Exit;
  end;
end;

function HasParsecRegistryState(): Boolean;
var
  Subkeys: TArrayOfString;
  I: Integer;
  VddPath: String;
begin
  Result := False;
  VddPath := 'SOFTWARE\Parsec\vdd';
  if IsWin64 then
  begin
    if RegKeyExists(HKLM64, VddPath) then
    begin
      { Ignore stale mode-slot-only keys if neither device node nor uninstaller exists,
        but detect driver-level values or populated keys combined with device/uninstaller. }
      if RegValueExists(HKLM64, VddPath, 'DisplayCount') or
         RegValueExists(HKLM64, VddPath, 'Version') or
         RegValueExists(HKLM64, VddPath, 'Enabled') then
      begin
        Result := True;
        Exit;
      end;
      if RegGetSubkeyNames(HKLM64, VddPath, Subkeys) then
      begin
        for I := 0 to GetArrayLength(Subkeys) - 1 do
        begin
          if (Lowercase(Subkeys[I]) = 'driver') or (Lowercase(Subkeys[I]) = 'install') then
          begin
            Result := True;
            Exit;
          end;
        end;
      end;
    end;
  end;
end;

function IsParsecVddInstalled(): Boolean;
begin
  Result := HasParsecEnumDeviceInHive() or
            (FindParsecVddUninstaller() <> '') or
            HasParsecRegistryState();
end;

procedure CloseRunningDeskMate();
var
  WndOink, WndLegacy: HWND;
  WaitCount: Integer;
  Rc: Integer;
begin
  WndOink := FindWindowByClassName('DeskMateStudioOinkMain');
  WndLegacy := FindWindowByClassName('DeskMateStudioMainWindow');
  if WndOink <> 0 then
  begin
    PostMessage(WndOink, WM_QUERYENDSESSION, 0, 0);
    PostMessage(WndOink, WM_ENDSESSION, 1, 0);
  end;
  if WndLegacy <> 0 then
  begin
    PostMessage(WndLegacy, WM_QUERYENDSESSION, 0, 0);
    PostMessage(WndLegacy, WM_ENDSESSION, 1, 0);
  end;
  if (WndOink <> 0) or (WndLegacy <> 0) then
  begin
    WaitCount := 0;
    while ((FindWindowByClassName('DeskMateStudioOinkMain') <> 0) or
           (FindWindowByClassName('DeskMateStudioMainWindow') <> 0)) and
          (WaitCount < 30) do
    begin
      Sleep(100);
      WaitCount := WaitCount + 1;
    end;
  end;
  { Fallback for headless mode or stuck process so file replacement/removal succeeds }
  Exec(ExpandConstant('{sys}\taskkill.exe'), '/F /IM 桌伴副屏.exe', '', SW_HIDE, ewWaitUntilTerminated, Rc);
  Exec(ExpandConstant('{sys}\taskkill.exe'), '/F /IM DeskMateHost.exe', '', SW_HIDE, ewWaitUntilTerminated, Rc);
  Sleep(250);
end;

function InitializeSetup(): Boolean;
begin
  ParsecVddDetectedAtStart := IsParsecVddInstalled();
  ParsecTaskInitialized := False;
  Result := True;
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
begin
  CloseRunningDeskMate();
  Result := '';
end;

procedure CurPageChanged(CurPageID: Integer);
var
  I: Integer;
  BaseCaption: String;
begin
  if (CurPageID = wpSelectTasks) and (not ParsecTaskInitialized) then
  begin
    ParsecTaskInitialized := True;
    if ParsecVddDetectedAtStart then
    begin
      BaseCaption := ExpandConstant('{cm:TaskInstallParsecVdd}');
      for I := 0 to WizardForm.TasksList.Items.Count - 1 do
      begin
        if WizardForm.TasksList.ItemCaption[I] = BaseCaption then
        begin
          WizardForm.TasksList.Checked[I] := False;
          WizardForm.TasksList.ItemCaption[I] :=
            BaseCaption + '（' + ExpandConstant('{cm:ParsecAlreadyInstalledTag}') + '）';
          Break;
        end;
      end;
    end;
  end;
end;

procedure InstallParsecVddIfSelected();
var
  SetupExe: String;
  ResultCode: Integer;
  WaitCount: Integer;
  Ready: Boolean;
  OldStatus: String;
begin
  if not WizardIsTaskSelected('installparsecvdd') then
    Exit;
  if WizardSilent and ParsecVddDetectedAtStart then
    Exit;

  SetupExe := ExpandConstant('{app}\drivers\parsec-vdd-0.45.0.0-setup.exe');
  if not FileExists(SetupExe) then
    Exit;

  OldStatus := WizardForm.StatusLabel.Caption;
  WizardForm.StatusLabel.Caption := ExpandConstant('{cm:InstallingParsecVdd}');
  ResultCode := -1;
  if not Exec(SetupExe, '/S', ExpandConstant('{app}\drivers'), SW_HIDE, ewWaitUntilTerminated, ResultCode) then
    ResultCode := -1;

  Ready := False;
  if ResultCode = 0 then
  begin
    WaitCount := 0;
    while WaitCount < 12 do
    begin
      if IsParsecVddInstalled() then
      begin
        Ready := True;
        Break;
      end;
      Sleep(500);
      WaitCount := WaitCount + 1;
    end;
  end;

  WizardForm.StatusLabel.Caption := OldStatus;

  if (ResultCode <> 0) or (not Ready) then
  begin
    if not WizardSilent then
    begin
      MsgBox(FmtMessage(ExpandConstant('{cm:ParsecInstallFailedWarning}'), [IntToStr(ResultCode)]),
             mbInformation, MB_OK);
    end;
  end;
end;

procedure ConfigureLanFirewallRules();
var
  NetshPath: String;
  ResultCode: Integer;
begin
  // Idempotent per-program inbound firewall rules for DeskMate LAN host channel.
  // profile=any ensures Tailscale / Wintun (often classified as Public) works
  // while scoping allowance strictly to the DeskMate executable.
  NetshPath := ExpandConstant('{sys}\netsh.exe');
  Exec(NetshPath, 'advfirewall firewall delete rule name="DeskMate LAN Control (TCP 19820)"', '', SW_HIDE, ewWaitUntilTerminated, ResultCode);
  Exec(NetshPath, ExpandConstant('advfirewall firewall add rule name="DeskMate LAN Control (TCP 19820)" dir=in action=allow program="{app}\{#MyAppExeName}" protocol=TCP localport=19820 profile=any enable=yes'), '', SW_HIDE, ewWaitUntilTerminated, ResultCode);
  Exec(NetshPath, 'advfirewall firewall delete rule name="DeskMate LAN Video (UDP 19821)"', '', SW_HIDE, ewWaitUntilTerminated, ResultCode);
  Exec(NetshPath, ExpandConstant('advfirewall firewall add rule name="DeskMate LAN Video (UDP 19821)" dir=in action=allow program="{app}\{#MyAppExeName}" protocol=UDP localport=19821 profile=any enable=yes'), '', SW_HIDE, ewWaitUntilTerminated, ResultCode);
  Exec(NetshPath, 'advfirewall firewall delete rule name="DeskMate LAN Discovery (UDP 19822)"', '', SW_HIDE, ewWaitUntilTerminated, ResultCode);
  Exec(NetshPath, ExpandConstant('advfirewall firewall add rule name="DeskMate LAN Discovery (UDP 19822)" dir=in action=allow program="{app}\{#MyAppExeName}" protocol=UDP localport=19822 profile=any enable=yes'), '', SW_HIDE, ewWaitUntilTerminated, ResultCode);
end;

procedure RemoveLanFirewallRules();
var
  NetshPath: String;
  ResultCode: Integer;
begin
  NetshPath := ExpandConstant('{sys}\netsh.exe');
  Exec(NetshPath, 'advfirewall firewall delete rule name="DeskMate LAN Control (TCP 19820)"', '', SW_HIDE, ewWaitUntilTerminated, ResultCode);
  Exec(NetshPath, 'advfirewall firewall delete rule name="DeskMate LAN Video (UDP 19821)"', '', SW_HIDE, ewWaitUntilTerminated, ResultCode);
  Exec(NetshPath, 'advfirewall firewall delete rule name="DeskMate LAN Discovery (UDP 19822)"', '', SW_HIDE, ewWaitUntilTerminated, ResultCode);
end;

procedure CurStepChanged(CurStep: TSetupStep);
begin
  if CurStep = ssPostInstall then
  begin
    InstallParsecVddIfSelected();
    ConfigureLanFirewallRules();
  end;
end;

function PromptUninstallParsecVdd(): Boolean;
var
  Form: TSetupForm;
  TitleLbl, DescLbl: TNewStaticText;
  CheckBox: TNewCheckBox;
  OkBtn, CancelBtn: TNewButton;
begin
  Result := False;
#if VER >= 0x06060000
  Form := CreateCustomForm(430, 185, True, True);
#else
  Form := CreateCustomForm();
#endif
  try
#if VER < 0x06060000
    Form.ClientWidth := ScaleX(430);
    Form.ClientHeight := ScaleY(185);
#endif
    Form.Caption := ExpandConstant('{cm:UninstallParsecTitle}');
    Form.Position := poScreenCenter;

    TitleLbl := TNewStaticText.Create(Form);
    TitleLbl.Parent := Form;
    TitleLbl.Left := ScaleX(20);
    TitleLbl.Top := ScaleY(16);
    TitleLbl.Width := ScaleX(390);
    TitleLbl.AutoSize := True;
    TitleLbl.WordWrap := True;
    TitleLbl.Caption := ExpandConstant('{cm:UninstallParsecHeader}');

    DescLbl := TNewStaticText.Create(Form);
    DescLbl.Parent := Form;
    DescLbl.Left := ScaleX(20);
    DescLbl.Top := ScaleY(46);
    DescLbl.Width := ScaleX(390);
    DescLbl.AutoSize := True;
    DescLbl.WordWrap := True;
    DescLbl.Caption := ExpandConstant('{cm:UninstallParsecDesc}');

    CheckBox := TNewCheckBox.Create(Form);
    CheckBox.Parent := Form;
    CheckBox.Left := ScaleX(20);
    CheckBox.Top := ScaleY(100);
    CheckBox.Width := ScaleX(390);
    CheckBox.Caption := ExpandConstant('{cm:UninstallParsecCheckbox}');
    CheckBox.Checked := False;

    OkBtn := TNewButton.Create(Form);
    OkBtn.Parent := Form;
    OkBtn.Caption := ExpandConstant('{cm:UninstallContinueBtn}');
    OkBtn.Left := ScaleX(224);
    OkBtn.Top := ScaleY(142);
    OkBtn.Width := ScaleX(90);
    OkBtn.Height := ScaleY(26);
    OkBtn.ModalResult := mrOk;
    OkBtn.Default := True;

    CancelBtn := TNewButton.Create(Form);
    CancelBtn.Parent := Form;
    CancelBtn.Caption := ExpandConstant('{cm:UninstallKeepOnlyBtn}');
    CancelBtn.Left := ScaleX(320);
    CancelBtn.Top := ScaleY(142);
    CancelBtn.Width := ScaleX(90);
    CancelBtn.Height := ScaleY(26);
    CancelBtn.ModalResult := mrCancel;
    CancelBtn.Cancel := True;

    if Form.ShowModal() = mrOk then
      Result := CheckBox.Checked;
  finally
    Form.Free();
  end;
end;

function ExtractUninstallerExecutable(const CmdLine: String): String;
var
  S: String;
  EndQuote: Integer;
begin
  S := Trim(CmdLine);
  if S = '' then
  begin
    Result := '';
    Exit;
  end;
  if S[1] = '"' then
  begin
    Delete(S, 1, 1);
    EndQuote := Pos('"', S);
    if EndQuote > 0 then
      Result := Copy(S, 1, EndQuote - 1)
    else
      Result := S;
  end
  else
  begin
    EndQuote := Pos('.exe', Lowercase(S));
    if EndQuote > 0 then
      Result := Copy(S, 1, EndQuote + 3)
    else
      Result := S;
  end;
end;

function IsStrictMsiProductCode(const Code: String): Boolean;
var
  I: Integer;
  Ch: Char;
begin
  Result := False;
  if Length(Code) <> 38 then
    Exit;
  if (Code[1] <> '{') or (Code[38] <> '}') then
    Exit;
  for I := 2 to 37 do
  begin
    if (I = 10) or (I = 15) or (I = 20) or (I = 25) then
    begin
      if Code[I] <> '-' then
        Exit;
    end
    else
    begin
      Ch := Code[I];
      if not (((Ch >= '0') and (Ch <= '9')) or
              ((Ch >= 'a') and (Ch <= 'f')) or
              ((Ch >= 'A') and (Ch <= 'F'))) then
        Exit;
    end;
  end;
  Result := True;
end;

function ExtractMsiProductCode(const CmdLine: String): String;
var
  Remainder: String;
  OpenPos: Integer;
  Candidate: String;
begin
  Result := '';
  if Pos('msiexec', Lowercase(CmdLine)) = 0 then
    Exit;
  Remainder := CmdLine;
  while Remainder <> '' do
  begin
    OpenPos := Pos('{', Remainder);
    if OpenPos = 0 then
      Exit;
    if OpenPos + 37 <= Length(Remainder) then
    begin
      Candidate := Copy(Remainder, OpenPos, 38);
      if IsStrictMsiProductCode(Candidate) then
      begin
        Result := Candidate;
        Exit;
      end;
    end;
    Delete(Remainder, 1, OpenPos);
  end;
end;

procedure RunParsecVddUninstallIfRequested();
var
  ExePath, ProductCode: String;
  Rc: Integer;
begin
  if (not ShouldUninstallParsecVdd) or (CachedParsecUninstaller = '') then
    Exit;
  ProductCode := ExtractMsiProductCode(CachedParsecUninstaller);
  if ProductCode <> '' then
  begin
    Exec(ExpandConstant('{sys}\msiexec.exe'), '/x ' + ProductCode + ' /qn /norestart', '', SW_HIDE, ewWaitUntilTerminated, Rc);
    Exit;
  end;
  ExePath := ExtractUninstallerExecutable(CachedParsecUninstaller);
  if (ExePath <> '') and (ExtractFileName(Lowercase(ExePath)) <> 'msiexec.exe') and FileExists(ExePath) then
  begin
    Exec(ExePath, '/S', ExtractFileDir(ExePath), SW_HIDE, ewWaitUntilTerminated, Rc);
  end;
end;

function InitializeUninstall(): Boolean;
begin
  ShouldUninstallParsecVdd := False;
  CachedParsecUninstaller := FindParsecVddUninstaller();
  Result := True;
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
begin
  if CurUninstallStep = usUninstall then
  begin
    CloseRunningDeskMate();
    if (not UninstallSilent) and (CachedParsecUninstaller <> '') then
    begin
      ShouldUninstallParsecVdd := PromptUninstallParsecVdd();
    end
    else if ExpandConstant('{param:UNINSTALLPARSEC|0}') = '1' then
    begin
      ShouldUninstallParsecVdd := True;
    end;
  end
  else if CurUninstallStep = usPostUninstall then
  begin
    { Always remove HKCU\Software\Microsoft\Windows\CurrentVersion\Run\DeskMate
      even if the user enabled launch-at-login later inside DeskMate Settings. }
    RegDeleteValue(HKCU, 'Software\Microsoft\Windows\CurrentVersion\Run', 'DeskMate');
    RemoveLanFirewallRules();
    RunParsecVddUninstallIfRequested();
  end;
end;
