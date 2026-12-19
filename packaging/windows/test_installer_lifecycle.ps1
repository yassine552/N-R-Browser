# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 The NØR Browser authors
<#
.SYNOPSIS
    Real install → verify → launch → uninstall acceptance test of the
    produced Inno Setup installer, run on the CI Windows runner.

.DESCRIPTION
    Exercises the exact artifact a user downloads:

      1. silent install  (/VERYSILENT, WITH the optional desktop-icon
                          task) of NOR-Browser-Setup-<v>-x64.exe
      2. verification     installed file set (Qt, WebEngine process,
                          resources, ICU data, platform plugin, OpenSSL
                          runtime), registry uninstall entry, Start-Menu
                          + desktop shortcuts, and vc_redist.x64.exe NOT
                          dumped into the program folder
      3. launch           the INSTALLED browser: --version, then a real
                          navigation smoke mode against the local test
                          server (screenshot + SMOKE RESULT assertion)
      4. silent uninstall unins000.exe /VERYSILENT
      5. verification     program files and shortcuts/registry entries
                          are gone AND the user-data marker seeded in
                          %LOCALAPPDATA%\NOR\nor-browser SURVIVED
                          ("do not delete user data on normal uninstall")

    The runner's preinstalled MSVC runtime exercises the installer's
    prerequisite DETECTION path (the bundled vc_redist.x64.exe is skipped,
    verified via the setup log line "already installed"); the actual
    redist-install path with its exit codes (0/3010/1638/16386) is
    implemented in nor-browser.iss PrepareToInstall and documented in
    docs/WINDOWS_INSTALLER_AUDIT.md.

.PARAMETER InstallerPath
    Path to the built NOR-Browser-Setup-<v>-x64.exe.

.PARAMETER Version
    Application version the installer carries (checked in the registry
    and the --version output).

.PARAMETER TestServerScript
    Optional path to tests/scripts/testserver.py — enables the real
    navigation smoke run of the INSTALLED browser.

.PARAMETER TestServerPort
    Port for the test server (it also claims port+1 for TLS).

.PARAMETER InstallDir
    Installation directory for the test (default C:\nor-browser-lifecycle).

.PARAMETER LogDir
    Directory receiving install.log / uninstall.log / lifecycle output.

.EXAMPLE
    pwsh -NoProfile -ExecutionPolicy Bypass -File test_installer_lifecycle.ps1 `
        -InstallerPath dist\NOR-Browser-Setup-1.3.0-x64.exe -Version 1.3.0 `
        -TestServerScript tests\scripts\testserver.py -TestServerPort 8477 `
        -LogDir build\lifecycle
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$InstallerPath,
    [Parameter(Mandatory = $true)][string]$Version,
    [string]$TestServerScript = '',
    [int]$TestServerPort = 8477,
    [string]$InstallDir = 'C:\nor-browser-lifecycle',
    [string]$LogDir = 'build\lifecycle'
)

$ErrorActionPreference = 'Stop'
if ([string]::IsNullOrWhiteSpace($LogDir)) { $LogDir = 'build\lifecycle' }
New-Item -ItemType Directory -Force $LogDir | Out-Null
$LogDir = (Resolve-Path $LogDir).Path
$appId       = '{99B37793-7691-4B28-BA1D-D187AF1403DA}'
$uninstKey   = "HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\${appId}_is1"
$groupDir    = Join-Path $env:ProgramData 'Microsoft\Windows\Start Menu\Programs\NØR Browser'
$startLnk    = Join-Path $groupDir 'NØR Browser.lnk'
$desktopLnk  = Join-Path 'C:\Users\Public\Desktop' 'NØR Browser.lnk'
$userDataDir = Join-Path $env:LOCALAPPDATA 'NOR\nor-browser'
$marker      = Join-Path $userDataDir 'data-marker'

New-Item -ItemType Directory -Force $LogDir | Out-Null
$logInstall  = Join-Path $LogDir 'install.log'
$logUninstall= Join-Path $LogDir 'uninstall.log'
$sw = [System.Diagnostics.Stopwatch]::StartNew()

function Fail([string]$msg) {
    Write-Host "LIFECYCLE: *** FAIL *** $msg"
    exit 1
}
function Check([bool]$cond, [string]$what) {
    if ($cond) { Write-Host "CHECK PASS: $what"; return $true }
    Fail $what
}

Write-Host "LIFECYCLE: installer = $InstallerPath  version = $Version  dir = $InstallDir"

# ---------------------------------------------------------------- 0. inputs
$installer = (Resolve-Path $InstallerPath).Path
$size = (Get-Item $installer).Length
Check ($size -gt 0) ("installer exists and is non-empty ($([math]::Round($size/1MB,1)) MB)")

# deterministic start state (CI runner only — LOCALAPPDATA is wiped for
# the test's own user-data marker)
foreach ($p in @($InstallDir)) {
    if (Test-Path $p) { Remove-Item -Recurse -Force $p | Out-Null }
}
if (Test-Path (Join-Path $env:LOCALAPPDATA 'NOR')) {
    Remove-Item -Recurse -Force (Join-Path $env:LOCALAPPDATA 'NOR')
}
New-Item -ItemType Directory -Force $userDataDir | Out-Null
'keepme' | Set-Content $marker
Write-Host "LIFECYCLE: seeded user-data marker at $marker"

# ------------------------------------------------------------- 1. INSTALL
$sw.Restart()
$p = Start-Process -FilePath $installer `
      -ArgumentList '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART',
                    "/DIR=$InstallDir", '/TASKS=desktopicon',
                    "/LOG=$logInstall" `
      -PassThru
if (-not $p.WaitForExit(900000)) { $p.Kill($true); Fail 'installer did not finish within 900s (killed)' }
$rc = $p.ExitCode
Write-Host ("LIFECYCLE: install exit code {0} in {1}s" -f $rc, [int]$sw.Elapsed.TotalSeconds)
# 0 = success; 3010 = success with reboot required (Inno mirrors it)
Check (($rc -eq 0) -or ($rc -eq 3010)) "installer exit code acceptable (got $rc)"

# ------------------------------------------------------- 2. VERIFY INSTALL
$mustHave = @(
    'nor-browser.exe',
    'Qt6Core.dll', 'Qt6Gui.dll', 'Qt6Widgets.dll', 'Qt6Network.dll',
    'Qt6Sql.dll', 'Qt6Svg.dll', 'Qt6WebEngineCore.dll', 'Qt6WebEngineWidgets.dll',
    'QtWebEngineProcess.exe',
    'resources\icudtl.dat',
    'platforms\qwindows.dll'
)
foreach ($f in $mustHave) {
    Check (Test-Path (Join-Path $InstallDir $f)) "installed file present: $f"
}
# OpenSSL runtime: exactly the DLL the executable imports must be
# app-local (libcrypto-4-x64.dll — the updater's Ed25519 verification).
# libssl is deliberately NOT required: nothing in the package imports it
# (Qt's TLS openssl backend resolves OpenSSL dynamically at runtime and
# the default Windows TLS backend is Schannel) — the recursive PE audit
# in the pipeline proves the import closure of everything shipped.
$hit = Get-ChildItem $InstallDir -Filter 'libcrypto*-x64.dll' -File
Check ($hit.Count -gt 0) ("OpenSSL runtime installed app-locally (the exe's Ed25519 import): $($hit.Name -join ',')" )
Check (Test-Path (Join-Path $InstallDir 'translations\qtwebengine_locales')) 'WebEngine locale packs installed'
Check (Test-Path (Join-Path $InstallDir 'unins000.exe')) 'uninstaller (unins000.exe) installed'
Check (-not (Test-Path (Join-Path $InstallDir 'vc_redist.x64.exe'))) 'vc_redist.x64.exe NOT dropped into the program folder (staged only as {tmp} prerequisite)'
Check ((Get-Item (Join-Path $InstallDir 'nor-browser.exe')).VersionInfo.ProductVersion -eq $Version) "installed nor-browser.exe ProductVersion == $Version"

# registry uninstall entry
Check (Test-Path $uninstKey) 'registry uninstall entry exists'
$reg = Get-ItemProperty -LiteralPath $uninstKey
Check ($reg.DisplayName -like 'NØR Browser*') ("uninstall DisplayName is '$($reg.DisplayName)'")
Check ($reg.DisplayVersion -eq $Version) "uninstall DisplayVersion == $Version"

# shortcuts (desktop task was requested in the silent install)
Check (Test-Path $startLnk)   "Start-Menu shortcut exists: $startLnk"
Check (Test-Path $desktopLnk) "Desktop shortcut exists: $desktopLnk"

# the installer's prerequisite detection path: on this runner the MSVC
# runtime is preinstalled, so the bundled vc_redist must have been SKIPPED.
$logText = if (Test-Path $logInstall) { Get-Content $logInstall -Raw } else { '' }
Check ($logText -match 'a 14\.x x64 redistributable is already installed') 'setup log shows the prerequisite detection path (runtime already installed, vc_redist skipped)'

# ------------------------------------------------------ 3. LAUNCH INSTALLED
$sw.Restart()
$p = Start-Process -FilePath (Join-Path $InstallDir 'nor-browser.exe') `
      -ArgumentList '--version' `
      -RedirectStandardOutput (Join-Path $LogDir 'version.out') `
      -RedirectStandardError  (Join-Path $LogDir 'version.err') `
      -PassThru -Wait
$ver = if (Test-Path (Join-Path $LogDir 'version.out')) { Get-Content (Join-Path $LogDir 'version.out') -Raw } else { '' }
Write-Host "LIFECYCLE: installed browser --version output: $($ver.Trim())"
Check ($p.ExitCode -eq 0) 'installed browser --version exit code 0'
Check ($ver -match [regex]::Escape("nor-browser $Version")) "installed browser reports version $Version"

# real navigation smoke against the local test server (same harness as
# the windows-build.yml smoke suite, but from the INSTALLED location)
if ($TestServerScript -and (Test-Path $TestServerScript)) {
    $srv = Start-Process -FilePath python `
          -ArgumentList $TestServerScript, "$TestServerPort" `
          -RedirectStandardOutput (Join-Path $LogDir 'testserver.out') `
          -RedirectStandardError  (Join-Path $LogDir 'testserver.err') `
          -PassThru -NoNewWindow
    try {
        $up = $false
        foreach ($i in 1..30) {
            if ($srv.HasExited) { break }
            curl.exe -s -o NUL "http://127.0.0.1:$TestServerPort/hello"
            if ($LASTEXITCODE -eq 0) { $up = $true; break }
            Start-Sleep -Seconds 1
        }
        Check $up 'test server is up'
        $uri = "http://127.0.0.1:$TestServerPort"
        $shot = Join-Path $LogDir 'smoke-navigation.png'
        $p = Start-Process -FilePath (Join-Path $InstallDir 'nor-browser.exe') `
              -ArgumentList '--smoke', $uri, '--screenshot', $shot `
              -RedirectStandardOutput (Join-Path $LogDir 'smoke.out') `
              -RedirectStandardError  (Join-Path $LogDir 'smoke.err') `
              -PassThru -NoNewWindow
        if (-not $p.WaitForExit(240000)) { $p.Kill($true); Fail 'installed-browser smoke navigation TIMEOUT (240s)' }
        $smoke = (Get-Content (Join-Path $LogDir 'smoke.out') -Raw) + (Get-Content (Join-Path $LogDir 'smoke.err') -Raw)
        $line  = ($smoke -split "`n" | Where-Object { $_ -match 'SMOKE RESULT' } | Select-Object -First 1)
        Check ($p.ExitCode -eq 0) 'installed-browser smoke navigation exit code 0'
        Check ($null -ne $line) 'installed-browser smoke navigation produced a SMOKE RESULT line'
        Write-Host "LIFECYCLE: $line"
        Check ((Test-Path $shot) -and ((Get-Item $shot).Length -gt 0)) 'smoke screenshot was rendered'
    } finally {
        if ($srv -and -not $srv.HasExited) { $srv.Kill($true) }
        Stop-Process -Name QtWebEngineProcess -Force -ErrorAction SilentlyContinue
    }
}

# ------------------------------------------------------------ 4. UNINSTALL
$sw.Restart()
$un = Join-Path $InstallDir 'unins000.exe'
$p = Start-Process -FilePath $un `
      -ArgumentList '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', "/LOG=$logUninstall" `
      -PassThru
if (-not $p.WaitForExit(600000)) { $p.Kill($true); Fail 'uninstaller did not finish within 600s (killed)' }
$rc = $p.ExitCode
Write-Host ("LIFECYCLE: uninstall exit code {0} in {1}s" -f $rc, [int]$sw.Elapsed.TotalSeconds)
Check ($rc -eq 0) "uninstaller exit code 0 (got $rc)"

# Inno's uninstaller may finish via a relocated copy of itself — poll for
# the actual removal for up to 60s before judging.
$deadline = (Get-Date).AddSeconds(60)
do {
    Start-Sleep -Seconds 2
    $gone = (-not (Test-Path (Join-Path $InstallDir 'nor-browser.exe'))) -and
            (-not (Test-Path (Join-Path $InstallDir 'unins000.exe')))
} until ($gone -or ((Get-Date) -gt $deadline))
Check $gone 'program files removed by the uninstaller (nor-browser.exe + unins000.exe gone)'
if (Test-Path $InstallDir) {
    $leftovers = (Get-ChildItem $InstallDir -Recurse -File | ForEach-Object { $_.FullName.Substring($InstallDir.Length + 1) })
    Write-Host "LIFECYCLE: leftover files under the install dir (reported, non-fatal): $($leftovers -join '; ')"
}
Check (-not (Test-Path $uninstKey)) 'registry uninstall entry removed'
Check (-not (Test-Path $startLnk)) 'Start-Menu shortcut removed'
Check (-not (Test-Path $desktopLnk)) 'Desktop shortcut removed'

# ------------------------------------------------- 5. USER DATA SURVIVES
Check ((Test-Path $marker) -and ((Get-Content $marker -Raw).Trim() -eq 'keepme')) 'user data (%LOCALAPPDATA%\NOR\nor-browser) SURVIVED the uninstall'

Write-Host ''
Write-Host 'LIFECYCLE: PASS — install + verify + launch (smoke) + uninstall + user-data preservation all green'
exit 0
