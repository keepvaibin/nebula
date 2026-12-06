<#
Authenticode signing for the Windows programs, dot-sourced by build-native-setup.ps1 and sign-release.ps1.

Windows Smart App Control (and SmartScreen) refuses unsigned programs and libraries it has no reputation for: the game
then fails to start with error 4551 (runtime/src/crash_report.cpp names it). A code-signing certificate from a trusted
authority, installed in the certificate store of the PC that signs, is named by its SHA-1 thumbprint. A time stamp
(RFC 3161) keeps the signatures valid after the certificate expires.

signtool.exe comes from the Windows SDK; SIGNTOOL names another.
#>

function Find-SignTool {
    if ($env:SIGNTOOL) {
        if (-not (Test-Path -LiteralPath $env:SIGNTOOL)) { throw "SIGNTOOL names no file: $env:SIGNTOOL" }
        return $env:SIGNTOOL
    }
    $kits = Join-Path ${env:ProgramFiles(x86)} 'Windows Kits\10\bin'
    $versions = Get-ChildItem -LiteralPath $kits -Directory -ErrorAction SilentlyContinue |
        Where-Object { $_.Name -match '^\d+(\.\d+)+$' } | Sort-Object { [version]$_.Name } -Descending
    foreach ($folder in $versions) {
        $tool = Join-Path $folder.FullName 'x64\signtool.exe'
        if (Test-Path -LiteralPath $tool) { return $tool }
    }
    throw "No signtool.exe in $kits`: install the Windows SDK or set SIGNTOOL"
}

# The certificate the thumbprint names, from the user's or the machine's store, with its private key.
function Get-AuthenticodeCertificate([string]$Thumbprint) {
    $print = ($Thumbprint -replace '[^0-9A-Fa-f]', '').ToUpperInvariant()
    if ($print.Length -ne 40) { throw "-AuthenticodeCert takes a SHA-1 thumbprint (40 hex digits): $Thumbprint" }
    foreach ($store in 'Cert:\CurrentUser\My', 'Cert:\LocalMachine\My') {
        $cert = Get-ChildItem -LiteralPath $store -ErrorAction SilentlyContinue | Where-Object { $_.Thumbprint -eq $print }
        if ($cert) {
            if (-not $cert.HasPrivateKey) { throw "The certificate $print in $store has no private key on this PC" }
            return $cert
        }
    }
    throw "No certificate with the thumbprint $print in the user's or the machine's personal store"
}

# Signs the files that carry no valid signature yet (Microsoft's own, such as dxc and the Agility SDK, are left as they
# are), SHA-256, time-stamped when a server is given, and checks each signature afterwards.
function Invoke-Authenticode([string[]]$Files, [string]$Thumbprint, [string]$TimestampServer) {
    $cert = Get-AuthenticodeCertificate $Thumbprint
    $todo = @($Files | Where-Object { (Get-AuthenticodeSignature -LiteralPath $_).Status -ne 'Valid' })
    if (-not $todo.Count) { return }
    $tool = Find-SignTool
    $arguments = @('sign', '/sha1', $cert.Thumbprint, '/fd', 'SHA256')
    if ($TimestampServer) { $arguments += @('/tr', $TimestampServer, '/td', 'SHA256') }
    else { Write-Warning 'No -TimestampServer: the signatures stop being valid when the certificate expires.' }
    # signtool takes many files at once; batches keep the command line short.
    for ($i = 0; $i -lt $todo.Count; $i += 32) {
        $batch = $todo[$i..([Math]::Min($i + 31, $todo.Count - 1))]
        & $tool @($arguments + $batch) | ForEach-Object { Write-Host $_ }
        if ($LASTEXITCODE -ne 0) { throw "signtool failed with exit code $LASTEXITCODE" }
    }
    foreach ($file in $todo) {
        $signature = Get-AuthenticodeSignature -LiteralPath $file
        if ($signature.Status -ne 'Valid' -or $signature.SignerCertificate.Thumbprint -ne $cert.Thumbprint) {
            throw "$file is not signed with $($cert.Thumbprint) after signing: $($signature.Status) $($signature.StatusMessage)"
        }
    }
    Write-Host "Signed $($todo.Count) files with $($cert.Subject)."
}
