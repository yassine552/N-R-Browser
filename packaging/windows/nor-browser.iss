; SPDX-License-Identifier: GPL-3.0-or-later
; SPDX-FileCopyrightText: 2026 The NØR Browser authors
;
; NØR Browser — Windows installer (Inno Setup 6+).
;
; Built by .github/workflows/release.yml:
;   iscc /DNOR_VERSION=<version> /DDeployDir=<deploy-dir> nor-browser.iss
;
; Deploy dir = windeployqt output + nor-browser.exe + libcrypto/libssl
; DLLs (see the workflow). User data lives in
; %LOCALAPPDATA%\NOR\nor-browser — OUTSIDE {app} — so updates and
; uninstalls never touch bookmarks, history, settings or downloads.
;
; AppId is FIXED across versions: upgrading = run the new installer over
; the existing installation (same directory remembered, old files
; replaced, user data preserved).
;
; NOTE (encoding): this file is UTF-8. "NØR" strings are literals.

#ifndef NOR_VERSION
#define NOR_VERSION "0.0.0"
#endif
#ifndef DeployDir
#define DeployDir "..\..\build\deploy"
#endif

[Setup]
AppId={{99B37793-7691-4B28-BA1D-D187AF1403DA}
AppName=NØR Browser
AppVersion={#NOR_VERSION}
AppVerName=NØR Browser {#NOR_VERSION}
AppPublisher=NØR Browser authors
AppPublisherURL=https://github.com/yassine552/N-R-Browser
AppSupportURL=https://github.com/yassine552/N-R-Browser/issues
AppUpdatesURL=https://github.com/yassine552/N-R-Browser/releases/latest
; license shown during setup
LicenseFile=..\..\LICENSE
; 64-bit only
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
DefaultDirName={autopf}\NOR Browser
DefaultGroupName=NØR Browser
UninstallDisplayName=NØR Browser {#NOR_VERSION}
UninstallDisplayIcon={app}\nor-browser.exe
; Upgrades: close the running browser gracefully before replacing files.
CloseApplications=yes
CloseApplicationsFilter=nor-browser.exe
RestartApplications=no
; Elevation is requested by Windows' own installer UI, never silently.
PrivilegesRequired=admin
PrivilegesRequiredOverridesAllowed=dialog
OutputDir=output
OutputBaseFilename=NOR-Browser-Setup-{#NOR_VERSION}-x64
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
DisableProgramGroupPage=yes
MinVersion=10.0.17763
; Update installs stay quiet about the previous version's leftovers:
; Inno replaces the files it installed and rewrites the uninstall log.

[CustomMessages]
CreateDesktopIcon=Create a &desktop shortcut
LaunchAfterInstall=&Launch NØR Browser after the installation

[Tasks]
Name: desktopicon; Description: {cm:CreateDesktopIcon}; GroupDescription: {cm:AdditionalIcons}; Flags: uncheckedonce

[Files]
; The complete windeployqt output: Qt DLLs, WebEngine resources,
; QtWebEngineProcess.exe, translations/, platforms/, imageformats/ —
; plus nor-browser.exe and the OpenSSL runtime.
Source: "{#DeployDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{group}\NØR Browser"; Filename: "{app}\nor-browser.exe"
Name: "{group}\Uninstall NØR Browser"; Filename: "{uninstallexe}"
Name: "{autodesktop}\NØR Browser"; Filename: "{app}\nor-browser.exe"; Tasks: desktopicon

[Run]
Filename: "{app}\nor-browser.exe"; Description: "{cm:LaunchAfterInstall}"; Flags: nowait postinstall skipifsilent

[UninstallDelete]
; Deliberately EMPTY: user data (%LOCALAPPDATA%\NOR\nor-browser) is
; never removed by the uninstaller.

[Messages]
; Keep the uninstall flow honest: nothing extra is deleted.

[Code]
function UpdateReadyMemo(Space, NewLine, MemoUserInfoInfo, MemoDirInfo,
  MemoTypeInfo, MemoComponentsInfo, MemoGroupInfo, MemoTasksInfo: String): String;
begin
  // The Ready page shows where the app installs; data location is by
  // design separate and unaffected by updates/uninstalls.
  Result := MemoDirInfo + NewLine +
            'Your bookmarks, history, settings and downloads are kept in' + NewLine +
            '%LOCALAPPDATA%\NOR\nor-browser and are never touched.' + NewLine;
end;
