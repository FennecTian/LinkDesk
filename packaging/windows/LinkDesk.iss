; AppId is shared by all per-user x64 releases. The user profile lives outside {app}.
[Setup]
AppId=LinkDesk
AppName=LinkDesk
AppVersion={#ReleaseVersion}
AppPublisher=LinkDesk
VersionInfoVersion={#ReleaseVersion}
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
DefaultDirName={code:DefaultDirectory}
DisableDirPage=no
DefaultGroupName=LinkDesk
DisableProgramGroupPage=yes
DirExistsWarning=no
UsePreviousAppDir=yes
UninstallDisplayName=LinkDesk
UninstallDisplayIcon={app}\LinkDesk.exe
SetupIconFile={#BrandIcon}
WizardStyle=modern
SetupMutex=LinkDesk.PerUserSetup
CloseApplications=no
RestartApplications=no
Compression=lzma2/normal
SolidCompression=yes
OutputDir={#BuildOutput}
OutputBaseFilename=LinkDesk-{#ReleaseVersion}-windows-x64-setup

[Languages]
Name: "en"; MessagesFile: "compiler:Default.isl"
Name: "zh"; MessagesFile: "languages\ChineseSimplified.isl"
Name: "zhTW"; MessagesFile: "languages\ChineseTraditional.isl"
Name: "ja"; MessagesFile: "compiler:Languages\Japanese.isl"

[CustomMessages]
en.InUse=LinkDesk is using files in %1. Finish your transfers and choose Exit from the LinkDesk tray menu, or stop the headless instance, then retry.
zh.InUse=LinkDesk 正在使用 %1 中的文件。请先完成传输，从托盘菜单退出 LinkDesk 或停止无头实例，然后重试。
zhTW.InUse=LinkDesk 正在使用 %1 中的檔案。請先完成傳輸，從系統匣選單結束 LinkDesk 或停止無頭執行個體，再重試。
ja.InUse=LinkDesk が %1 のファイルを使用しています。転送が終わったらトレイから LinkDesk を終了するか、ヘッドレスプロセスを停止し、再試行してください。
en.Newer=A newer LinkDesk version is already installed in %1. Use its installer to repair it.
zh.Newer=%1 已安装更高版本的 LinkDesk。请使用该版本的安装包进行修复。
zhTW.Newer=%1 已安裝較新版本的 LinkDesk。請使用該版本的安裝程式進行修復。
ja.Newer=%1 に新しい LinkDesk が既にインストールされています。修復にはそのバージョンのインストーラーを使用してください。
en.Existing=Select an existing LinkDesk installation to upgrade: %1
zh.Existing=请选择要升级的已有 LinkDesk 安装目录：%1
zhTW.Existing=請選擇要升級的現有 LinkDesk 安裝目錄：%1
ja.Existing=更新する既存の LinkDesk インストール先を選択してください：%1

[Files]
Source: "{#Payload}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{group}\LinkDesk"; Filename: "{app}\LinkDesk.exe"; WorkingDir: "{app}"; IconFilename: "{app}\LinkDesk.exe"

[Code]
const
  UninstallBase = 'Software\Microsoft\Windows\CurrentVersion\Uninstall\';
  Maintenance = 'LinkDeskMaintenance';

var
  LiveDirs: TStringList;
  StableDir: String;
  HadMaintenance: Boolean;

function CreateFileForProbe(Name: String; Access, Share: Cardinal; Security: LongInt;
    Creation, Flags: Cardinal; Template: LongInt): THandle;
  external 'CreateFileW@kernel32.dll stdcall';
function CloseProbe(Handle: THandle): Boolean;
  external 'CloseHandle@kernel32.dll stdcall';
function FileAttributes(Name: String): Cardinal;
  external 'GetFileAttributesW@kernel32.dll stdcall';

function NormalDir(Value: String): String;
begin
  StringChangeEx(Value, '/', '\', True);
  Result := RemoveBackslashUnlessRoot(Trim(Value));
end;

function IsLegacy(Key: String; var Dir, Version: String): Boolean;
var
  Name, Publisher, Command: String;
begin
  Result := RegQueryStringValue(HKCU64, Key, 'DisplayName', Name) and (Name = 'LinkDesk')
    and RegQueryStringValue(HKCU64, Key, 'Publisher', Publisher) and (Publisher = 'LinkDesk')
    and RegQueryStringValue(HKCU64, Key, 'InstallLocation', Dir)
    and RegQueryStringValue(HKCU64, Key, 'DisplayVersion', Version)
    and RegQueryStringValue(HKCU64, Key, 'UninstallString', Command);
  if not Result then exit;
  Dir := NormalDir(Dir);
  StringChangeEx(Command, '/', '\', True);
  Result := (Length(Dir) > 3) and (ExtractFileDrive(Dir) <> '')
    and (CompareText(Trim(Command), '"' + AddBackslash(Dir) + Maintenance + '.exe" --start-uninstaller') = 0);
end;

function LegacyPresent(Dir: String): Boolean;
begin
  Result := FileExists(AddBackslash(Dir) + Maintenance + '.exe') or FileExists(AddBackslash(Dir) + 'LinkDesk.exe');
end;

function InitializeSetup: Boolean;
var
  Keys: TArrayOfString;
  I: Integer;
  Dir, Version: String;
begin
  LiveDirs := TStringList.Create;
  LiveDirs.Sorted := True;
  RegQueryStringValue(HKCU64, UninstallBase + 'LinkDesk_is1', 'InstallLocation', StableDir);
  StableDir := NormalDir(StableDir);
  if RegGetSubkeyNames(HKCU64, UninstallBase, Keys) then
    for I := 0 to GetArrayLength(Keys) - 1 do
      if IsLegacy(UninstallBase + Keys[I], Dir, Version) and LegacyPresent(Dir) and (LiveDirs.IndexOf(Dir) < 0) then
        LiveDirs.Add(Dir);
  Result := True;
end;

function DefaultDirectory(Param: String): String;
begin
  if StableDir <> '' then Result := StableDir
  else if LiveDirs.Count > 0 then Result := LiveDirs[0]
  else Result := ExpandConstant('{localappdata}\Programs\LinkDesk');
end;

// Windows rejects write access to a mapped executable image. The probe writes no data.
function FileAvailable(FileName: String): Boolean;
var
  Handle: THandle;
begin
  Result := True;
  if not FileExists(FileName) then exit;
  Handle := CreateFileForProbe(FileName, $40000000, 7, 0, 3, 0, 0);
  Result := Handle <> THandle(-1);
  if Result then CloseProbe(Handle);
end;

function AvailabilityMessage(Dir: String): String;
begin
  Result := '';
  if not FileAvailable(AddBackslash(Dir) + 'LinkDesk.exe')
    or not FileAvailable(AddBackslash(Dir) + 'Qt6Core.dll')
    or not FileAvailable(AddBackslash(Dir) + Maintenance + '.exe') then
    Result := FmtMessage(CustomMessage('InUse'), [Dir]);
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  Keys: TArrayOfString;
  I: Integer;
  Dir, LegacyDir, Version, Requested: String;
  Current, Candidate: Int64;
begin
  Dir := NormalDir(WizardDirValue);
  if (StableDir <> '') and (CompareText(Dir, StableDir) <> 0) then begin
    Result := FmtMessage(CustomMessage('Existing'), [StableDir]); exit;
  end;
  Requested := ExpandConstant('{param:DIR|}');
  if (StableDir = '') and (LiveDirs.Count > 0) and ((LiveDirs.IndexOf(Dir) < 0)
    or (WizardSilent and (LiveDirs.Count > 1) and (Requested = ''))) then begin
    Result := FmtMessage(CustomMessage('Existing'), [LiveDirs.Text]); exit;
  end;
  repeat
    Result := AvailabilityMessage(Dir);
    if Result = '' then break;
    Log(Result);
    if WizardSilent then exit;
    if MsgBox(Result, mbInformation, MB_RETRYCANCEL) <> IDRETRY then exit;
  until False;
  HadMaintenance := False;
  StrToVersion('{#ReleaseVersion}', Candidate);
  if GetPackedVersion(AddBackslash(Dir) + 'LinkDesk.exe', Current) and (ComparePackedVersion(Current, Candidate) > 0) then begin
    Result := FmtMessage(CustomMessage('Newer'), [Dir]); exit;
  end;
  if RegQueryStringValue(HKCU64, UninstallBase + 'LinkDesk_is1', 'DisplayVersion', Version)
    and StrToVersion(Version, Current) and (ComparePackedVersion(Current, Candidate) > 0) then begin
    Result := FmtMessage(CustomMessage('Newer'), [Dir]); exit;
  end;
  if RegGetSubkeyNames(HKCU64, UninstallBase, Keys) then
    for I := 0 to GetArrayLength(Keys) - 1 do
      if IsLegacy(UninstallBase + Keys[I], LegacyDir, Version) and (CompareText(Dir, LegacyDir) = 0) then begin
        if StrToVersion(Version, Current) then begin
          if LegacyPresent(Dir) and (ComparePackedVersion(Current, Candidate) > 0) then begin
            Result := FmtMessage(CustomMessage('Newer'), [Dir]); exit;
          end;
        end;
        HadMaintenance := FileExists(AddBackslash(Dir) + Maintenance + '.exe');
      end;
end;

function InitializeUninstall: Boolean;
var
  Reason: String;
begin
  repeat
    Reason := AvailabilityMessage(ExpandConstant('{app}'));
    Result := Reason = '';
    if Result then exit;
    Log(Reason);
    if UninstallSilent then exit;
  until MsgBox(Reason, mbInformation, MB_RETRYCANCEL) <> IDRETRY;
end;

procedure CleanLegacyFiles(Dir, Version: String);
var
  ResourceDir, Archives, Archive: String;
  Packed: Int64;
  I: Integer;
begin
  if (FileAttributes(Dir) and $400) <> 0 then exit;
  Dir := AddBackslash(Dir);
  if HadMaintenance then begin
    DeleteFile(Dir + Maintenance + '.exe');
    DeleteFile(Dir + Maintenance + '.dat');
    DeleteFile(Dir + Maintenance + '.ini');
    DeleteFile(Dir + 'components.xml');
    DeleteFile(Dir + 'network.xml');
    DeleteFile(Dir + 'InstallationLog.txt');
    if (FileAttributes(Dir + 'licenses') and $400) = 0 then
      DeleteFile(Dir + 'licenses\Qt-Installer-Framework.txt');
  end;
  ResourceDir := Dir + 'installerResources\com.linkdesk.windows';
  if not StrToVersion(Version, Packed) or (VersionToStr(Packed) <> Version + '.0')
    or ((FileAttributes(Dir + 'installerResources') and $400) <> 0)
    or ((FileAttributes(ResourceDir) and $400) <> 0) then exit;
  Archives := 'content generic iconengines imageformats licenses networkinformation platforms qml sqldrivers styles tls translations validation ';
  while Archives <> '' do begin
    I := Pos(' ', Archives);
    Archive := Copy(Archives, 1, I - 1);
    Delete(Archives, 1, I);
    DeleteFile(AddBackslash(ResourceDir) + Version + Archive + '.txt');
  end;
  RemoveDir(ResourceDir);
  RemoveDir(Dir + 'installerResources');
end;

procedure CurStepChanged(CurStep: TSetupStep);
var
  Keys: TArrayOfString;
  Key, Target, Dir, Version: String;
  I: Integer;
begin
  if CurStep <> ssDone then exit;
  Target := NormalDir(ExpandConstant('{app}'));
  if not RegGetSubkeyNames(HKCU64, UninstallBase, Keys) then exit;
  for I := 0 to GetArrayLength(Keys) - 1 do begin
    Key := UninstallBase + Keys[I];
    if IsLegacy(Key, Dir, Version) and (CompareText(Target, Dir) = 0) then begin
      CleanLegacyFiles(Target, Version);
      Log('Removing superseded LinkDesk maintenance registration: ' + Key);
      if not RegDeleteKeyIncludingSubkeys(HKCU64, Key) then
        Log('Could not remove old registration: ' + Key);
    end;
  end;
end;
