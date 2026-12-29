<#
.SYNOPSIS
Signs a Nebula release on the PC that holds the keys: the Android app with its signing key, and every package's
update signature with the release key.

.DESCRIPTION
The release workflow (.github/workflows/release.yml) builds every package into a draft release without a signature.
The keys stay on this PC, so this script finishes the draft:

  installer/sign-release.ps1 -Tag v2.1.0 -Evidence <folder> -AndroidSigning <signing.properties>

Nothing is signed that the release check (tools/release_check.ps1) refuses: it runs on every package of the release
first, with this PC's private terms and Defender (the workflow's own run of it has neither).

Nothing is signed that was not tested as it is: -Evidence holds a folder for each package, named as the package is, with the cases
tools/release_verdict.py froze for it and their results, and its `check` has to be green for the tag's commit and the programs in the
package. A package that is red, or that has no folder there, is named and left unsigned, and the script ends with an error.
-SkipEvidence, in place of -Evidence, leaves this one question out, for a release its owner decided to sign without it, and says so.
Everything else stays: the release check, each manifest against its file, the app's signing and verifying, the signatures.

1. The Android app (Nebula-Android-unsigned.apk) is signed with the key signing.properties names (the file
   platform/android/app/build.gradle.kts reads: storeFile, storePassword, keyAlias, keyPassword), checked with
   apksigner, and is Nebula-Android.apk on the release: its signature alone is sent, and GitHub puts it to the unsigned file
   (tools/release_apk.py; -WholeApp sends the whole app). The unsigned file is removed from the release.
With -AuthenticodeCert (the SHA-1 thumbprint of a code-signing certificate in this PC's store, installer\authenticode.ps1)
the Windows Setup is first given its Authenticode signature, so Windows Smart App Control runs it (it refuses unsigned
programs it does not know: error 4551). Setup is downloaded, signed (time-stamped with -TimestampServer), uploaded
again and its manifest written again (tools/release_manifest.py: the signed file's size and SHA-256), all before the
release-key signatures below, which cover the signed file. A Setup that has its release-key signature already is left
as it is: signing it now would break that signature. The programs inside Setup are signed only where Setup is built
(installer/build-native-setup.ps1 -AuthenticodeCert).

2. The release-key signatures the updates check (RSA PKCS#1 v1.5, SHA-256, base64) are added: Nebula-Setup.exe.sig
   and Nebula-Android.apk.sig over the files (Setup's own update and the Android launcher's check those), and
   <package>.manifest.sig over the Windows Setup's, the Linux archive's and AppImage's and the macOS package's manifests (tools/release_manifest.py;
   the game's update check, runtime/src/update, takes a package only with its signed manifest).
3. SHA256SUMS lists the SHA-256 of every package.

What the release already has signed is checked: a signature that is not its file's as it is now (the workflow put a package
there again after an earlier signing) is made again, and an unsigned app beside a signed one replaces it. A release that
lacks a package or manifest is named and the script ends with an error: run it again once the workflow adds it. The
While GitHub joins the app (some minutes), the other packages' signatures are made and sent. A failure on the way cancels that
join, and the script says which files of this run the release has and that it is half signed: run it again. The
release stays a draft: publish it on GitHub, or with gh release edit <tag> --repo keepvaibin/nebula --draft=false. A beta's files are named Nebula-Beta-...

Each package is hashed when it is in this script's own folder, and that SHA-256 is the one its manifest, its signature and
SHA256SUMS stand for: right before a signature is made the file is hashed again, has to have the same, and the signature is made
over that SHA-256. -Checked (tools/release_finish.py passes it) holds every package against the SHA-256 of the run that
checked it. -CachedDir takes the packages of an earlier dry run instead of downloading them: each is copied here, hashed and held
against -Checked, and a wrong, extra or missing file ends the script. Downloads and uploads run beside each other, each with a
time limit and three attempts (tools/release_finish.py --tool).

Requires PowerShell 5.1 or later, Python 3, the GitHub CLI (gh, signed in to GitHub) and the Android SDK's build-tools (apksigner,
from ANDROID_HOME or the default SDK folder).
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Tag,
    [string]$Repository = 'keepvaibin/nebula',
    # The folder of the packages' tests (tools/release_verdict.py).
    [string]$Evidence = '',
    # Sign without those tests: only tools/release_verdict.py's question is left out. One of the two has to be given.
    [switch]$SkipEvidence,
    # The app signing key: a properties file as platform/android/app/build.gradle.kts's nebula.signing reads it.
    [string]$AndroidSigning = '',
    # The release key's private half (RSA XML).
    [string]$SigningKey = (Join-Path $env:USERPROFILE '.nebula-release-key\nebula-release-private.xml'),
    # A code-signing certificate's SHA-1 thumbprint, and its authority's RFC 3161 time-stamp server.
    [string]$AuthenticodeCert = '',
    [string]$TimestampServer = '',
    # Sends the whole signed app from here (some 200 MB) instead of its signature alone.
    [switch]$WholeApp,
    # "<SHA-256> *<name>" of every file the release's run checked.
    [string]$Checked = '',
    # A dry run's downloads, taken instead of downloading; needs -Checked.
    [string]$CachedDir = '',
    # The record of that dry run's clean Defender scan (tools/release_check.ps1).
    [string]$DefenderRecord = ''
)
$ErrorActionPreference = 'Stop'
if ($CachedDir -and -not $Checked) { throw '-CachedDir needs -Checked: a file of a folder is taken only as the one the run checked.' }
if ([bool]$Evidence -eq [bool]$SkipEvidence) { throw 'Pass -Evidence <the folder of the packages'' tests>, or -SkipEvidence to sign without them.' }
$installer = Split-Path -Parent $PSCommandPath
. (Join-Path $installer 'authenticode.ps1')
if ($AuthenticodeCert) { [void](Get-AuthenticodeCertificate $AuthenticodeCert); [void](Find-SignTool) }

function Invoke-Checked([string]$File, [string[]]$Arguments) {
    & $File @Arguments
    if ($LASTEXITCODE -ne 0) { throw "$File failed with exit code $LASTEXITCODE" }
}

# A Java properties file (key=value or key: value), with its escapes (\\, \:, \=) read as Gradle reads them.
function Read-Properties([string]$Path) {
    $values = @{}
    foreach ($line in [IO.File]::ReadAllLines($Path)) {
        $text = $line.Trim()
        if (-not $text -or $text.StartsWith('#') -or $text.StartsWith('!')) { continue }
        $match = [regex]::Match($text, '^((?:[^\\=:]|\\.)+?)\s*[=:]\s*(.*)$')
        if (-not $match.Success) { continue }
        $unescape = { param($s) [regex]::Replace($s, '\\(.)', { param($m) $m.Groups[1].Value }) }
        $values[(& $unescape $match.Groups[1].Value)] = & $unescape $match.Groups[2].Value
    }
    return $values
}

function Find-ApkSigner {
    $sdk = if ($env:ANDROID_HOME) { $env:ANDROID_HOME } else { Join-Path $env:LOCALAPPDATA 'Android\Sdk' }
    $tools = Get-ChildItem -LiteralPath (Join-Path $sdk 'build-tools') -Directory -ErrorAction SilentlyContinue |
        Sort-Object { [version]($_.Name -replace '[^0-9.].*$', '') } -Descending
    foreach ($folder in $tools) {
        $signer = Join-Path $folder.FullName 'apksigner.bat'
        if (Test-Path -LiteralPath $signer) { return $signer }
    }
    throw "No apksigner in $sdk\build-tools: install the Android SDK build-tools"
}

function Sign-Apk([string]$Unsigned, [string]$Signed, [hashtable]$Key) {
    foreach ($name in 'storeFile', 'storePassword', 'keyAlias', 'keyPassword') {
        if (-not $Key.ContainsKey($name)) { throw "$AndroidSigning has no $name" }
    }
    $signer = Find-ApkSigner
    # The passwords reach apksigner through its environment, never its command line.
    $env:NEBULA_STORE_PASSWORD = $Key['storePassword']
    $env:NEBULA_KEY_PASSWORD = $Key['keyPassword']
    try {
        # Every scheme, as the Gradle build signs (build.gradle.kts): an installer that reads only the oldest still finds
        # the certificates. The workflow's build is aligned already (the Android Gradle plugin aligns every release).
        Invoke-Checked $signer @('sign', '--ks', $Key['storeFile'], '--ks-key-alias', $Key['keyAlias'],
            '--ks-pass', 'env:NEBULA_STORE_PASSWORD', '--key-pass', 'env:NEBULA_KEY_PASSWORD',
            '--v1-signing-enabled', 'true', '--v2-signing-enabled', 'true', '--v3-signing-enabled', 'true',
            '--out', $Signed, $Unsigned)
    } finally {
        Remove-Item Env:NEBULA_STORE_PASSWORD, Env:NEBULA_KEY_PASSWORD -ErrorAction SilentlyContinue
    }
    Invoke-Checked $signer @('verify', $Signed)
    Write-Host "Signed $(Split-Path -Leaf $Signed) with the app signing key."
}

# The signature is made over the SHA-256 the package was checked with, and only while the file still has it.
function Write-Signature([string]$Path, [Security.Cryptography.RSACryptoServiceProvider]$Rsa, [string]$Digest) {
    $now = (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLowerInvariant()
    if (-not $Digest -or $now -ne $Digest) { throw "$(Split-Path -Leaf $Path) changed since it was checked: it is not signed (SHA-256 $now, checked $Digest)" }
    $bytes = [byte[]]@(for ($i = 0; $i -lt 64; $i += 2) { [Convert]::ToByte($Digest.Substring($i, 2), 16) })
    $signature = $Rsa.SignHash($bytes, [Security.Cryptography.CryptoConfig]::MapNameToOID('SHA256'))
    [IO.File]::WriteAllText("$Path.sig", [Convert]::ToBase64String($signature))
    Write-Host "Signed $(Split-Path -Leaf $Path) with the release key."
}

# Whether <file>.sig is the release key's signature over the file as it is now (a draft the workflow put a package in again
# keeps no signature made for the old one: tools/release_upload.sh; this is the check that holds when it did not).
function Test-Signature([string]$Path, [Security.Cryptography.RSACryptoServiceProvider]$Rsa) {
    try {
        $signature = [Convert]::FromBase64String([IO.File]::ReadAllText("$Path.sig").Trim())
    } catch {
        return $false
    }
    return $Rsa.VerifyData([IO.File]::ReadAllBytes($Path), [Security.Cryptography.CryptoConfig]::MapNameToOID('SHA256'), $signature)
}

# A Setup that is Authenticode-signed by this certificate with the manifest of the unsigned one, as a run leaves it that broke
# off between the two uploads: the manifest is written again from the Setup here (step 1b then sends it).
function Repair-SetupManifest([string]$Path, [string]$Thumbprint, [string]$Version) {
    $signed = Get-AuthenticodeSignature -LiteralPath $Path
    if ($signed.Status -ne 'Valid' -or $signed.SignerCertificate.Thumbprint -ne $Thumbprint) { return $false }
    Invoke-Checked python @('-X', 'utf8', '-I', (Join-Path (Split-Path -Parent $installer) 'tools\release_manifest.py'), $Path, $Version) | Out-Host
    return $true
}

# The last word on the signatures: each of these has to have its .sig on the release, and the one here has to be the release
# key's over the file. A run that left one out must not end well.
function Assert-Signatures([string[]]$Names, [string[]]$There, [string]$Folder, [Security.Cryptography.RSACryptoServiceProvider]$Rsa) {
    $bad = @($Names | Where-Object { $There -notcontains "$_.sig" -or -not (Test-Signature (Join-Path $Folder $_) $Rsa) })
    if ($bad.Count) { throw "Not signed: no verifying signature on the release of $($bad -join ', ')" }
}

# The release check on the packages as downloaded: private paths and secrets, this PC's private terms, test switches and
# parts, Nintendo file names, the ray tracer in the programs, Defender; and on the notes: no figure left to fill in, no
# empty table. -NotSignedYet: the packages' signatures are made below.
function Test-Release([string]$Folder, [string]$Notes, [string]$Record = '') {
    $more = @(if ($Record) { '-DefenderRecord', $Record })
    & powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path (Split-Path -Parent $installer) 'tools\release_check.ps1') `
        -Path $Folder -ReleaseNotes $Notes -NotSignedYet @more | Out-Host
    return $LASTEXITCODE -eq 0
}

# tools/release_finish.py's helpers: downloads and uploads beside each other, SHA-256, and tools/release_verdict.py.
function Invoke-Tool([string[]]$Arguments) {
    Invoke-Checked python (@('-X', 'utf8', '-I', (Join-Path (Split-Path -Parent $installer) 'tools\release_finish.py'), '--tool') + $Arguments)
}

# {name = SHA-256} of files of this script's folder.
function Get-Digests([string[]]$Paths) {
    $digests = @{}
    foreach ($line in @(Invoke-Tool (@('hash') + $Paths))) {
        if ($line -notmatch '^([0-9a-f]{64}) \*(.+)$') { throw "Not a SHA-256 line: $line" }
        $digests[(Split-Path -Leaf $Matches[2])] = $Matches[1]
    }
    return $digests
}

if (-not (Test-Path -LiteralPath $SigningKey)) { throw "No release key at $SigningKey" }
$publicKey = (Get-Content -LiteralPath (Join-Path $installer 'release-public-key.xml') -Raw).Trim()
$rsa = New-Object Security.Cryptography.RSACryptoServiceProvider
$rsa.PersistKeyInCsp = $false
$releaseApk = Join-Path (Split-Path -Parent $installer) 'tools\release_apk.py'
# What this run has put on the release, for the word about a run that broke off.
$sent = @()
$done = $false
$joining = $false
$folder = Join-Path ([IO.Path]::GetTempPath()) ('nebula-sign-' + [Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory $folder | Out-Null
$notesFile = "$folder.notes.md"
try {
    $rsa.FromXmlString((Get-Content -LiteralPath $SigningKey -Raw))
    if ($rsa.ToXmlString($false) -ne $publicKey) { throw 'The signing key does not match installer/release-public-key.xml.' }

    $version = $Tag -replace '^v', ''
    $prefix = if ($version.ToLowerInvariant().Contains('-beta.')) { 'Nebula-Beta' } else { 'Nebula' }
    $setup = "$prefix-Setup.exe"
    $apk = "$prefix-Android.apk"
    $unsignedApk = "$prefix-Android-unsigned.apk"
    # The AppImage is named as update_install_linux.cpp asks for it: Nebula[-Beta]-Linux-<arch>.AppImage.
    $appImage = "$prefix-Linux-x86_64.AppImage"
    $manifests = @("$prefix-Setup.exe.manifest", "$prefix-Linux-x64.tar.gz.manifest", "$appImage.manifest", "$prefix-macOS.zip.manifest")
    $packages = @($setup, $apk, "$prefix-Linux-x64.tar.gz", $appImage, "$prefix-macOS.zip")
    $assets = @(Invoke-Checked gh @('release', 'view', $Tag, '--repo', $Repository, '--json', 'assets', '--jq', '.assets[].name'))
    $upload = @()
    $commit = "$(Invoke-Checked gh @('api', "repos/$Repository/commits/$Tag", '--jq', '.sha'))".Trim()
    # Every package and its manifest, at once: from -CachedDir (copied here), else downloaded. An unsigned app beside a signed one
    # is the newer (the workflow ran again): it is the one taken.
    $taken = @($packages | ForEach-Object { if ($_ -eq $apk -and $assets -contains $unsignedApk) { $unsignedApk } else { $_ } } | Where-Object { $assets -contains $_ })
    $fetch = @($taken) + @($taken | ForEach-Object { "$_.manifest" } | Where-Object { $assets -contains $_ })
    $said = @{}
    if ($Checked) {
        foreach ($line in [IO.File]::ReadAllLines($Checked)) {
            if ($line -notmatch '^([0-9a-f]{64}) \*([\w.-]+)$') { throw "$Checked is no list of checked files: $line" }
            $said[$Matches[2]] = $Matches[1]
        }
    }
    if ($CachedDir) {
        $expected = @($said.Keys | Where-Object { $assets -contains $_ })
        $there = @(Get-ChildItem -LiteralPath $CachedDir -Force | ForEach-Object { $_.Name })
        $extra = @($there | Where-Object { $expected -notcontains $_ })
        $gone = @($expected | Where-Object { $there -notcontains $_ })
        if ($extra.Count -or $gone.Count) { throw "Nothing was signed. $CachedDir is not the dry run's: extra: $($extra -join ', '); missing: $($gone -join ', ')" }
        foreach ($name in $expected) { Copy-Item -LiteralPath (Join-Path $CachedDir $name) -Destination (Join-Path $folder $name) }
        $fetch = @($fetch | Where-Object { $expected -notcontains $_ })
    }
    if ($fetch.Count) { Invoke-Tool (@('fetch', $Repository, $Tag, $folder) + $fetch) | Out-Null }
    $digest = @{}
    $present = @(Get-ChildItem -LiteralPath $folder -File | ForEach-Object { $_.FullName })
    if ($present.Count) { $digest = Get-Digests $present }
    foreach ($name in @($digest.Keys)) {
        if ($said.ContainsKey($name) -and $digest[$name] -ne $said[$name]) { throw "Nothing was signed. $name is not the file the run checked (SHA-256 $($digest[$name]), checked $($said[$name]))" }
    }
    if ($AuthenticodeCert -and ($taken -contains $setup) -and $digest.ContainsKey("$setup.manifest") -and
        $assets -notcontains "$setup.sig" -and $assets -notcontains "$setup.manifest.sig") {
        if (Repair-SetupManifest (Join-Path $folder $setup) (Get-AuthenticodeCertificate $AuthenticodeCert).Thumbprint $version) {
            $digest["$setup.manifest"] = (Get-Digests @(Join-Path $folder "$setup.manifest"))["$setup.manifest"]
        }
    }
    # Every package on the release, tested as it is, before anything is signed. The app is tested by the programs in it: its unsigned file
    # and its signed one hold the same. All packages are judged at once.
    $judged = @()
    foreach ($name in $taken) {
        $file = Join-Path $folder $name
        if ($name -eq $unsignedApk) {
            New-Item -ItemType Directory -Force "$folder.tested" | Out-Null
            $file = Join-Path "$folder.tested" $apk
            Copy-Item -LiteralPath (Join-Path $folder $name) -Destination $file
        }
        $known = $name -replace '-unsigned', ''
        if ($SkipEvidence) { Write-Host "$known is signed without the evidence of its tests (-SkipEvidence)." }
        else { $judged += "$known=$file" }
        if ($assets -contains "$name.manifest") {
            # The manifest is what an update takes the package by: it has to be this file's.
            $lines = @(Get-Content -LiteralPath (Join-Path $folder "$name.manifest"))
            $hashed = ($lines | Where-Object { $_ -like 'sha256=*' }) -replace '^sha256=', ''
            $size = ($lines | Where-Object { $_ -like 'size=*' }) -replace '^size=', ''
            $asset = ($lines | Where-Object { $_ -like 'asset=*' }) -replace '^asset=', ''
            if ($hashed -ne $digest[$name] -or $size -ne "$((Get-Item -LiteralPath (Join-Path $folder $name)).Length)" -or
                $asset -ne $name) { throw "$name.manifest names another file than $name (asset $asset, size $size, sha256 $hashed)" }
        }
    }
    $untested = @(if ($judged.Count) { Invoke-Tool (@('verdicts', $commit, $Evidence) + $judged) })
    if ($untested.Count) { throw "Nothing was signed. Not tested as they are: $($untested -join ', ') (tools/release_verdict.py)" }
    # The text the release is published with is the draft's own, which a later change of the notes file does not reach.
    Set-Content -LiteralPath $notesFile -Encoding UTF8 -Value @(Invoke-Checked gh @('release', 'view', $Tag, '--repo', $Repository, '--json', 'body', '--jq', '.body'))
    if (-not (Test-Release $folder $notesFile $DefenderRecord)) { throw 'Nothing was signed: the release check refused the packages or the notes (tools/release_check.ps1).' }

    # 1. The Android app. An unsigned one is signed, and replaces a signed app made from an older build.
    if ($assets -contains $unsignedApk) {
        if (-not $AndroidSigning) { throw "$unsignedApk needs the app signing key: pass -AndroidSigning <signing.properties>" }
        if ($assets -contains $apk) { Write-Host "$unsignedApk is newer than $apk (the workflow ran again): it replaces it." }
        Sign-Apk (Join-Path $folder $unsignedApk) (Join-Path $folder $apk) (Read-Properties $AndroidSigning)
        $digest[$apk] = (Get-Digests @(Join-Path $folder $apk))[$apk]
        if ($WholeApp) {
            Invoke-Tool @('send', $Repository, $Tag, (Join-Path $folder $apk))
            $sent += $apk
        } else {
            # GitHub joins it while the other packages are signed below; the app is waited for after that.
            $joinState = "$folder.join.json"
            $joining = $true
            Invoke-Checked python @('-X', 'utf8', '-I', $releaseApk, 'put', $Tag, (Join-Path $folder $apk),
                                    '--unsigned', (Join-Path $folder $unsignedApk), '--repo', $Repository, '--no-wait', $joinState)
        }
    } elseif ($assets -contains $apk) {
        Invoke-Checked (Find-ApkSigner) @('verify', (Join-Path $folder $apk))
        Write-Host "$apk is signed already (apksigner verifies it)."
    }

    # 1b. Setup's Authenticode signature, before the release-key signatures over Setup and its manifest.
    if ($AuthenticodeCert -and ($assets -contains $setup)) {
        if (($assets -contains "$setup.sig") -or ($assets -contains "$setup.manifest.sig")) {
            Write-Host "$setup has its release-key signature already: its Authenticode signature is left as it is."
        } else {
            $local = Join-Path $folder $setup
            if ((Get-AuthenticodeSignature -LiteralPath $local).Status -eq 'Valid') {
                Write-Host "$setup is signed with Authenticode already."
            } else {
                Invoke-Authenticode @($local) $AuthenticodeCert $TimestampServer
                Invoke-Tool @('send', $Repository, $Tag, $local)
                $sent += $setup
            }
            # The manifest names the file as it is now: written again, it agrees with the signed Setup.
            Invoke-Checked python @('-X', 'utf8', '-I', (Join-Path (Split-Path -Parent $installer) 'tools\release_manifest.py'), $local, $version)
            Invoke-Tool @('send', $Repository, $Tag, "$local.manifest")
            $sent += "$setup.manifest"
            $new = Get-Digests @($local, "$local.manifest")
            $digest[$setup] = $new[$setup]
            $digest["$setup.manifest"] = $new["$setup.manifest"]
            if ($assets -notcontains "$setup.manifest") { $assets += "$setup.manifest" }
        }
    }

    # 2. The release-key signatures. One there already is checked against the file as it is now, and made again if it is
    # another file's (a package the workflow put there again after an earlier signing). First everything but the app, which
    # GitHub is still joining; the app's signature once it is there.
    $missing = @()
    $addSignatures = {
        param([string[]]$Names)
        $upload = @()
        $sigs = @($Names | Where-Object { $assets -contains $_ -and $assets -contains "$_.sig" } | ForEach-Object { "$_.sig" })
        if ($sigs.Count) { Invoke-Tool (@('fetch', $Repository, $Tag, $folder) + $sigs) | Out-Null }
        foreach ($name in $Names) {
            if ($assets -notcontains $name) { Write-Host "Not on $Tag yet (run this again once the release workflow adds it): $name"; $missing += $name; continue }
            $local = Join-Path $folder $name
            if ($assets -contains "$name.sig") {
                if (Test-Signature $local $rsa) { Write-Host "$name.sig is there already and is this file's."; continue }
                Write-Host "$name.sig there is not this file's (it was made for an older $name): signed again."
            }
            if ($name.EndsWith('.manifest')) {
                # A manifest names this release's version: one for another release would be refused by every update.
                $named = ((Get-Content -LiteralPath $local) | Where-Object { $_ -like 'version=*' }) -replace '^version=', ''
                if ($named -ne $version) { throw "$name names version $named, not $version" }
            }
            Write-Signature $local $rsa $digest[$name]
            $upload += "$local.sig"
        }
        if ($upload.Count) {
            Invoke-Tool (@('send', $Repository, $Tag) + $upload)
            $sent += @($upload | ForEach-Object { Split-Path -Leaf $_ })
            Write-Host "Uploaded $($upload.Count) signatures to $Tag."
        }
    }
    . $addSignatures (@($setup) + $manifests)
    if ($joining) {
        # It throws, and the unsigned app stays, unless the draft then holds the app with the SHA-256 it has here.
        Invoke-Checked python @('-X', 'utf8', '-I', $releaseApk, 'wait', $Tag, (Join-Path $folder $apk), '--state', $joinState, '--repo', $Repository)
        $joining = $false
        $sent += $apk
    }
    if ($assets -contains $unsignedApk) {
        Invoke-Checked gh @('release', 'delete-asset', $Tag, $unsignedApk, '--repo', $Repository, '--yes')
        $assets = @($assets | Where-Object { $_ -ne $unsignedApk -and $_ -ne $apk }) + $apk
    }
    . $addSignatures @($apk)

    # 3. The packages' SHA-256.
    $present = @($packages | Where-Object { $assets -contains $_ })
    $sums = foreach ($name in $present) {
        if (-not $digest.ContainsKey($name)) { throw "$name has no SHA-256 here" }
        '{0} *{1}' -f $digest[$name], $name
    }
    if ($present.Count) {
        $sumsFile = Join-Path $folder 'SHA256SUMS'
        [IO.File]::WriteAllText($sumsFile, (($sums -join "`n") + "`n"), (New-Object Text.UTF8Encoding $false))
        Invoke-Tool @('send', $Repository, $Tag, $sumsFile)
        $sent += 'SHA256SUMS'
        Write-Host "SHA256SUMS lists $($present.Count) packages."
    }
    $there = @(Invoke-Checked gh @('release', 'view', $Tag, '--repo', $Repository, '--json', 'assets', '--jq', '.assets[].name'))
    Assert-Signatures @(@($setup, $apk) + $manifests | Where-Object { $assets -contains $_ }) $there $folder $rsa
    $done = $true
    # Not ready while a package or its manifest is not there: the draft is not to be published yet.
    if ($missing.Count) { throw "Not ready to publish: $Tag has no $($missing -join ', ') yet. Run this again once the release workflow adds them." }
    Write-Host "The release is still a draft: gh release edit $Tag --repo $Repository --draft=false publishes it."
}
finally {
    $rsa.Dispose()
    if (-not $done) {
        if ($joining -and (Test-Path -LiteralPath $joinState)) {
            try { Invoke-Checked python @('-X', 'utf8', '-I', $releaseApk, 'stop', $Tag, '--state', $joinState, '--repo', $Repository) }
            catch { Write-Host "The join on GitHub could not be cancelled: $_" }
        }
        if ($sent.Count -or $joining) {
            Write-Host "HALF SIGNED: $Tag is not ready to publish. This run put on it: $(if ($sent.Count) { $sent -join ', ' } else { 'no finished file' }). Run this again."
        }
    }
    Remove-Item -LiteralPath "$folder.join.json" -Force -ErrorAction SilentlyContinue
    Remove-Item -LiteralPath $folder -Recurse -Force -ErrorAction SilentlyContinue
    Remove-Item -LiteralPath "$folder.tested" -Recurse -Force -ErrorAction SilentlyContinue
    Remove-Item -LiteralPath $notesFile -Force -ErrorAction SilentlyContinue
}
