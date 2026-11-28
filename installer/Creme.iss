; Crème for Windows: installs the VST3 into the standard folder that every Windows host scans,
; C:\Program Files\Common Files\VST3. Built by the GitHub Actions workflow with Inno Setup 6:
;   iscc /DAppVersion=0.1.0 /DSourceDir=<folder holding Creme.vst3> /DOutputDir=<dist> installer\Creme.iss

#ifndef AppVersion
  #define AppVersion "0.0.0"
#endif
#ifndef SourceDir
  #define SourceDir "..\build\Creme_artefacts\Release\VST3"
#endif
#ifndef OutputDir
  #define OutputDir "..\dist"
#endif

[Setup]
; Never change the AppId: Windows uses it to recognise an installed Crème when it is updated or removed.
AppId={{6F1C3E2A-9B47-4D8E-A5C1-2E7B90D4F3A8}
AppName=Crème
AppVersion={#AppVersion}
AppVerName=Crème {#AppVersion}
AppPublisher=AnyMeans
AppPublisherURL=https://anymeansaudio.com
AppSupportURL=mailto:support@anymeansaudio.com
DefaultDirName={commoncf64}\VST3
DisableDirPage=yes
DisableProgramGroupPage=yes
DisableReadyPage=no
Uninstallable=yes
UninstallDisplayName=Crème (VST3)
UninstallFilesDir={commonappdata}\AnyMeans\Crème\uninstall
PrivilegesRequired=admin
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
OutputDir={#OutputDir}
OutputBaseFilename=Creme-{#AppVersion}-Windows-Setup
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
CloseApplications=yes
VersionInfoVersion={#AppVersion}
VersionInfoCompany=AnyMeans
VersionInfoProductName=Crème

[Messages]
FinishedLabel=Crème is installed in the VST3 folder. Rescan plug-ins in your DAW to find it.

[InstallDelete]
; A clean copy every time: nothing left over from an earlier version inside the bundle.
Type: filesandordirs; Name: "{commoncf64}\VST3\Creme.vst3"

[Files]
Source: "{#SourceDir}\Creme.vst3\*"; DestDir: "{commoncf64}\VST3\Creme.vst3"; Flags: ignoreversion recursesubdirs createallsubdirs

[UninstallDelete]
Type: filesandordirs; Name: "{commoncf64}\VST3\Creme.vst3"
