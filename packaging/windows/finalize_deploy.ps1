# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 The NØR Browser authors
<#
.SYNOPSIS
    Finalizes the windeployqt tree into a self-contained, import-closed
    package (the exact tree the Inno Setup installer bundles).

.DESCRIPTION
    Two steps, both driven by the ACTUAL PE import tables (dumpbin
    /dependents) — never by same-shape filename guesses:

    1. PRUNE the deployed plugins whose imports can never be satisfied
       (vendor database clients / optional serial-hardware backend):
         position\qtposition_nmea.dll  -> imports Qt6SerialPort.dll
                                          (a web browser never talks to
                                          NMEA serial hardware)
         sqldrivers\qsqlmimer.dll     -> imports MIMAPI64.dll
         sqldrivers\qsqlpsql.dll      -> imports LIBPQ.dll
       (the browser uses the SQLite driver only; these three were the
       remaining "resolved nowhere" entries of the first recursive PE
       audit run).

    2. COPY every OpenSSL runtime DLL that any shipped binary imports:
         nor-browser.exe      imports libcrypto-4-x64.dll  (the pinned
                             OpenSSL 4.1.1 dev package's link name —
                             the updater's Ed25519 verification)
         tls\qopensslbackend.dll imports libcrypto-3-x64.dll /
                             libssl-3-x64.dll (Qt's secondary OpenSSL
                             TLS backend)
       The first run of the old pattern-based copy grabbed
       libcrypto-3-x64.dll ("first match") and MISSED the 4-series DLL
       the executable actually imports — the exact
       "libcrypto-4-x64.dll missing" error on end-user machines (it only
       worked on CI runners because the choco OpenSSL bin dir is on the
       runner PATH). Import-table-driven copying makes that class of bug
       impossible.

.PARAMETER DeployDir
    The windeployqt deployment root (build\deploy in CI).

.PARAMETER OpensslRoot
    The detected OpenSSL install root (contains bin\ + include\openssl).

.EXAMPLE
    pwsh -NoProfile -ExecutionPolicy Bypass -File finalize_deploy.ps1 `
        -DeployDir build\deploy -OpensslRoot "C:\Program Files\OpenSSL"

.NOTES
    Requires dumpbin.exe on PATH (MSVC dev environment).
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$DeployDir,
    [Parameter(Mandatory = $true)][string]$OpensslRoot
)

$ErrorActionPreference = 'Stop'
$deploy = (Resolve-Path $DeployDir).Path

$dumpbin = (Get-Command dumpbin.exe -ErrorAction SilentlyContinue).Path
if (-not $dumpbin) {
    Write-Error 'dumpbin.exe not found on PATH (MSVC dev environment missing)'; exit 1
}
Write-Host "finalize_deploy: deploy=$deploy"
Write-Host "finalize_deploy: openssl=$OpensslRoot"

function Get-PeDependents([string]$PeFile) {
    $out = & $script:dumpbin /nologo /dependents "$PeFile" 2>$null
    $names = [System.Collections.Generic.List[string]]::new()
    $collecting = $false
    foreach ($line in @($out)) {
        if ($line -match 'has the following (delay load )?dependencies:') {
            $collecting = $true
            continue
        }
        if (-not $collecting) { continue }
        if ($line -match '^\s+(\S+\.dll)\s*$') { $names.Add($Matches[1]); continue }
        if ($line -match '^\s*$') { continue }
        $collecting = $false
    }
    return $names
}

# ---------------------------------------------------------------------------
# 1. Prune plugins with unsatisfiable vendor imports.
# ---------------------------------------------------------------------------
foreach ($p in @('position\qtposition_nmea.dll',
                 'sqldrivers\qsqlmimer.dll',
                 'sqldrivers\qsqlpsql.dll')) {
    $f = Join-Path $deploy $p
    if (Test-Path -LiteralPath $f) {
        Remove-Item -LiteralPath $f -Force
        Write-Host "finalize_deploy: pruned $p (imports a vendor DLL that is not shippable; unused by the browser)"
    }
}

# ---------------------------------------------------------------------------
# 2. Import-driven OpenSSL runtime resolution.
# ---------------------------------------------------------------------------
$needed = [System.Collections.Generic.SortedSet[string]]::new([System.StringComparer]::OrdinalIgnoreCase)
$peFiles = Get-ChildItem -LiteralPath $deploy -Recurse -File -Include *.exe, *.dll
foreach ($pe in $peFiles) {
    foreach ($dep in (Get-PeDependents $pe.FullName)) {
        if ($dep -match '^(libcrypto|libssl)-\d+-x64\.dll$') { [void]$needed.Add($dep) }
    }
}
if ($needed.Count -eq 0) {
    Write-Error 'no libcrypto/libssl import found in any shipped binary (expected the updater Ed25519 libcrypto dependency)'; exit 1
}
Write-Host ("finalize_deploy: OpenSSL runtimes demanded by import tables: {0}" -f ($needed -join ', '))

$bin = Join-Path $OpensslRoot 'bin'
if (-not (Test-Path $bin)) { Write-Error "OpenSSL bin dir not found: $bin"; exit 1 }
foreach ($name in $needed) {
    $dest = Join-Path $deploy $name
    if (Test-Path -LiteralPath $dest) {
        Write-Host "finalize_deploy: $name already present app-local"
        continue
    }
    $src = Get-ChildItem -LiteralPath $bin -Filter $name -File |
           Select-Object -First 1
    if (-not $src) {
        Write-Error "OpenSSL runtime '$name' is imported by a shipped binary but was NOT found in '$bin' — the linked OpenSSL version and the runtime root disagree"; exit 1
    }
    Copy-Item -LiteralPath $src.FullName -Destination $dest
    Write-Host "finalize_deploy: copied $name (exact import-table match)"
}

# ---------------------------------------------------------------------------
# 3. Root inventory for the build log.
# ---------------------------------------------------------------------------
Write-Host 'finalize_deploy: deploy root now contains:'
Get-ChildItem -LiteralPath $deploy | ForEach-Object { Write-Host ("  {0}" -f $_.Name) }
exit 0
