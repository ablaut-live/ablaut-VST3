; Windows installer for the Ablaut plugin.
; Build: ISCC.exe /DAppVersion=0.1.0 installer\ablaut.iss
; Expects the Release build in build\Ablaut_artefacts\Release.

#ifndef AppVersion
  #define AppVersion "0.1.0"
#endif
#define Artefacts "..\build\Ablaut_artefacts\Release"

[Setup]
AppId={{6B2C4E1A-7D3F-4A8B-9C51-2E0A7F4D9B63}
AppName=Ablaut for vMix
AppVersion={#AppVersion}
AppPublisher=ablaut
AppPublisherURL=https://github.com/ablaut-live/ablaut-VST3
AppSupportURL=https://github.com/ablaut-live/ablaut-VST3/issues
AppUpdatesURL=https://github.com/ablaut-live/ablaut-VST3/releases/latest
DefaultDirName={autopf}\Ablaut
DefaultGroupName=Ablaut
DisableProgramGroupPage=yes
LicenseFile=..\LICENSE
OutputDir=..\dist
OutputBaseFilename=Ablaut-vMix-Setup-{#AppVersion}
SetupIconFile=..\resources\ablaut.ico
UninstallDisplayIcon={app}\Ablaut.exe
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
PrivilegesRequired=admin
; vMix keeps the plugin loaded: Setup offers to close it.
CloseApplications=yes
RestartApplications=no
Compression=lzma2
SolidCompression=yes
WizardStyle=modern

[Types]
Name: "full"; Description: "Plugin, Companion app and standalone app"
Name: "plugin"; Description: "Plugin only"
Name: "custom"; Description: "Custom"; Flags: iscustom

[Components]
Name: "vst3"; Description: "VST3 plugin (for vMix)"; Types: full plugin custom; Flags: fixed
Name: "companion"; Description: "Ablaut Companion (tray app: sends and receives without vMix plugins)"; Types: full
Name: "standalone"; Description: "Standalone app (to test without vMix)"; Types: full

[Tasks]
Name: "autostart"; Description: "Start Ablaut Companion with Windows"; Components: companion; Flags: unchecked

[Files]
Source: "{#Artefacts}\VST3\Ablaut.vst3\*"; DestDir: "{commoncf64}\VST3\Ablaut.vst3"; Components: vst3; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "{#Artefacts}\Standalone\*"; DestDir: "{app}"; Components: standalone; Flags: ignoreversion recursesubdirs
Source: "{#Artefacts}\Companion\*"; DestDir: "{app}\Companion"; Components: companion; Flags: ignoreversion recursesubdirs
Source: "..\README.md"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\LICENSE"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{group}\Ablaut"; Filename: "{app}\Ablaut.exe"; Components: standalone
Name: "{group}\Ablaut Companion"; Filename: "{app}\Companion\Ablaut Companion.exe"; Components: companion
Name: "{group}\Uninstall Ablaut"; Filename: "{uninstallexe}"

[Registry]
; The same value the app's "Start with Windows" box sets.
Root: HKCU; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueType: string; ValueName: "Ablaut Companion"; ValueData: """{app}\Companion\Ablaut Companion.exe"" --minimized"; Tasks: autostart; Flags: uninsdeletevalue

[Run]
Filename: "{app}\Companion\Ablaut Companion.exe"; Description: "Open Ablaut Companion"; Components: companion; Flags: nowait postinstall skipifsilent runasoriginaluser

[UninstallRun]
Filename: "{cmd}"; Parameters: "/C taskkill /IM ""Ablaut Companion.exe"" /F"; Flags: runhidden; RunOnceId: "StopCompanion"

[UninstallDelete]
Type: filesandordirs; Name: "{commoncf64}\VST3\Ablaut.vst3"

[Messages]
FinishedLabel=Ablaut is installed. In vMix, open an input's or bus's audio settings, choose VST3 Plugins and add Ablaut.
