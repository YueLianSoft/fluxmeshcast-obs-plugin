#define Version GetFileVersion("..\build\Release\fluxmeshcast-obs.dll")
[Setup]
AppId=YueLianSoft.FluxMeshCast.OBS
AppName=FluxMeshCast OBS Plugin
AppVersion={#Version}
DefaultDirName={commonappdata}\obs-studio\plugins\fluxmeshcast-obs
DisableDirPage=yes
DisableProgramGroupPage=yes
UsePreviousAppDir=no
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
PrivilegesRequired=admin
OutputDir=..\build\dist
OutputBaseFilename=fluxmeshcast-obs-setup-x64
CloseApplications=no
UninstallFilesDir={autopf}\FluxMeshCast OBS Plugin
Compression=lzma2

[Files]
Source: "..\build\Release\fluxmeshcast-obs.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\build\Release\fluxmeshcast-obs.dll"; DestDir: "{app}\bin\64bit"; Flags: ignoreversion
Source: "..\LICENSE"; DestDir: "{app}"

[Code]
function InitializeSetup(): Boolean;
var
  Locator, Services, Processes: Variant;
begin
  Locator := CreateOleObject('WbemScripting.SWbemLocator');
  Services := Locator.ConnectServer('.', 'root\CIMV2');
  Processes := Services.ExecQuery('SELECT Name FROM Win32_Process WHERE Name="obs64.exe"');
  Result := Processes.Count = 0;
  if not Result then
    SuppressibleMsgBox('Exit OBS Studio before installing the plugin.', mbError, MB_OK, IDOK);
end;
