; Taskbar SysMon installer script (Inno Setup 6+)
#define AppVer "0.1.8"
#define AppVerNumeric "0.1.8.0"
#define AppName "Taskbar SysMon"
#define AppPublisher "newclear-ui"
#define AppURL "https://github.com/newclear-ui/taskbar-sysmon"

[Setup]
AppId={{F7FB6AFD-662B-4320-AC97-E74B8F68F704}
AppName={#AppName}
AppVersion={#AppVer}
AppVerName={#AppName} {#AppVer}
AppPublisher={#AppPublisher}
AppPublisherURL={#AppURL}
AppSupportURL={#AppURL}
AppUpdatesURL={#AppURL}/releases
VersionInfoVersion={#AppVerNumeric}
VersionInfoCompany={#AppPublisher}
VersionInfoDescription={#AppName} Setup
VersionInfoProductName={#AppName}
DefaultDirName={autopf}\TaskbarSysMon
DefaultGroupName={#AppName}
DisableDirPage=no
DisableProgramGroupPage=yes
PrivilegesRequired=admin
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
OutputDir=..\dist
OutputBaseFilename=TaskbarSysMon-Setup-{#AppVer}
SetupIconFile=..\native\agent\app.ico
UninstallDisplayIcon={app}\TaskbarSysMonV2Agent.exe
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
ShowLanguageDialog=auto
InfoBeforeFile=InfoBefore.txt

[Languages]
Name: "korean"; MessagesFile: "compiler:Languages\Korean.isl"
Name: "english"; MessagesFile: "compiler:Default.isl"

[CustomMessages]
english.PrepareStatus=Stopping existing components...
korean.PrepareStatus=기존 구성 요소를 정리하는 중...
english.RestartExplorer=Restarting taskbar (explorer)...
korean.RestartExplorer=작업표시줄(explorer)을 다시 시작하는 중...
english.InstallingService=Setting up sensor service...
korean.InstallingService=센서 서비스 설정 중...
english.LaunchApp=Start Taskbar SysMon
korean.LaunchApp=Taskbar SysMon 시작
english.AdditionalIcons=Additional icons:
korean.AdditionalIcons=추가 아이콘:
english.CreateStartMenu=Create Start Menu shortcuts
korean.CreateStartMenu=시작 메뉴 바로가기 만들기
english.CreateDesktopIcon=Create a desktop shortcut
korean.CreateDesktopIcon=바탕화면 바로가기 만들기

[Tasks]
Name: "startmenu"; Description: "{cm:CreateStartMenu}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: checkedonce
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: checkedonce

[Files]
Source: "runtime.ps1"; Flags: dontcopy noencryption
Source: "restart-explorer.ps1"; Flags: dontcopy noencryption
Source: "..\native\build\Release\TaskbarSysMonV2Agent.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\native\build\Release\TaskbarSysMonV2Bootstrap.dll"; DestDir: "{app}"; Flags: ignoreversion restartreplace
Source: "..\native\build\Release\TaskbarSysMonV2Widget.dll"; DestDir: "{app}"; Flags: ignoreversion restartreplace
Source: "..\service\build\Release\TaskbarSysMonSvc.exe"; DestDir: "{app}"; Flags: ignoreversion restartreplace
Source: "..\native\build\Release\TaskbarSysMonPluginSample.exe"; DestDir: "{app}\plugins"; Flags: ignoreversion
Source: "..\native\build\Release\TaskbarSysMonPluginMouseBattery.exe"; DestDir: "{app}\plugins"; Flags: ignoreversion
Source: "..\native\build\Release\TaskbarSysMonPluginDiskIO.exe"; DestDir: "{app}\plugins"; Flags: ignoreversion
Source: "..\native\build\Release\TaskbarSysMonPluginNetworkIO.exe"; DestDir: "{app}\plugins"; Flags: ignoreversion
Source: "..\native\plugins\disk.ini"; DestDir: "{app}\plugins"; Flags: ignoreversion
Source: "..\native\plugins\mouse.ini"; DestDir: "{app}\plugins"; Flags: ignoreversion
Source: "..\native\plugins\disk_io.ini"; DestDir: "{app}\plugins"; Flags: ignoreversion
Source: "..\native\plugins\network_io.ini"; DestDir: "{app}\plugins"; Flags: ignoreversion
Source: "..\service\modules\AMDFamily17.bin"; DestDir: "{app}\modules"; Flags: ignoreversion
Source: "..\service\modules\IntelMSR.bin"; DestDir: "{app}\modules"; Flags: ignoreversion
Source: "..\service\modules\LpcIO.bin"; DestDir: "{app}\modules"; Flags: ignoreversion
Source: "..\service\modules\LpcThinkpadEC.bin"; DestDir: "{app}\modules"; Flags: ignoreversion
Source: "..\service\modules\LpcACPIEC.bin"; DestDir: "{app}\modules"; Flags: ignoreversion
Source: "..\service\modules\DellSMM.bin"; DestDir: "{app}\modules"; Flags: ignoreversion
Source: "..\service\modules\COPYING"; DestDir: "{app}\modules"; Flags: ignoreversion
Source: "vendor\PawnIO_setup.exe"; DestDir: "{app}\redist"; Flags: ignoreversion
Source: "licenses\PawnIO-GPL-2.0.txt"; DestDir: "{app}\redist"; Flags: ignoreversion
Source: "licenses\Intel-IGCL-License.txt"; DestDir: "{app}\redist"; Flags: ignoreversion
Source: "licenses\THIRD-PARTY-NOTICES.txt"; DestDir: "{app}\redist"; Flags: ignoreversion
Source: "runtime.ps1"; DestDir: "{app}\tools"; Flags: ignoreversion
Source: "..\native\set-settings.ps1"; DestDir: "{app}\tools"; Flags: ignoreversion

[Icons]
Name: "{group}\Taskbar SysMon"; Filename: "{app}\TaskbarSysMonV2Agent.exe"; Tasks: startmenu
Name: "{group}\Taskbar SysMon Settings"; Filename: "{app}\TaskbarSysMonV2Agent.exe"; Parameters: "settings"; Tasks: startmenu
Name: "{group}\Uninstall Taskbar SysMon"; Filename: "{uninstallexe}"; Tasks: startmenu
Name: "{autodesktop}\Taskbar SysMon"; Filename: "{app}\TaskbarSysMonV2Agent.exe"; Tasks: desktopicon

[Registry]
Root: HKCU; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueType: string; ValueName: "TaskbarSysMonV2Agent"; ValueData: """{app}\TaskbarSysMonV2Agent.exe"" run"; Flags: uninsdeletevalue

[Run]
Filename: "{sys}\WindowsPowerShell\v1.0\powershell.exe"; Parameters: "-NoProfile -ExecutionPolicy Bypass -File ""{tmp}\runtime.ps1"" -Action install -InstallDir ""{app}"""; StatusMsg: "{cm:InstallingService}"; Flags: runhidden waituntilterminated logoutput
Filename: "{app}\TaskbarSysMonV2Agent.exe"; Parameters: "run"; Description: "{cm:LaunchApp}"; Flags: nowait runasoriginaluser

[UninstallRun]
Filename: "{sys}\WindowsPowerShell\v1.0\powershell.exe"; Parameters: "-NoProfile -ExecutionPolicy Bypass -File ""{app}\tools\runtime.ps1"" -Action uninstall -InstallDir ""{app}"""; Flags: runhidden waituntilterminated; RunOnceId: "TaskbarSysMonUninstall"

[Code]
function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  ResultCode: Integer;
  RuntimePath, RestartPath: String;
begin
  Result := '';
  ExtractTemporaryFile('runtime.ps1');
  ExtractTemporaryFile('restart-explorer.ps1');
  RuntimePath := ExpandConstant('{tmp}\runtime.ps1');
  RestartPath := ExpandConstant('{tmp}\restart-explorer.ps1');
  WizardForm.StatusLabel.Caption := CustomMessage('PrepareStatus');
  if not Exec(ExpandConstant('{sys}\WindowsPowerShell\v1.0\powershell.exe'),
              '-NoProfile -ExecutionPolicy Bypass -File "' + RuntimePath + '" -Action prepare',
              ExpandConstant('{tmp}'), SW_HIDE, ewWaitUntilTerminated, ResultCode) then
  begin
    Result := 'Failed to start preparation script.';
    exit;
  end;
  Log('prepare exit=' + IntToStr(ResultCode));
  if ResultCode = 10 then
  begin
    WizardForm.StatusLabel.Caption := CustomMessage('RestartExplorer');
    if not ExecAsOriginalUser(ExpandConstant('{sys}\WindowsPowerShell\v1.0\powershell.exe'),
      '-NoProfile -ExecutionPolicy Bypass -File "' + RestartPath + '"',
      ExpandConstant('{tmp}'), SW_HIDE, ewWaitUntilTerminated, ResultCode) then
      Log('restart-explorer launch failed')
    else
      Log('restart-explorer exit=' + IntToStr(ResultCode));
  end
  else if ResultCode <> 0 then
  begin
    Result := 'Failed to prepare installation (exit ' + IntToStr(ResultCode) + '). See C:\ProgramData\TaskbarSysMon\install.log';
    exit;
  end;
end;

