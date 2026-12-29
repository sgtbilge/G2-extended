; G2-extended's Windows installer (Inno Setup 6.3 or later). Compiled by tools/package/windows.ps1:
;
;   ISCC /DAppVersion=2.0.1 /DStage=<folder> /DOutDir=<folder> /DOutName=G2-extended-2.0.1-Windows-x64-setup
;        [/DSigned "/Sg2sign=<command> $f"] G2fresh.iss
;
; Stage holds what is installed: G2-extended.exe, g2bridge.exe, G2-extended.vst3 (the VST3 bundle, a folder, with its own
; g2bridge.exe in Contents\Resources), LICENSE.txt and NOTICE.txt. With /DSigned, Setup and the uninstaller are
; signed by the "g2sign" sign tool given on the command line (windows\sign.ps1); the files in Stage are signed
; before, by windows.ps1.

#ifndef AppVersion
  #error AppVersion is not defined (see the top of this file)
#endif
#ifndef Stage
  #error Stage is not defined (see the top of this file)
#endif
#ifndef OutDir
  #define OutDir "."
#endif
#ifndef OutName
  #define OutName "G2-extended-" + AppVersion + "-Windows-x64-setup"
#endif

[Setup]
; Identifies G2-extended to Windows for upgrades and the uninstaller: never change it.
AppId={{8C4E9A12-3B7D-4F51-A2E8-91D6C5B0E74F}
AppName=G2-extended
AppVersion={#AppVersion}
AppVerName=G2-extended {#AppVersion}
AppPublisher=G2-extended
AppPublisherURL=https://github.com/sgtbilge/G2-extended
AppSupportURL=https://github.com/sgtbilge/G2-extended/issues
AppUpdatesURL=https://github.com/sgtbilge/G2-extended/releases
VersionInfoVersion={#AppVersion}
DefaultDirName={autopf}\G2-extended
DisableProgramGroupPage=yes
LicenseFile={#Stage}\LICENSE.txt
InfoAfterFile=after-install.txt
OutputDir={#OutDir}
OutputBaseFilename={#OutName}
; 64-bit only, also on Arm64 Windows, which runs x64 programs
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0
PrivilegesRequired=admin
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
UninstallDisplayName=G2-extended
UninstallDisplayIcon={app}\G2-extended.exe
#ifdef Signed
SignTool=g2sign
SignedUninstaller=yes
#endif

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Types]
Name: "full"; Description: "The app and the VST3 plugin"
Name: "custom"; Description: "Choose"; Flags: iscustom

[Components]
Name: "app"; Description: "G2-extended (stand-alone app)"; Types: full custom
Name: "vst3"; Description: "VST3 plugin, in Common Files\VST3"; Types: full custom

[Files]
Source: "{#Stage}\G2-extended.exe"; DestDir: "{app}"; Components: app; Flags: ignoreversion
; g2bridge owns the G2's USB connection; the app looks for it next to its executable
Source: "{#Stage}\g2bridge.exe"; DestDir: "{app}"; Components: app; Flags: ignoreversion
Source: "{#Stage}\LICENSE.txt"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#Stage}\NOTICE.txt"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#Stage}\G2-extended.vst3\*"; DestDir: "{commoncf64}\VST3\G2-extended.vst3"; Components: vst3; Flags: ignoreversion recursesubdirs createallsubdirs

[InstallDelete]
; the whole bundle anew: a file an older version had and this one has not must not stay
Type: filesandordirs; Name: "{commoncf64}\VST3\G2-extended.vst3"; Components: vst3

[Icons]
Name: "{autoprograms}\G2-extended"; Filename: "{app}\G2-extended.exe"; Components: app
