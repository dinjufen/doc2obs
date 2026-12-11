[Setup]
AppId={{7890D383-84D1-4246-88BA-B5C016AE0852}
AppName=doc2obs
AppVersion={#ReleaseVersion}
AppPublisher=doc2obs
AppPublisherURL=https://github.com/dinjufen/doc2obs
DefaultDirName={autopf}\doc2obs
DisableDirPage=yes
DisableProgramGroupPage=yes
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
PrivilegesRequired=admin
AppMutex=OBSStudioCore
RestartApplications=no
OutputBaseFilename=doc2obs-{#ReleaseVersion}-windows-x64-Setup
VersionInfoVersion={#ReleaseVersion}.0
Compression=lzma2/fast
SolidCompression=yes
WizardStyle=modern

[Dirs]
Name: "{commonappdata}\obs-studio\plugins\doc2obs"

[Files]
Source: "{#PluginFiles}\*"; DestDir: "{commonappdata}\obs-studio\plugins\doc2obs"; Flags: ignoreversion recursesubdirs createallsubdirs

[UninstallDelete]
#include CleanupFile
