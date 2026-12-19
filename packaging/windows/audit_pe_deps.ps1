# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 The NØR Browser authors
<#
.SYNOPSIS
    Recursive PE import-table audit of the deployed Windows package.

.DESCRIPTION
    Walks EVERY .exe/.dll under the deployment root (the exact tree the
    Inno Setup installer bundles), parses each image's import table with
    dumpbin /dependents (including delay-load dependencies) and verifies
    that every imported DLL resolves to one of:

      * the deployment root itself  -> app-local, shipped by the installer
     * %windir%\System32           -> an OS component (present on every
                                        supported Windows >= 10.0.17763)
      * an API set (api-ms-* / ext-ms-*) -> resolved by the OS loader

    Anything else is reported as MISSING and fails the audit — the
    "missing libcrypto / VCRUNTIME140_1 / MSVCP140" class of bug cannot
    pass CI again.

    Explicit regression guards (the three historically-observed errors):
      1. libcrypto-*-x64.dll AND libssl-*-x64.dll must be app-local in
         the deployment root (the updater's Ed25519 verification).
      2. vc_redist.x64.exe (Microsoft's official x64 Visual C++
         Redistributable installer, staged by windeployqt
         --compiler-runtime) must be present: it is the prerequisite
         source nor-browser.iss executes when the target machine lacks
         a sufficient MSVC runtime. The MSVC runtime DLLs themselves
         (msvcp140.dll / vcruntime140*.dll) are intentionally NOT
         app-local: they come from the redistributable, installed
         silently by the installer before the application files land.

.PARAMETER DeployDir
    The windeployqt deployment root to audit (build\deploy in CI).

.EXAMPLE
    pwsh -NoProfile -ExecutionPolicy Bypass -File audit_pe_deps.ps1 -DeployDir build\deploy

.NOTES
    Requires dumpbin.exe on PATH (the MSVC dev environment set up by
    ilammy/msvc-dev-cmd in CI, or a Developer Command Prompt locally).
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$DeployDir
)

$ErrorActionPreference = 'Stop'

$deployRoot = (Resolve-Path $DeployDir).Path
if (-not (Test-Path (Join-Path $deployRoot 'nor-browser.exe'))) {
    Write-Error "nor-browser.exe not found in '$deployRoot'"; exit 1
}

$dumpbin = (Get-Command dumpbin.exe -ErrorAction SilentlyContinue).Path
if (-not $dumpbin) {
    Write-Error 'dumpbin.exe not found on PATH (MSVC dev environment missing)'; exit 1
}
Write-Host "audit_pe_deps: root=$deployRoot"
Write-Host "audit_pe_deps: dumpbin=$dumpbin"

$sysRoot = Join-Path $env:windir 'System32'

# ---------------------------------------------------------------------------
# Parse the DLL names of one PE image's import table (normal + delay-load).
# ---------------------------------------------------------------------------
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
        if ($line -match '^\s*$') { continue }   # blank line inside the block
        $collecting = $false                    # Summary: / other section
    }
    return $names
}

# ---------------------------------------------------------------------------
# Audit every PE in the tree.
# ---------------------------------------------------------------------------
$peFiles = Get-ChildItem -LiteralPath $deployRoot -Recurse -File -Include *.exe, *.dll |
           Sort-Object FullName
if (-not $peFiles) { Write-Error 'no PE files found under the deploy root'; exit 1 }
$totalImports = 0

$missing  = [System.Collections.Generic.List[string]]::new()
$report   = New-Object System.Data.DataTable
[void]$report.Columns.Add('Image')
[void]$report.Columns.Add('Imports')
[void]$report.Columns.Add('AppLocal')
[void]$report.Columns.Add('System32')
[void]$report.Columns.Add('ApiSet')

foreach ($pe in $peFiles) {
    $rel = $pe.FullName.Substring($deployRoot.Length + 1)
    $deps = Get-PeDependents $pe.FullName
    $totalImports += ($deps | Sort-Object -Unique).Count
    $appLocal = [System.Collections.Generic.List[string]]::new()
    $systemD  = [System.Collections.Generic.List[string]]::new()
    $apiSet   = [System.Collections.Generic.List[string]]::new()

    foreach ($dep in ($deps | Sort-Object -Unique)) {
        $name = $dep.ToLowerInvariant()
        if ($name -match '^(api|ext)-ms-') { $apiSet.Add($dep); continue }
        if (Test-Path -LiteralPath (Join-Path $deployRoot $dep)) { $appLocal.Add($dep); continue }
        if (Test-Path -LiteralPath (Join-Path $sysRoot $dep))    { $systemD.Add($dep);  continue }
        $missing.Add(('{0} imports {1} (resolved nowhere: not app-local, not System32, not an API set)' -f $rel, $dep))
    }
    [void]$report.Rows.Add($rel, ($deps | Sort-Object -Unique).Count,
                            $appLocal.Count, $systemD.Count, $apiSet.Count)
}

$tableOut = $report | Format-Table -AutoSize | Out-String -Width 220
Write-Host $tableOut

# ---------------------------------------------------------------------------
# Explicit regression guards (the historically observed errors).
# ---------------------------------------------------------------------------
$guardFailures = [System.Collections.Generic.List[string]]::new()

# OpenSSL guard — driven by the EXE's own import table (the historical
# error was exactly this: nor-browser.exe imports libcrypto-4-x64.dll,
# the old packaging copied libcrypto-3-x64.dll by "first pattern match"
# and the app could not start outside CI runners).
$exeDeps = Get-PeDependents (Join-Path $deployRoot 'nor-browser.exe')
$sslImports = @($exeDeps | Where-Object { $_ -match '^(libcrypto|libssl)-\d+-x64\.dll$' })
if ($sslImports.Count -eq 0) {
    $guardFailures.Add('nor-browser.exe imports NO libcrypto/libssl DLL (expected the updater Ed25519 libcrypto dependency)')
}
foreach ($imp in $sslImports) {
    if (-not (Test-Path -LiteralPath (Join-Path $deployRoot $imp))) {
        $guardFailures.Add("OpenSSL runtime $imp imported by nor-browser.exe is NOT bundled app-local (the historical 'libcrypto-4-x64.dll missing' class)")
    } else {
        Write-Host "guard: OpenSSL runtime imported by the exe and bundled app-local: $imp"
    }
}
# Any additional OpenSSL DLLs needed by shipped plugins are caught by
# the recursive walk above (e.g. Qt's TLS openssl backend's 3-series).

$vcRedist = Test-Path -LiteralPath (Join-Path $deployRoot 'vc_redist.x64.exe')
if (-not $vcRedist) {
    $guardFailures.Add('vc_redist.x64.exe (official MSVC redistributable installer) missing from the deployment root — nor-browser.iss needs it as its prerequisite source')
} else {
    Write-Host 'guard: vc_redist.x64.exe present (the installer executes it only when the machine lacks the MSVC runtime)'
}

# The MSVC runtime DLLs are deliberately NOT app-local: the installer
# installs the redistributable itself (see nor-browser.iss PrepareToInstall).
$msvcDlls = Get-ChildItem -LiteralPath $deployRoot -File -ErrorAction SilentlyContinue |
            Where-Object { $_.Name -match '^(msvcp140|vcruntime140|concrt140|vcomp140|vcamp140)' }
if ($msvcDlls) {
    $guardFailures.Add(('MSVC runtime DLLs found app-local (unexpected for the redistributable strategy): ' + (($msvcDlls | ForEach-Object Name) -join ', ')))
}

# ---------------------------------------------------------------------------
# Verdict.
# ---------------------------------------------------------------------------
Write-Host ''
Write-Host ("audit_pe_deps: audited {0} PE images, {1} import-table entries" -f $peFiles.Count, $totalImports)
if ($guardFailures.Count -gt 0) {
    foreach ($g in $guardFailures) { Write-Host "audit_pe_deps: GUARD FAILED: $g" }
}
if ($missing.Count -gt 0) {
    foreach ($m in $missing) { Write-Host "audit_pe_deps: MISSING: $m" }
    Write-Host 'audit_pe_deps: VERDICT: FAIL (unresolved imports above)'
    exit 1
}
if ($guardFailures.Count -gt 0) {
    Write-Host 'audit_pe_deps: VERDICT: FAIL (regression guards above)'
    exit 1
}
Write-Host 'audit_pe_deps: VERDICT: PASS — every import resolves app-locally, to System32, or to an API set; all regression guards green'
exit 0
