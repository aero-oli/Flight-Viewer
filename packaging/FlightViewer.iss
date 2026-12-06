#ifndef AppVersion
  #error Specify /DAppVersion=x.y.z
#endif
#ifndef BinDir
  #define BinDir "..\build\native\Release"
#endif
#define VerbKey "Software\Classes\SystemFileAssociations\.bin\shell\FlightViewerQuickView"
#define HandlerKey "SOFTWARE\Microsoft\Windows\CurrentVersion\PropertySystem\PropertyHandlers\.bin"
#define HandlerClsid "{73216855-97FB-49D2-A6B6-BE683220BB27}"

[Setup]
AppId={{B279669F-E45A-408F-84E8-8C711FBC265D}
AppName=ArduPilot Flight Viewer
AppVersion={#AppVersion}
AppPublisherURL=https://github.com/aero-oli/Flight-Viewer
DefaultDirName={autopf}\Flight Viewer
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog commandline
ArchitecturesAllowed=x64os
ArchitecturesInstallIn64BitMode=x64os
MinVersion=10.0.22000
OutputDir=..\artifacts
OutputBaseFilename=FlightViewer-{#AppVersion}-windows-x64-setup
UninstallDisplayIcon={app}\FlightViewer.exe
SetupIconFile=flight-viewer.ico
WizardSmallImageFile=..\docs\flight-viewer-logo.png
ChangesAssociations=yes
CloseApplications=no
Compression=lzma2
SolidCompression=yes
WizardStyle=modern

[Files]
Source: "{#BinDir}\FlightViewer.exe"; DestDir: "{app}"
Source: "FlightViewer.propdesc"; DestDir: "{app}"; Check: InstallMetadata
Source: "{#BinDir}\FlightProperties.dll"; DestDir: "{app}"; Check: InstallMetadata; Flags: regserver 64bit restartreplace uninsrestartdelete

[Icons]
Name: "{autoprograms}\ArduPilot Flight Viewer"; Filename: "{app}\FlightViewer.exe"

[Registry]
Root: HKA; Subkey: "{#VerbKey}"; ValueType: string; ValueName: "MUIVerb"; ValueData: "View ArduPilot Flight"; Flags: uninsdeletekey
Root: HKA; Subkey: "{#VerbKey}"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Single"
Root: HKA; Subkey: "{#VerbKey}\command"; ValueType: string; ValueData: """{app}\FlightViewer.exe"" --shell ""%1"""

[Code]
var
  UseMetadata: Boolean;

function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  Existing: String;
begin
  Result := '';
  UseMetadata := IsAdminInstallMode;
  if UseMetadata and RegValueExists(HKLM64, '{#HandlerKey}', '') then
  begin
    UseMetadata := RegQueryStringValue(HKLM64, '{#HandlerKey}', '', Existing)
      and (CompareText(Existing, '{#HandlerClsid}') = 0);
    if not UseMetadata then
    begin
      Log('The existing .bin Property Handler will be preserved. Installing the viewer and context command.');
      if not WizardSilent then
        MsgBox('This PC already has a .BIN property handler. Setup will keep it and install Quick View and its right-click command.', mbInformation, MB_OK);
    end;
  end;
end;

function InstallMetadata(): Boolean;
begin
  Result := UseMetadata;
end;
