#ifndef MyAppVersion
  #define MyAppVersion "0.8.0"
#endif
#ifndef ProjectRoot
  #define ProjectRoot ".."
#endif
#ifndef BuildDir
  #define BuildDir "..\build\release"
#endif

[Setup]
AppId={{8E6F52B9-4D8C-4A3F-9C7B-2E510A94D8F1}
AppName=MSI App Mirror
AppVersion={#MyAppVersion}
AppVerName=MSI App Mirror {#MyAppVersion}
AppPublisher=MSI App Mirror
DefaultDirName={autopf}\MSI App Mirror
DefaultGroupName=MSI App Mirror
DisableProgramGroupPage=auto
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog commandline
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
OutputDir={#ProjectRoot}\build\installer
OutputBaseFilename=MSIAppMirror-Setup-{#MyAppVersion}-x64
SetupIconFile={#ProjectRoot}\resources\app.ico
UninstallDisplayIcon={app}\MSIAppMirror.exe
UninstallDisplayName=MSI App Mirror
Compression=lzma2/ultra64
SolidCompression=yes
WizardStyle=modern
CloseApplications=yes
RestartApplications=no
VersionInfoVersion={#MyAppVersion}.0

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

[Files]
Source: "{#BuildDir}\MSIAppMirror.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#BuildDir}\WebView2Loader.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#BuildDir}\scrcpy-server"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#ProjectRoot}\ui\*"; DestDir: "{app}\ui"; Excludes: "app_icons\*"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "{#ProjectRoot}\resources\*"; DestDir: "{app}\resources"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "{#ProjectRoot}\server\*"; DestDir: "{app}\server"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{autoprograms}\MSI App Mirror\MSI App Mirror"; Filename: "{app}\MSIAppMirror.exe"; IconFilename: "{app}\resources\app.ico"
Name: "{autoprograms}\MSI App Mirror\Uninstall MSI App Mirror"; Filename: "{uninstallexe}"
Name: "{autodesktop}\MSI App Mirror"; Filename: "{app}\MSIAppMirror.exe"; IconFilename: "{app}\resources\app.ico"; Tasks: desktopicon

[Run]
Filename: "{app}\MSIAppMirror.exe"; Description: "{cm:LaunchProgram,MSI App Mirror}"; Flags: nowait postinstall skipifsilent

[UninstallRun]
Filename: "{app}\platform-tools\adb.exe"; Parameters: "kill-server"; Flags: runhidden skipifdoesntexist; RunOnceId: "KillAdbServer"
Filename: "taskkill.exe"; Parameters: "/F /IM MSIAppMirror.exe"; Flags: runhidden; RunOnceId: "KillApp"

[UninstallDelete]
Type: filesandordirs; Name: "{app}\platform-tools"
Type: filesandordirs; Name: "{app}\config"
Type: filesandordirs; Name: "{app}\captures"
Type: filesandordirs; Name: "{app}\webview2_data"
Type: filesandordirs; Name: "{app}\ui"
Type: filesandordirs; Name: "{app}\resources"
Type: filesandordirs; Name: "{app}\server"
Type: files; Name: "{app}\startup_diag.log"
Type: filesandordirs; Name: "{localappdata}\MSIAppMirror"
Type: dirifempty; Name: "{app}"

[Code]
var
  DownloadPage: TDownloadWizardPage;
  NeedVCRedist: Boolean;
  NeedWebView2: Boolean;
  NeedAdb: Boolean;

function IsVCRedistInstalled(): Boolean;
var
  InstalledVal: Cardinal;
  BldVal: Cardinal;
begin
  Result := False;
  if RegQueryDWordValue(HKLM, 'SOFTWARE\Microsoft\VisualStudio\14.0\VC\Runtimes\x64', 'Installed', InstalledVal) then
  begin
    if InstalledVal = 1 then
    begin
      if RegQueryDWordValue(HKLM, 'SOFTWARE\Microsoft\VisualStudio\14.0\VC\Runtimes\x64', 'Bld', BldVal) then
      begin
        if BldVal >= 30000 then
          Result := True;
      end;
    end;
  end;
  if not Result then
    Result := FileExists(ExpandConstant('{sys}\vcruntime140_1.dll'));
end;

function HasWebView2Key(RootKey: Integer; const SubKey: String): Boolean;
var
  Pv: String;
begin
  Result := False;
  if RegQueryStringValue(RootKey, SubKey, 'pv', Pv) then
  begin
    if (Pv <> '') and (Pv <> '0.0.0.0') then
      Result := True;
  end;
end;

function IsWebView2Installed(): Boolean;
var
  WebView2Guid: String;
begin
  WebView2Guid := '{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}';
  Result :=
    HasWebView2Key(HKLM, 'SOFTWARE\WOW6432Node\Microsoft\EdgeUpdate\Clients\' + WebView2Guid) or
    HasWebView2Key(HKLM, 'SOFTWARE\Microsoft\EdgeUpdate\Clients\' + WebView2Guid) or
    HasWebView2Key(HKCU, 'SOFTWARE\Microsoft\EdgeUpdate\Clients\' + WebView2Guid);
end;

function IsAdbInstalled(): Boolean;
var
  EnvDir: String;
begin
  Result := False;
  if FileExists(ExpandConstant('{app}\platform-tools\adb.exe')) or
     FileExists(ExpandConstant('{app}\adb.exe')) or
     FileExists(ExpandConstant('{localappdata}\MSIAppMirror\platform-tools\adb.exe')) or
     FileExists(ExpandConstant('{localappdata}\Android\Sdk\platform-tools\adb.exe')) or
     FileExists('C:\Program Files\BlueStacks_msi5\HD-Adb.exe') then
  begin
    Result := True;
    Exit;
  end;

  EnvDir := GetEnv('ANDROID_HOME');
  if (EnvDir <> '') and FileExists(AddBackslash(EnvDir) + 'platform-tools\adb.exe') then
  begin
    Result := True;
    Exit;
  end;

  EnvDir := GetEnv('ANDROID_SDK_ROOT');
  if (EnvDir <> '') and FileExists(AddBackslash(EnvDir) + 'platform-tools\adb.exe') then
  begin
    Result := True;
    Exit;
  end;

  if FileSearch('adb.exe', GetEnv('PATH')) <> '' then
    Result := True;
end;

function OnDownloadProgress(const Url, FileName: String; const Progress, ProgressMax: Int64): Boolean;
begin
  if Progress = ProgressMax then
    Log(Format('Successfully downloaded %s to %s', [Url, FileName]));
  Result := True;
end;

procedure InitializeWizard();
begin
  DownloadPage := CreateDownloadPage(SetupMessage(msgWizardPreparing), SetupMessage(msgPreparingDesc), @OnDownloadProgress);
end;

function NextButtonClick(CurPageID: Integer): Boolean;
begin
  Result := True;
  if CurPageID = wpReady then
  begin
    NeedVCRedist := not IsVCRedistInstalled();
    NeedWebView2 := not IsWebView2Installed();
    NeedAdb := not IsAdbInstalled();

    if NeedVCRedist or NeedWebView2 or NeedAdb then
    begin
      DownloadPage.Clear;
      if NeedVCRedist then
        DownloadPage.Add('https://aka.ms/vs/17/release/vc_redist.x64.exe', 'vc_redist.x64.exe', '');
      if NeedWebView2 then
        DownloadPage.Add('https://go.microsoft.com/fwlink/p/?LinkId=2124703', 'MicrosoftEdgeWebview2Setup.exe', '');
      if NeedAdb then
        DownloadPage.Add('https://dl.google.com/android/repository/platform-tools-latest-windows.zip', 'platform-tools.zip', '');

      DownloadPage.Show;
      try
        try
          DownloadPage.Download;
        except
          if DownloadPage.AbortedByUser then
            Log('Dependency download aborted by user.')
          else
            SuppressibleMsgBox(AddPeriod(GetExceptionMessage), mbError, MB_OK, IDOK);
          Result := False;
        end;
      finally
        DownloadPage.Hide;
      end;
    end;
  end;
end;

procedure CurStepChanged(CurStep: TSetupStep);
var
  ResultCode: Integer;
  PsCmd: String;
begin
  if CurStep = ssPostInstall then
  begin
    if NeedVCRedist and FileExists(ExpandConstant('{tmp}\vc_redist.x64.exe')) then
    begin
      WizardForm.StatusLabel.Caption := 'Installing Microsoft Visual C++ Redistributable (x64)...';
      Exec(ExpandConstant('{tmp}\vc_redist.x64.exe'), '/install /quiet /norestart', '', SW_HIDE, ewWaitUntilTerminated, ResultCode);
    end;

    if NeedWebView2 and FileExists(ExpandConstant('{tmp}\MicrosoftEdgeWebview2Setup.exe')) then
    begin
      WizardForm.StatusLabel.Caption := 'Installing Microsoft Edge WebView2 Runtime...';
      Exec(ExpandConstant('{tmp}\MicrosoftEdgeWebview2Setup.exe'), '/silent /install', '', SW_HIDE, ewWaitUntilTerminated, ResultCode);
    end;

    if NeedAdb and FileExists(ExpandConstant('{tmp}\platform-tools.zip')) then
    begin
      WizardForm.StatusLabel.Caption := 'Extracting Android Platform-Tools (ADB)...';
      PsCmd := Format(
        '-NoProfile -ExecutionPolicy Bypass -Command "Expand-Archive -Path ''%s'' -DestinationPath ''%s'' -Force; New-Item -ItemType Directory -Path ''%s'' -Force | Out-Null; Copy-Item ''%s\platform-tools\adb.exe'',''%s\platform-tools\AdbWinApi.dll'',''%s\platform-tools\AdbWinUsbApi.dll'' -Destination ''%s'' -Force"', [
          ExpandConstant('{tmp}\platform-tools.zip'),
          ExpandConstant('{tmp}\pt_extract'),
          ExpandConstant('{app}\platform-tools'),
          ExpandConstant('{tmp}\pt_extract'),
          ExpandConstant('{tmp}\pt_extract'),
          ExpandConstant('{tmp}\pt_extract'),
          ExpandConstant('{app}\platform-tools')
        ]);
      Exec('powershell.exe', PsCmd, '', SW_HIDE, ewWaitUntilTerminated, ResultCode);
    end;
  end;
end;
