# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
# defender_scan.ps1 -Path <file or folder>[,...] [-Scanner <MpCmdRun.exe>]: Microsoft Defender's verdict on each path,
# scanned without remediation. A path is clean only when the scanner ends with 0 and says it found no threats: every
# other end is a failure (exit 1), so a scan that did not run is never read as clean. MpCmdRun ends a scan of a path it
# was given with forward slashes with hr = 0x80508023 (ERR_MP_THREAT_NOT_FOUND) and scans nothing, and it ends a path
# Defender excludes with 0 and "was skipped"; so the path goes to it in Windows' own form, and the words are asked for.
param(
    [Parameter(Mandatory = $true)][string[]]$Path,
    [string]$Scanner = ""
)
$ErrorActionPreference = "Stop"
if ($Scanner -eq "") {
    # The platform's own scanner is the newest one; the copy in Program Files is what Windows came with.
    $newest = Get-ChildItem -Path (Join-Path $env:ProgramData "Microsoft\Windows Defender\Platform\*\MpCmdRun.exe") -ErrorAction SilentlyContinue |
        Sort-Object FullName | Select-Object -Last 1
    $Scanner = if ($newest) { $newest.FullName } else { Join-Path $env:ProgramFiles "Windows Defender\MpCmdRun.exe" }
}
$failed = 0
foreach ($item in $Path) {
    if (-not (Test-Path -LiteralPath $Scanner)) {
        Write-Output "defender_scan: FAIL ${item}: Microsoft Defender's command line scanner is missing: nothing was scanned"
        $failed++
        continue
    }
    if (-not (Test-Path -LiteralPath $item)) {
        Write-Output "defender_scan: FAIL ${item}: no such file or folder: nothing was scanned"
        $failed++
        continue
    }
    $full = [IO.Path]::GetFullPath((Resolve-Path -LiteralPath $item).ProviderPath)
    $ErrorActionPreference = "Continue"
    $output = @(& $Scanner -Scan -ScanType 3 -File $full -DisableRemediation 2>&1 | ForEach-Object { "$_" })
    $code = $LASTEXITCODE
    $ErrorActionPreference = "Stop"
    if ($code -eq 0 -and ($output -join "`n") -match 'found no threats') {
        Write-Output "defender_scan: clean $full"
    } else {
        $said = @($output | Where-Object { $_.Trim() -ne "" } | Select-Object -Last 3) -join " "
        Write-Output "defender_scan: FAIL ${full}: Defender reports a threat or did not scan it (exit $code): $said"
        $failed++
    }
}
if ($failed -ne 0) { exit 1 }
exit 0
