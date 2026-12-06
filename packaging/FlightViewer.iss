#ifndef AppVersion
  #error Specify /DAppVersion=x.y.z
#endif
#define VerbKey "Software\Classes\SystemFileAssociations\.bin\shell\ArduPilotFlightViewer"
#define EdgeKey "Software\Microsoft\EdgeUpdate\Clients\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}"

[Setup]
AppId={{02D56D01-2AA3-487A-8C54-1BFC33E2CDDA}
AppName=ArduPilot Flight Viewer
AppVersion={#AppVersion}
VersionInfoVersion={#AppVersion}
AppPublisher=ArduPilot Flight Viewer project
AppPublisherURL=https://github.com/aero-oli/Flight-Viewer
DefaultDirName={localappdata}\Programs\ArduPilot Flight Viewer
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
OutputDir=..\artifacts
OutputBaseFilename=FlightViewer-{#AppVersion}-windows-x64-setup
UninstallDisplayIcon={app}\FlightViewer.exe
SetupIconFile=flight-viewer.ico
ChangesAssociations=yes
Compression=lzma2
SolidCompression=yes
WizardStyle=modern

[Files]
Source: "..\dist\FlightViewer\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{userprograms}\ArduPilot Flight Viewer"; Filename: "{app}\FlightViewer.exe"

[Registry]
Root: HKCU; Subkey: "{#VerbKey}"; ValueType: string; ValueName: "MUIVerb"; ValueData: "Analyse ArduPilot Flight"; Flags: uninsdeletekey
Root: HKCU; Subkey: "{#VerbKey}"; ValueType: string; ValueName: "Icon"; ValueData: """{app}\FlightViewer.exe"",0"
Root: HKCU; Subkey: "{#VerbKey}"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Single"
Root: HKCU; Subkey: "{#VerbKey}\command"; ValueType: string; ValueName: ""; ValueData: """{app}\FlightViewer.exe"" ""%1"""

[Code]
function HasVersion(RootKey: Integer): Boolean;
var
  Version: String;
begin
  Result := RegQueryStringValue(RootKey, '{#EdgeKey}', 'pv', Version)
    and (Version <> '') and (Version <> '0.0.0.0');
end;

function InitializeSetup(): Boolean;
begin
  Result := HasVersion(HKCU32) or HasVersion(HKCU64) or HasVersion(HKLM32) or HasVersion(HKLM64);
  if not Result then
    MsgBox('Microsoft Edge WebView2 Evergreen Runtime is required. Install Microsoft''s standalone WebView2 runtime and run Setup again.', mbError, MB_OK);
end;
