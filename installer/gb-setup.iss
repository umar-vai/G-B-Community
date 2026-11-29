; G&B Community installer (Inno Setup 6).
;
; Built by .github/workflows/desktop.yml through installer\build-installer.ps1,
; which runs fetch-engine.ps1 (yt-dlp, deno, ffmpeg) and then ISCC.
;
; Installs per user into %LocalAppData%\Programs\GB (no admin prompt). That
; folder is writable, so the in-app updater and "yt-dlp -U" can replace
; files later. Every later version reaches users through the in-app updater
; (installer\publish-update.ps1, run by CI), not through a new installer.

#ifndef BuildDir
  #define BuildDir "..\dist"
#endif
#ifndef EngineDir
  #define EngineDir "..\.cache\engine-dist"
#endif
#ifndef AppVersion
  #define AppVersion "0.3.0"
#endif
#ifndef IconFile
  #define IconFile "..\desktop\Telegram\Resources\art\icon256.ico"
#endif
#ifndef OutDir
  #define OutDir "..\.cache\installer"
#endif

[Setup]
AppId={{6E2B5D7A-3C1F-4B8E-9A55-0C47B0000001}
AppName=G&B Community
AppVersion={#AppVersion}
AppPublisher=G&B Community
DefaultDirName={localappdata}\Programs\GB
DefaultGroupName=G&B Community
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
OutputDir={#OutDir}
OutputBaseFilename=GB-Setup-{#AppVersion}
Compression=lzma2/ultra64
SolidCompression=yes
WizardStyle=modern
SetupIconFile={#IconFile}
UninstallDisplayIcon={app}\Telegram.exe
UninstallDisplayName=G&B Community
CloseApplications=yes

[Tasks]
Name: "desktopicon"; Description: "Create a desktop shortcut"; GroupDescription: "Shortcuts:"

; The login is in %LocalAppData%\GB\client and survives updates and reinstalls.

[Files]
Source: "{#BuildDir}\Telegram.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#BuildDir}\modules\*"; DestDir: "{app}\modules"; Flags: ignoreversion recursesubdirs skipifsourcedoesntexist
Source: "{#BuildDir}\engine\p2pd.exe"; DestDir: "{app}\engine"; Flags: ignoreversion
Source: "{#EngineDir}\yt-dlp.exe"; DestDir: "{app}\engine"; Flags: ignoreversion
Source: "{#EngineDir}\deno.exe"; DestDir: "{app}\engine"; Flags: ignoreversion
Source: "{#EngineDir}\ffmpeg.exe"; DestDir: "{app}\engine"; Flags: ignoreversion
Source: "{#EngineDir}\ffprobe.exe"; DestDir: "{app}\engine"; Flags: ignoreversion

[Icons]
Name: "{group}\G&B Community"; Filename: "{app}\Telegram.exe"; AppUserModelID: "GnB.Community"
Name: "{userdesktop}\G&B Community"; Filename: "{app}\Telegram.exe"; AppUserModelID: "GnB.Community"; Tasks: desktopicon

[Run]
Filename: "{app}\Telegram.exe"; Description: "Start G&B Community"; Flags: nowait postinstall skipifsilent

[UninstallDelete]
Type: filesandordirs; Name: "{app}\engine"
