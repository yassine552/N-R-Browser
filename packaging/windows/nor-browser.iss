; SPDX-License-Identifier: GPL-3.0-or-later
; SPDX-FileCopyrightText: 2026 The NØR Browser authors
;
; NØR Browser — Windows installer (Inno Setup 6+).
;
; Built by .github/workflows/release.yml:
;   iscc /DNOR_VERSION=<version> /DDeployDir=<deploy-dir> nor-browser.iss
;
; Deploy dir = windeployqt output + nor-browser.exe + libcrypto/libssl
; DLLs + vc_redist.x64.exe (see the workflow). User data lives in
; %LOCALAPPDATA%\NOR\nor-browser — OUTSIDE {app} — so updates and
; uninstalls never touch bookmarks, history, settings or downloads.
;
; PREREQUISITES (single-installer contract): windeployqt --compiler-
; runtime stages Microsoft's official x64 "Visual C++ Redistributable
; for Visual Studio 2015-2022" setup (vc_redist.x64.exe) next to the
; application. The [Code] section below detects whether a sufficient
; VC++ runtime is ALREADY installed (registry: the 14.x runtime is
; binary-compatible with every MSVC 14.x toolset, so Installed=1 is
; sufficient) and, when it is missing, runs the bundled redist setup
; SILENTLY (/install /quiet /norestart) before the application files
; are copied — handling its documented exit codes (0 success, 3010
; success-reboot-required, 1638/16386 newer/different version already
; present) and failing loudly on any other code. No prerequisite is
; ever left to the user to install manually.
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
VCRedistInstalling=Installing the Microsoft Visual C++ runtime (required, one-time)...

[Tasks]
Name: desktopicon; Description: {cm:CreateDesktopIcon}; GroupDescription: {cm:AdditionalIcons}; Flags: unchecked

[Files]
; The complete windeployqt output: Qt DLLs, WebEngine resources,
; QtWebEngineProcess.exe, translations/, platforms/, imageformats/ —
; plus nor-browser.exe and the OpenSSL runtime.
; vc_redist.x64.exe is EXCLUDED: it is a setup bootstrapper, not an
; application file, and is staged to {tmp} by the next entry.
Source: "{#DeployDir}\*"; DestDir: "{app}"; Excludes: "vc_redist.x64.exe"; Flags: ignoreversion recursesubdirs createallsubdirs

; Microsoft's official x64 Visual C++ Redistributable installer
; (staged by windeployqt --compiler-runtime). Staged to {tmp}, executed
; by PrepareToInstall below when the target machine lacks a sufficient
; VC++ runtime, then removed (deleteafterinstall).
Source: "{#DeployDir}\vc_redist.x64.exe"; DestDir: "{tmp}"; Flags: deleteafterinstall skipifsourcedoesntexist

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
const
  // Written by the x64 VC++ 2015-2022 Redistributable installers
  // (any 14.x version — the runtime is binary-compatible across the
  // whole 14.x line, so any installed 14.x satisfies this application).
  VC_REDIST_KEY = 'SOFTWARE\Microsoft\VisualStudio\14.0\VC\Runtimes\x64';
  VC_REDIST_URL = 'https://aka.ms/vs/17/release/vc_redist.x64.exe';

function IsVCRedistInstalled(): Boolean;
var
  v: Cardinal;
begin
  // Probe BOTH registry views: HKLM64 covers 64-bit install mode
  // (the normal case); plain HKLM covers a 32-bit fallback install.
  Result := (RegQueryDWordValue(HKLM64, VC_REDIST_KEY, 'Installed', v) and (v = 1))
         or (RegQueryDWordValue(HKLM, VC_REDIST_KEY, 'Installed', v) and (v = 1));
  if Result then
    Log('VC++ runtime: a 14.x x64 redistributable is already installed (registry probe).')
  else
    Log('VC++ runtime: registry probe found no 14.x x64 redistributable — the bundled one will be installed.');
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  ResultCode: Integer;
  Ok: Boolean;
begin
  Result := '';
  NeedsRestart := False;

  if IsVCRedistInstalled() then
    exit; // nothing to do — the machine already has the runtime

  // The bundled redistributable setup must exist (windeployqt
  // --compiler-runtime stages it; the CI PE audit asserts its presence).
  if not FileExists(ExpandConstant('{tmp}\vc_redist.x64.exe')) then
    ExtractTemporaryFile('vc_redist.x64.exe');
  if not FileExists(ExpandConstant('{tmp}\vc_redist.x64.exe')) then begin
    Result := 'The Microsoft Visual C++ runtime installer (vc_redist.x64.exe) is missing from this setup package.' + #13#10 +
              'Please download the runtime from:' + #13#10 + VC_REDIST_URL + #13#10 +
              'install it, then run this installer again.';
    exit;
  end;

  Log('VC++ runtime: running the bundled redistributable (/install /quiet /norestart).');
  Ok := Exec(ExpandConstant('{tmp}\vc_redist.x64.exe'), '/install /quiet /norestart',
             '', SW_HIDE, ewWaitUntilTerminated, ResultCode);
  if not Ok then begin
    Result := 'Could not start the bundled Microsoft Visual C++ runtime setup (error ' +
              IntToStr(ResultCode) + ').' + #13#10 +
              'Install the runtime manually from:' + #13#10 + VC_REDIST_URL + #13#10 +
              'then run this installer again.';
    exit;
  end;

  // Documented redistributable exit codes:
  //   0     success
  //   3010  success — reboot required
  //   1638  another version of this product is already installed
  //   16386 a newer version is already installed
  // Anything else is a genuine failure; the user gets the exact code
  // and the manual fallback link (never a silent, broken install).
  case ResultCode of
    0:      Log('VC++ runtime: redistributable setup completed successfully.');
    3010: begin
             NeedsRestart := True;
             Log('VC++ runtime: redistributable setup completed; a reboot is required.');
           end;
    1638,
    16386:  Log('VC++ runtime: redistributable setup reports a compatible version is already installed (' +
                IntToStr(ResultCode) + ').');
  else
    begin
      Result := 'The Microsoft Visual C++ runtime setup failed (exit code ' +
                IntToStr(ResultCode) + ').' + #13#10 +
                'Install the runtime manually from:' + #13#10 + VC_REDIST_URL + #13#10 +
                'then run this installer again.';
      Log('VC++ runtime: redistributable setup failed with exit code ' + IntToStr(ResultCode) + '.');
      exit;
    end;
  end;

  // Fail-closed re-check: after a claimed success the runtime must be
  // registered now (a 3010 reboot-pending install also registers it).
  if not IsVCRedistInstalled() then begin
    Result := 'The Microsoft Visual C++ runtime setup did not complete (it is not registered after running).' + #13#10 +
              'Reboot the computer, then run this installer again; if it still fails, install the runtime from:' + #13#10 +
              VC_REDIST_URL;
    exit;
  end;
end;

function UpdateReadyMemo(Space, NewLine, MemoUserInfoInfo, MemoDirInfo,
  MemoTypeInfo, MemoComponentsInfo, MemoGroupInfo, MemoTasksInfo: String): String;
begin
  // The Ready page shows where the app installs; data location is by
  // design separate and unaffected by updates/uninstalls.
  Result := MemoDirInfo + NewLine +
            'Required Windows runtimes (Visual C++, OpenSSL, Qt) are installed automatically if missing.' + NewLine +
            'Your bookmarks, history, settings and downloads are kept in' + NewLine +
            '%LOCALAPPDATA%\NOR\nor-browser and are never touched.' + NewLine;
end;
