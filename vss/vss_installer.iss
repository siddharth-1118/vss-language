; Inno Setup Script for VSS Programming Language 3.4.0-phase17-rc2

[Setup]
AppId={{C8E6497B-64D6-4E38-B937-2E891C807490}
AppName=VSS Programming Language
AppVersion=3.4.0-phase17-rc2
AppVerName=VSS Programming Language 3.4.0-phase17-rc2
AppPublisher=VSS Core Team & Vooka Sai Siddharth
AppPublisherURL=https://github.com/siddharth-1118/vss-language
AppSupportURL=https://github.com/siddharth-1118/vss-language/issues
AppUpdatesURL=https://github.com/siddharth-1118/vss-language/releases
DefaultDirName={autopf}\VSS
DefaultGroupName=VSS
DisableProgramGroupPage=yes
LicenseFile=..\LICENSE
OutputDir=dist
OutputBaseFilename=VSS-3.3.3-Setup
Compression=lzma2/ultra64
SolidCompression=yes
WizardStyle=modern
ChangesEnvironment=yes

[Files]
Source: "vss.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "stdlib\*"; DestDir: "{app}\stdlib"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "examples\*"; DestDir: "{app}\examples"; Flags: ignoreversion recursesubdirs createallsubdirs

[Registry]
Root: HKLM; Subkey: "SYSTEM\CurrentControlSet\Control\Session Manager\Environment"; \
    ValueType: expandsz; ValueName: "Path"; ValueData: "{olddata};{app}"; \
    Check: NeedsAddPath(ExpandConstant('{app}'))

[Code]
function NeedsAddPath(Param: string): boolean;
var
  OrigPath: string;
begin
  if not RegQueryStringValue(HKEY_LOCAL_MACHINE,
    'SYSTEM\CurrentControlSet\Control\Session Manager\Environment',
    'Path', OrigPath)
  then begin
    Result := True;
    exit;
  end;
  Result := Pos(';' + UpperCase(Param) + ';', ';' + UpperCase(OrigPath) + ';') = 0;
  if Result then
    Result := Pos(';' + UpperCase(Param), ';' + UpperCase(OrigPath)) = 0;
end;
