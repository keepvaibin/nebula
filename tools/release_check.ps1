# release_check.ps1 -Path <folder> [-Installer <file>...] [-Allow <file>] [-RequireSigned] [-SkipDefender] [-SkipSource] [-NoPrivateTerms] [-NotSignedYet] [-ReleaseNotes <file>...] [-DefenderRecord <file>]
# release_check.ps1 -SourceOnly [-NoPrivateTerms]
# The gate every release folder passes before it is published: release.yml runs it on every package before it puts it on
# the release, and installer/sign-release.ps1 runs it on the release's packages before it signs any. It checks, and exits 1
# listing each failure:
#   1. One build. No production source (native, runtime, platform; tools/ and *_tests.* are test code) names
#      NEBULA_DEV, NEBULA_RELEASE or a test option (NEBULA_OPTION_TEST_), or includes tools/test_driver; no CMake file
#      defines either name.
#   1b. By name, among -Path's files and the entries of every package and archive: no test part (the test extension
#      nebula_test_extension, the game half luma-test, a unit test program galaxy_*_tests), no Nintendo game file (a
#      disc image, the disc's own files, the game's archives, models, sounds and movies, or a packed game, game.pak) and
#      no library of NVIDIA's or Intel's (DLSS, Streamline, XeSS, the denoiser plug-in): players download those, the
#      plug-in as nebula-nrd-<system>.zip, the one place it may be in.
#   1c. Every Windows and Linux program that draws with Direct3D 12 or Vulkan (Nebula.exe, NebulaVk.exe, the Linux
#      nebula) holds the ray tracer: the text its code prints about the tracer's development shaders is only in a program
#      built with the tracer's shaders.
#   2. Every file of -Path and every -Installer file, as bytes (ASCII and UTF-8 text) and as UTF-16 text, holds none of
#      the following. A zip-format file (.zip, .apk, .jar, .nupkg, .aar, .luma) and a tar file (.tar, .tar.gz, .tgz: the
#      Linux package) are read as their entries' names and unpacked contents, an AppImage as the files of its file system
#      (unpacked by 7-Zip; without 7-Zip it fails), and a PNG (by its signature) as its text chunks (tEXt, zTXt, iTXt),
#      since compressed bytes are arbitrary. An archive that does not open, or of a kind nothing here reads (.tar.xz, .7z,
#      .dmg, ...), fails: its files were not checked. The checks: a test's environment name (the
#      prefixes below: GALAXY_TEST_, NEBULA_OPTION_TEST_, NEBULA_TEST_, NEBULA_DEV and others), a Windows or Unix user-profile path (drive:\Users\<name>\, /Users/<name>/, /home/<name>/), an
#      e-mail address other than a GitHub noreply one (a one-letter name right after a control byte is binary data, such
#      as a float constant's last byte "@" before a string, after a tab or a line's end only with another control
#      byte close before it, and a name right after another "@" is part of a decorated C++ name; the sums of a Mac program's pages in its code signature are left out, each held to its page first; a license
#      text's own authors are theirs to name: a file in a
#      licenses folder, or named LICENSE, NOTICE, COPYING or THIRD-PARTY-NOTICES), a MAC address (six hex pairs joined by colons or
#      hyphens, three hex quads joined by dots, or 12 hex digits after "mac"/"bdaddr"/"bluetooth"), or a personal term from the release key's
#      private-terms.txt (one per line; kept out of the repository, so no name is ever written here; -NoPrivateTerms
#      leaves them out, for a machine that does not hold that file, and says so). A finding prints
#      its kind, file and offset with the private part masked. tools/release_check_allow.txt lists literal match texts
#      to let through, each a third-party project's own address with where it comes from; -Allow names a local file of
#      more (one per line, # starts a comment).
#      The same personal-detail checks (paths, e-mail, MAC, private terms; not the environment names, which the test tools hold
#      on purpose) run over every text file git tracks in this repository, except third_party/ and docs/licenses/ (their authors'
#      details). There a path, e-mail or MAC finding is let through when its line or the line above it says
#      "release-check: allow": a test's made-up text, marked where it is written.
#      The sources (1 and these files) are checked alone, with no package, by -SourceOnly, in Windows PowerShell and in PowerShell 7 on any
#      system: the first job of check.yml and release.yml (tools/preflight.py), before anything is compiled. -SkipSource
#      leaves them out: release.yml's package checks, which run only after that job passed on the same commit.
#      An .exe with a PAYLOAD resource (Nebula Setup's zip of what it installs), named by -Installer or lying in -Path, is an
#      installer: its entries are unpacked and checked as shipped files by 2, 3 and 5, its own bytes are read with the
#      payload's left out (read as zeros), and its .sig is held to 4's rule. A file both in -Path and named by -Installer
#      is checked once.
#   3. Every .exe and .dll carries version information (product, file version, description), and none is a .NET
#      assembly (1.0.0 and 1.0.1, built with .NET, were flagged by antivirus programs; 1.0.2's native ones were not).
#      Nebula's own programs also carry their company, product version and original file name, a manifest that asks for no
#      administrator (asInvoker), and no source or debug file's path of the machine that built them: a program that says
#      nothing about itself is one more thing an antivirus program holds against it.
#   4. Signatures. Authenticode of every .exe, .dll and .msi: Valid passes; NotSigned is reported as "unsigned" and is
#      not a failure (it is with -RequireSigned, for the Nebula-owned files); any other state (hash mismatch, untrusted)
#      is a failure. Each -Installer file's release-key signature (<file>.sig, RSA SHA-256 over the file, checked against
#      installer/release-public-key.xml): a .sig that does not verify is a failure; a missing .sig is a failure when
#      signing is configured (the release key's private file exists where installer/build-native-setup.ps1 looks for it,
#      or -RequireSigned is given) and otherwise reported "unsigned" (updates will not run it). Only the existence of the
#      private key file is tested; no key is read or written here. Each package manifest of -Path (<package>.manifest,
#      tools/release_manifest.py) must name the package beside it with its size and SHA-256, and its <package>.manifest.sig
#      is held to the same rule as an installer's .sig. -NotSignedYet (installer/sign-release.ps1, which runs this before it
#      signs) reports a missing .sig as "unsigned"; one that is there still has to verify.
#   5. Microsoft Defender finds nothing in any file (tools/defender_scan.ps1: a file it did not scan is a failure too);
#      -SkipDefender leaves this out. Each file is asked about by itself (in a folder's scan a file Defender excludes would be
#      passed over without a word), eight scanners beside each other. -DefenderRecord writes down a clean scan (the files'
#      SHA-256 and Defender's definition version), and a later run given the same record scans nothing only when both are the
#      same again. The record belongs in a folder only this session writes (tools/release_finish.py).
# The bytes are read by tools/release_scan.py (Python 3, one process for each processor).
param(
    [string]$Path = "",
    [string[]]$ReleaseNotes = @(),
    [string[]]$Installer = @(),
    [string]$Allow = "",
    [switch]$RequireSigned,
    [switch]$SkipDefender,
    [switch]$SkipSource,
    [switch]$SourceOnly,
    [switch]$NoPrivateTerms,
    [switch]$NotSignedYet,
    [string]$DefenderRecord = ""
)
$ErrorActionPreference = "Stop"
$failures = New-Object System.Collections.Generic.List[string]
$notes = New-Object System.Collections.Generic.List[string]
$repo = Split-Path -Parent $PSScriptRoot

# ---- 0. The release's notes (-ReleaseNotes; alone, without -Path, nothing else is checked) ----------------------------
# The text a release is published with holds no figure still to be filled in (a "...-TBD" mark) and no table without its
# figures: no rows under the heading, or a row with an empty cell. It has the short summary the game's update notice shows.
$supportLine = "Nebula will always be free. If you'd like to support keepvaibin, you can do so at https://keepvaibin.com/donate"
foreach ($page in $ReleaseNotes) {
    if (-not (Test-Path -LiteralPath $page -PathType Leaf)) { $failures.Add("${page}: no such release notes file"); continue }
    $name = Split-Path -Leaf $page
    $lines = @(Get-Content -LiteralPath $page -Encoding UTF8)
    for ($i = 0; $i -lt $lines.Count; $i++) {
        if ($lines[$i] -cmatch '[A-Z0-9-]*\bTBD\b') { $failures.Add("$name line $($i + 1): a figure is still to be filled in ($($Matches[0]))") }
        if ($i -eq 0 -or $lines[$i] -notmatch '^\s*\|[\s:|-]+\|\s*$' -or $lines[$i - 1] -notmatch '^\s*\|') { continue }
        $rows = 0
        for ($j = $i + 1; $j -lt $lines.Count -and $lines[$j] -match '^\s*\|'; $j++) {
            $rows++
            if (@($lines[$j].Trim().Trim('|').Split('|') | Where-Object { $_.Trim() -eq "" }).Count) {
                $failures.Add("$name line $($j + 1): a table row with an empty cell")
            }
        }
        if ($rows -eq 0) { $failures.Add("$name line $($i + 1): an empty table") }
    }
    # The block Nebula's own update notice shows its players in place of the whole page (plain_notes, runtime/src/update/
    # update.cpp): the first one, whole in the notice's room (kNotesUnits and kNotesLines, galaxy/ui/launcher_model.h).
    $block = [regex]::Match(($lines -join "`n"), '(?s)<!--[ \t]*nebula-summary[ \t]*-->(.*?)<!--[ \t]*/nebula-summary[ \t]*-->')
    if (-not $block.Success) {
        $failures.Add("${name}: no summary for the game's update notice (<!-- nebula-summary --> ... <!-- /nebula-summary -->; docs/releasing.md)")
        continue
    }
    $summary = $block.Groups[1].Value.Trim()
    if ($summary -eq "") { $failures.Add("${name}: the summary between the nebula-summary marks is empty"); continue }
    if ($summary.Length -gt 1500) { $failures.Add("${name}: the summary has $($summary.Length) characters; the game's update notice shows 1500") }
    $summaryLines = $summary.Split("`n").Count
    if ($summaryLines -gt 48) { $failures.Add("${name}: the summary has $summaryLines lines; the game's update notice shows 48") }
    if (-not $summary.EndsWith($supportLine, [StringComparison]::Ordinal)) {
        $failures.Add("${name}: the summary does not end with the line: $supportLine")
    } elseif ($summary.Length -eq $supportLine.Length) {
        $failures.Add("${name}: the summary names no change of this version")
    }
}
if ($SourceOnly -and ($Path -or $SkipSource -or $Installer.Count)) { Write-Output "release_check: -SourceOnly checks the sources and nothing else"; exit 1 }
if (-not $Path -and -not $SourceOnly) {
    if (-not $ReleaseNotes.Count) { $failures.Add("nothing to check: give -Path or -ReleaseNotes") }
    if ($failures.Count -ne 0) {
        Write-Output "release_check: $($failures.Count) failure(s) in the release notes"
        $failures | ForEach-Object { Write-Output "  $_" }
        exit 1
    }
    Write-Output "release_check: the release notes passed (no figure still to be filled in, no empty table, the update notice's summary)"
    exit 0
}

# ---- 1. One build ------------------------------------------------------------------------------------------------------
foreach ($folder in @($(if (-not $SkipSource) { "native", "runtime", "platform" }))) {
    $root = Join-Path $repo $folder
    if (-not (Test-Path -LiteralPath $root)) { $failures.Add("$folder is missing"); continue }
    # Filtered by Where-Object: Windows PowerShell 5.1 ignores -Include together with -LiteralPath and lists every file.
    foreach ($source in Get-ChildItem -LiteralPath $root -Recurse -File |
                        Where-Object { $_.Extension -in ".cpp", ".h", ".hpp", ".c", ".inc", ".mm", ".kt", ".java" }) {
        $relative = $source.FullName.Substring($repo.Length + 1)
        if ($source.BaseName -like "*_tests" -or $relative -match '(^|[\\/])third_party[\\/]') { continue }
        $text = [IO.File]::ReadAllText($source.FullName)
        foreach ($name in @("NEBULA_DEV", "NEBULA_RELEASE", "NEBULA_OPTION_TEST_", "tools/test_driver")) {
            if ($text.Contains($name)) { $failures.Add("$relative names ${name}: a release and a test run use the same source") }
        }
    }
}
foreach ($cmake in $(if (-not $SkipSource) { Get-ChildItem -LiteralPath $repo -Recurse -File |
                   Where-Object { ($_.Name -eq "CMakeLists.txt" -or $_.Extension -eq ".cmake") -and
                                  $_.FullName.Substring($repo.Length) -notmatch '[\\/](third_party[\\/]|build)' } })) {
    $text = [IO.File]::ReadAllText($cmake.FullName)
    if ($text -match 'NEBULA_DEV|NEBULA_RELEASE') {
        $failures.Add("$($cmake.FullName.Substring($repo.Length + 1)) defines a build kind: there is one build")
    }
}

# ---- 2. What may not be in any shipped file ------------------------------------------------------------------------
$prefixes = @("GALAXY_TEST_", "NEBULA_OPTION_TEST_", "NEBULA_TEST_", "NEBULA_DEV", "GALAXY_TRACE_", "GALAXY_DUMP_", "GALAXY_EXPORT_", "GALAXY_DEBUG_", "GALAXY_INPUT_",
              "GALAXY_PRESENT_SNAPSHOT", "GALAXY_INTERP_SNAPSHOT", "GALAXY_AUDIO_WAV", "GALAXY_HIDE_WINDOW",
              "GALAXY_BOOT_FAST", "GALAXY_PROFILE_GAME", "GALAXY_INSPECT_", "GALAXY_CRASH_DUMP_DIR", "GALAXY_VK_")
$termsFile = ""
$privateTerms = Join-Path "$(if ($env:USERPROFILE) { $env:USERPROFILE } else { $HOME })" (Join-Path ".nebula-release-key" "private-terms.txt")
if ($NoPrivateTerms) {
    $notes.Add("the personal terms were not checked here (-NoPrivateTerms): installer/sign-release.ps1 checks them before it signs")
} elseif (Test-Path -LiteralPath $privateTerms) {
    $termsFile = $privateTerms
} else {
    $failures.Add("$privateTerms is missing: the personal terms were not checked")
}
$allowed = New-Object System.Collections.Generic.List[string]
foreach ($line in Get-Content -LiteralPath (Join-Path $PSScriptRoot "release_check_allow.txt")) {
    $t = $line.Trim(); if ($t -ne "" -and -not $t.StartsWith("#")) { $allowed.Add($t) }
}
if ($Allow -ne "") {
    if (-not (Test-Path -LiteralPath $Allow)) { $failures.Add("-Allow file $Allow is missing") }
    else { foreach ($line in Get-Content -LiteralPath $Allow) { $t = $line.Trim(); if ($t -ne "" -and -not $t.StartsWith("#")) { $allowed.Add($t) } } }
}

# tools/release_scan.py reads the bytes. $Items: path, label, and skipAt/skipLength for bytes read as zeros. Returns
# @{ item's number = its findings }; a scan that did not run to its end is a failure, never a pass.
function Invoke-Scan($Items, [bool]$PackageRules, [bool]$LineMarkers) {
    $findings = @{}
    $names = if ($env:OS -eq "Windows_NT") { "python", "python3" } else { "python3", "python" }
    $python = @($names | ForEach-Object { Get-Command $_ -CommandType Application -ErrorAction SilentlyContinue } | Select-Object -First 1)
    if (-not $python.Count) { $failures.Add("Python 3 was not found: no file was read (tools/release_scan.py)"); return $findings }
    $work = Join-Path ([IO.Path]::GetTempPath()) ("nebula-release-scan-" + [Guid]::NewGuid().ToString("N"))
    New-Item -ItemType Directory $work | Out-Null
    try {
        $job = @{ items = @($Items); prefixes = @(if ($PackageRules) { $prefixes }); allow = @($allowed.ToArray()); termsFile = $termsFile
                  lineMarkers = $LineMarkers; packageRules = $PackageRules }
        [IO.File]::WriteAllText((Join-Path $work "job.json"), (ConvertTo-Json -InputObject $job -Depth 4 -Compress), (New-Object Text.UTF8Encoding $false))
        $ErrorActionPreference = "Continue"
        $said = & $python[0].Source -X utf8 -I (Join-Path $PSScriptRoot "release_scan.py") (Join-Path $work "job.json") (Join-Path $work "found.txt") 2>&1 |
            ForEach-Object { "$_" }
        $code = $LASTEXITCODE
        $ErrorActionPreference = "Stop"
        $lines = @(if (Test-Path -LiteralPath (Join-Path $work "found.txt")) { Get-Content -LiteralPath (Join-Path $work "found.txt") -Encoding UTF8 })
        if ($code -ne 0 -or -not $lines.Count -or $lines[$lines.Count - 1] -ne "scanned $(@($Items).Count)") {
            $failures.Add("tools/release_scan.py did not run to its end (exit $code): $(@($said | Select-Object -Last 3) -join ' ')")
            return $findings
        }
        for ($i = 0; $i -lt $lines.Count - 1; $i++) {
            $at, $finding = $lines[$i].Split("`t", 2)
            if (-not $findings.ContainsKey([int]$at)) { $findings[[int]$at] = New-Object System.Collections.Generic.List[string] }
            $findings[[int]$at].Add($finding)
        }
        return $findings
    } finally {
        Remove-Item -LiteralPath $work -Recurse -Force -ErrorAction SilentlyContinue
    }
}

# ---- 2b. The files git tracks --------------------------------------------------------------------------------------------
if ($SkipSource) {
    $notes.Add("the sources were not checked here (-SkipSource): -SourceOnly checks them")
} else {
    $gitExe = if ($env:ProgramFiles) { Join-Path $env:ProgramFiles "Git\cmd\git.exe" } else { "" }
    if ($gitExe -eq "" -or -not (Test-Path -LiteralPath $gitExe)) {
        $found = Get-Command git -ErrorAction SilentlyContinue
        $gitExe = if ($null -ne $found) { $found.Source } else { "" }
    }
    if ($gitExe -eq "") {
        $failures.Add("git was not found: the tracked files were not checked for personal names, paths, e-mail or Bluetooth addresses")
    } else {
        $tracked = @(& $gitExe -c core.quotepath=false -C $repo ls-files)
        if ($LASTEXITCODE -ne 0 -or $tracked.Count -eq 0) {
            $failures.Add("git ls-files failed: the tracked files were not checked")
        } else {
            $vendored = 0
            $unread = 0
            $read = New-Object System.Collections.Generic.List[string]
            $names = New-Object System.Collections.Generic.List[string]
            $binaryName = '\.(png|jpe?g|gif|ico|webp|ttf|otf|woff2?|zip|7z|gz|bin|dds|ktx2?|mp4|ogg|wav|jar|aar|dll|exe|lib|a|so|pdf)$'
            foreach ($relative in $tracked) {
                if ($relative -like "third_party/*" -or $relative -like "docs/licenses/*" -or $relative -match $binaryName) { $vendored++; continue }
                $full = Join-Path $repo $relative
                if (-not (Test-Path -LiteralPath $full -PathType Leaf)) { $unread++; continue }
                $read.Add($full); $names.Add("source " + $relative)
            }
            $sources = @(for ($i = 0; $i -lt $read.Count; $i++) { @{ path = $read[$i]; label = $names[$i] } })
            $found = Invoke-Scan $sources $false $true
            foreach ($at in @($found.Keys | Sort-Object)) { foreach ($finding in $found[$at]) { $failures.Add($finding) } }
            if ($read.Count -eq 0) { $failures.Add("not one tracked file was read") }
            if ($vendored -ne 0) { $notes.Add("$vendored tracked files (third_party/, docs/licenses/, binary pictures, fonts and archives) were not scanned: they hold their authors' details or arbitrary bytes") }
            if ($unread -ne 0) { $notes.Add("$unread tracked paths could not be opened (deleted in the tree, or a name outside the console code page)") }
        }
    }
}

if ($SourceOnly) {
    foreach ($note in $notes) { Write-Output "release_check: note: $note" }
    if ($failures.Count -ne 0) {
        Write-Output "release_check: $($failures.Count) failure(s) in the sources"
        $failures | ForEach-Object { Write-Output "  $_" }
        exit 1
    }
    Write-Output "release_check: the sources passed ($($read.Count) tracked files read: one build, no user paths, e-mail or MAC addresses$(if (-not $NoPrivateTerms) { ' or personal terms' }))"
    exit 0
}

$root = (Resolve-Path -LiteralPath $Path).Path
$files = @(Get-ChildItem -LiteralPath $root -Recurse -File)
if ($files.Count -eq 0) { Write-Output "release_check: no files under $Path"; exit 1 }
$shipped = New-Object System.Collections.Generic.List[object]
foreach ($file in $files) { $shipped.Add([pscustomobject]@{ Full = $file.FullName; Label = $file.FullName.Substring($root.Length).TrimStart('\'); Installer = $false }) }
foreach ($setup in $Installer) {
    if (-not (Test-Path -LiteralPath $setup)) { $failures.Add("installer $setup is missing"); continue }
    $full = (Resolve-Path -LiteralPath $setup).Path
    # One that lies in -Path too is checked once, as the installer.
    $same = @($shipped | Where-Object { -not $_.Installer -and $_.Full -eq $full })
    foreach ($one in $same) { [void]$shipped.Remove($one) }
    $shipped.Add([pscustomobject]@{ Full = $full; Label = "installer " + [IO.Path]::GetFileName($full); Installer = $true })
}

# Nebula Setup carries what it installs as a zip in its PAYLOAD resource: the entries are unpacked to a temporary folder
# and checked as shipped files (2, 3, 3b, 5), and Setup's own bytes are read with the payload's left out, since its
# compressed bytes are arbitrary.
$payloadReader = @'
using System;
using System.IO;
using System.Runtime.InteropServices;
public static class NebulaPayload
{
    [DllImport("kernel32", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern IntPtr LoadLibraryExW(string path, IntPtr file, uint flags);
    [DllImport("kernel32", SetLastError = true)] static extern bool FreeLibrary(IntPtr module);
    [DllImport("kernel32", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern IntPtr FindResourceW(IntPtr module, string name, IntPtr type);
    [DllImport("kernel32", SetLastError = true)] static extern IntPtr LoadResource(IntPtr module, IntPtr info);
    [DllImport("kernel32", SetLastError = true)] static extern IntPtr LockResource(IntPtr data);
    [DllImport("kernel32", SetLastError = true)] static extern uint SizeofResource(IntPtr module, IntPtr info);
    // Writes the PAYLOAD resource to `target`; false when the file has none.
    public static bool Save(string exe, string target)
    {
        IntPtr module = LoadLibraryExW(exe, IntPtr.Zero, 0x00000002 | 0x00000020);  // as a data file, as an image resource
        if (module == IntPtr.Zero) throw new IOException(exe + " could not be opened as a resource file");
        try
        {
            IntPtr info = FindResourceW(module, "PAYLOAD", (IntPtr)10);
            if (info == IntPtr.Zero) return false;
            uint size = SizeofResource(module, info);
            IntPtr data = LockResource(LoadResource(module, info));
            byte[] bytes = new byte[size];
            Marshal.Copy(data, bytes, 0, (int)size);
            File.WriteAllBytes(target, bytes);
            return true;
        }
        finally { FreeLibrary(module); }
    }
    // Where the payload's bytes sit in the file (a resource is stored as it is); -1 when they are not found.
    public static long Locate(string exe, string payload)
    {
        byte[] file = File.ReadAllBytes(exe);
        byte[] p = File.ReadAllBytes(payload);
        if (p.Length == 0 || p.Length > file.Length) return -1;
        int probe = Math.Min(p.Length, 4096);
        int last = file.Length - p.Length;
        for (int at = Array.IndexOf(file, p[0], 0, last + 1); at >= 0; at = at < last ? Array.IndexOf(file, p[0], at + 1, last - at) : -1)
        {
            int i = 1;
            while (i < probe && file[at + i] == p[i]) i++;
            if (i < probe) continue;
            while (i < p.Length && file[at + i] == p[i]) i++;
            if (i == p.Length) return at;
        }
        return -1;
    }
    // A PE file linked with control flow guard (IMAGE_DLLCHARACTERISTICS_GUARD_CF).
    public static bool GuardsCalls(string path)
    {
        using (var reader = new BinaryReader(File.OpenRead(path)))
        {
            if (reader.BaseStream.Length < 0x40 || reader.ReadUInt16() != 0x5A4D) return false;
            reader.BaseStream.Position = 0x3C;
            long pe = reader.ReadUInt32();
            if (pe + 0x18 + 0x48 > reader.BaseStream.Length) return false;
            reader.BaseStream.Position = pe;
            if (reader.ReadUInt32() != 0x00004550) return false;
            reader.BaseStream.Position = pe + 0x18 + 0x46;
            return (reader.ReadUInt16() & 0x4000) != 0;
        }
    }

    // A PE file with a CLR header (data directory 14): a .NET assembly.
    public static bool IsDotNet(string path)
    {
        using (var reader = new BinaryReader(File.OpenRead(path)))
        {
            if (reader.BaseStream.Length < 0x40 || reader.ReadUInt16() != 0x5A4D) return false;
            reader.BaseStream.Position = 0x3C;
            long pe = reader.ReadUInt32();
            if (pe + 0x18 + 0x70 + 0x80 > reader.BaseStream.Length) return false;
            reader.BaseStream.Position = pe;
            if (reader.ReadUInt32() != 0x00004550) return false;
            reader.BaseStream.Position = pe + 0x18;
            ushort magic = reader.ReadUInt16();
            long directories = pe + 0x18 + (magic == 0x20B ? 0x70 : 0x60);
            reader.BaseStream.Position = directories + 14 * 8;
            return reader.ReadUInt32() != 0;
        }
    }
}
'@
if (-not ('NebulaPayload' -as [type])) { Add-Type -TypeDefinition $payloadReader }
Add-Type -AssemblyName System.IO.Compression.FileSystem
$payloadFolders = New-Object System.Collections.Generic.List[string]
# Every .exe of -Path is asked too: a Setup in the release folder is an installer whether or not -Installer names it, or its
# compressed payload would be read as text (findings in arbitrary bytes) and its entries never.
foreach ($item in @($shipped | Where-Object { $_.Full.ToLowerInvariant().EndsWith(".exe") })) {
    $folder = Join-Path ([IO.Path]::GetTempPath()) ("nebula-release-check-" + [Guid]::NewGuid().ToString("N"))
    New-Item -ItemType Directory -Force $folder | Out-Null
    $payloadFolders.Add($folder)
    $zip = Join-Path $folder "payload.zip"
    $saved = $false
    try { $saved = [NebulaPayload]::Save($item.Full, $zip) }
    catch { if ($item.Installer) { throw } }  # an .exe of -Path that is no PE image is read as bytes, as before
    if (-not $saved) {
        if ($item.Installer) { $notes.Add("$($item.Label) has no PAYLOAD resource") }
        continue
    }
    $item.Installer = $true
    $at = [NebulaPayload]::Locate($item.Full, $zip)
    if ($at -ge 0) {
        $item | Add-Member -NotePropertyName PayloadAt -NotePropertyValue $at
        $item | Add-Member -NotePropertyName PayloadLength -NotePropertyValue (Get-Item -LiteralPath $zip).Length
    } else {
        $notes.Add("$($item.Label): its payload's bytes were not found in the file, so the file was read with them")
    }
    $unpacked = Join-Path $folder "payload"
    [IO.Compression.ZipFile]::ExtractToDirectory($zip, $unpacked)
    $count = 0
    foreach ($entry in Get-ChildItem -LiteralPath $unpacked -Recurse -File) {
        $shipped.Add([pscustomobject]@{ Full = $entry.FullName; Label = "$($item.Label) > " + $entry.FullName.Substring($unpacked.Length + 1).Replace('\', '/'); Installer = $false })
        $count++
    }
    $notes.Add("$($item.Label): the $count files of its payload were checked as shipped files")
}

# An AppImage is a program with a squashfs file system after it: 7-Zip unpacks the file system, whose files are then checked
# as shipped files (the AppImage's own bytes are compressed, so read as they are they show nothing). Without 7-Zip it fails:
# a package whose files were not read does not pass. An archive of a kind nothing here reads fails the same way.
$sevenZip = Join-Path $env:ProgramFiles "7-Zip\7z.exe"
if (-not (Test-Path -LiteralPath $sevenZip)) {
    $found = Get-Command 7z -ErrorAction SilentlyContinue
    $sevenZip = if ($null -ne $found) { $found.Source } else { "" }
}
foreach ($item in @($shipped | Where-Object { $_.Full -match '\.AppImage$' })) {
    if ($sevenZip -eq "") { $failures.Add("$($item.Label): an AppImage, and 7-Zip (7z.exe), which unpacks its file system, is not installed: its files were not checked"); continue }
    $folder = Join-Path ([IO.Path]::GetTempPath()) ("nebula-release-check-" + [Guid]::NewGuid().ToString("N"))
    $payloadFolders.Add($folder)
    # A tool's words on stderr are not this script's error: its exit code says whether it did its work.
    $ErrorActionPreference = "Continue"
    # Symbolic links (.DirIcon, libSDL3.so) are not made: Windows lets only some accounts make one. Each is written below
    # as a file holding its target, which is checked like any file.
    $output = & $sevenZip x -y "-snl-" "-o$folder" $item.Full 2>&1
    $unpackedWith = $LASTEXITCODE
    $links = New-Object System.Collections.Generic.List[string]
    $entry = ""
    $entries = $false
    $fileSystemAt = [long]-1
    $fileSystemLength = [long]0
    foreach ($line in (& $sevenZip l -slt $item.Full 2>&1)) {
        if ("$line" -eq '----------') { $entries = $true }
        elseif (-not $entries -and "$line" -match '^Offset = (\d+)$') { $fileSystemAt = [long]$Matches[1] }
        elseif (-not $entries -and "$line" -match '^Physical Size = (\d+)$') { $fileSystemLength = [long]$Matches[1] }
        elseif ("$line" -match '^Path = (.*)$') { $entry = $Matches[1] }
        elseif ("$line" -match '^Mode = l') { $links.Add($entry) }
    }
    $ErrorActionPreference = "Stop"
    if ($unpackedWith -ne 0 -or -not (Test-Path -LiteralPath $folder)) {
        $failures.Add("$($item.Label): 7-Zip could not unpack the AppImage (exit $unpackedWith): $(($output | Select-Object -Last 2) -join ' ')")
        continue
    }
    foreach ($link in $links) {
        $to = Join-Path $folder $link
        New-Item -ItemType Directory -Force (Split-Path -Parent $to) | Out-Null
        # The target's bytes, as 7-Zip writes them to its output (a PowerShell pipeline would read them as text).
        $start = New-Object Diagnostics.ProcessStartInfo $sevenZip
        $start.Arguments = 'x -so "{0}" "{1}"' -f $item.Full, $link
        $start.UseShellExecute = $false
        $start.RedirectStandardOutput = $true
        $process = [Diagnostics.Process]::Start($start)
        $stream = [IO.File]::Create($to)
        try { $process.StandardOutput.BaseStream.CopyTo($stream) } finally { $stream.Dispose() }
        $process.WaitForExit()
        if ($process.ExitCode -ne 0) { $failures.Add("$($item.Label) > ${link}: 7-Zip could not read the link (exit $($process.ExitCode))") }
    }
    $count = 0
    foreach ($entry in Get-ChildItem -LiteralPath $folder -Recurse -File) {
        $shipped.Add([pscustomobject]@{ Full = $entry.FullName; Label = "$($item.Label) > " + $entry.FullName.Substring($folder.Length + 1).Replace('\', '/'); Installer = $false })
        $count++
    }
    if ($count -eq 0) { $failures.Add("$($item.Label): the AppImage unpacked to no file") }
    elseif (-not (Test-Path -LiteralPath (Join-Path $folder "nebula") -PathType Leaf)) { $failures.Add("$($item.Label): no program 'nebula' in what was unpacked: not the AppImage's file system") }
    else {
        $notes.Add("$($item.Label): the $count files of its file system were checked as shipped files")
        # The AppImage's own bytes are read with its file system's left out: compressed, they are arbitrary (they read as
        # e-mail addresses), and what they hold is checked above, unpacked. The program before them is read as it is.
        if ($fileSystemAt -gt 0 -and $fileSystemLength -gt 0 -and $fileSystemAt + $fileSystemLength -le (Get-Item -LiteralPath $item.Full).Length) {
            $item | Add-Member -NotePropertyName PayloadAt -NotePropertyValue $fileSystemAt
            $item | Add-Member -NotePropertyName PayloadLength -NotePropertyValue $fileSystemLength
        }
    }
}
foreach ($item in $shipped) {
    if ($item.Full -match '\.(tar\.(xz|bz2|zst|lz)|txz|tbz2?|7z|rar|dmg|xz|bz2|zst|cab|squashfs|sqfs)$') {
        $failures.Add("$($item.Label): an archive of a kind release_check cannot open: its files were not checked")
    }
}

$scanned = @(foreach ($item in $shipped) {
    if ($item.PSObject.Properties['PayloadAt']) { @{ path = $item.Full; label = $item.Label; skipAt = [long]$item.PayloadAt; skipLength = [long]$item.PayloadLength } }
    else { @{ path = $item.Full; label = $item.Label } }
})
$found = Invoke-Scan $scanned $true $false
$ours = '^(Nebula.*\.exe|smg_game.*\.dll|nebula[-_]import\.(exe|dll))$'
for ($at = 0; $at -lt $shipped.Count; $at++) {
    $item = $shipped[$at]
    $extension = [IO.Path]::GetExtension($item.Full).ToLowerInvariant()
    if ($extension -in @(".exe", ".dll")) {
        $info = [Diagnostics.FileVersionInfo]::GetVersionInfo($item.Full)
        if ([string]::IsNullOrWhiteSpace($info.ProductName) -or [string]::IsNullOrWhiteSpace($info.FileVersion) -or
            [string]::IsNullOrWhiteSpace($info.FileDescription)) {
            $failures.Add("$($item.Label): no version information (product, file version and description)")
        }
        if ([IO.Path]::GetFileName($item.Full) -match $ours) {
            $missing = @('CompanyName', 'ProductVersion', 'OriginalFilename' | Where-Object { [string]::IsNullOrWhiteSpace($info.$_) })
            if ($missing.Count) { $failures.Add("$($item.Label): its file details lack $($missing -join ', ')") }
            $text = [Text.Encoding]::GetEncoding(28591).GetString([IO.File]::ReadAllBytes($item.Full))
            if ($extension -eq ".exe" -and $text -notmatch '<requestedExecutionLevel\s[^>]*level\s*=\s*["'']asInvoker["'']') {
                $failures.Add("$($item.Label): no manifest that runs it as the user who started it (asInvoker)")
            }
            $built = [regex]::Matches($text, '[A-Za-z]:[\\/][\x20-\x7e]{1,240}?\.(?:cpp|cxx|cc|c|h|hpp|inc|hlsl|hlsli|rs|asm|pdb)(?![A-Za-z0-9])')
            if ($built.Count) { $failures.Add("$($item.Label): $($built.Count) paths of the machine that built it, the first $($built[0].Value)") }
        }
        # The programs that read mods, saves and the net check their indirect calls (D-43; CMakeLists.txt nebula_host_guard_link).
        if ([IO.Path]::GetFileName($item.Full) -match '^Nebula(Vk|D11)?(-x86-64-v2)?\.exe$' -and -not [NebulaPayload]::GuardsCalls($item.Full)) {
            $failures.Add("$($item.Label) is linked without control flow guard")
        }
        # 3b. Native programs only: the .NET builds of 1.0.0 and 1.0.1 were flagged, 1.0.2's native ones were not.
        if ([NebulaPayload]::IsDotNet($item.Full)) { $failures.Add("$($item.Label) is a .NET assembly: Nebula ships native programs only") }
    }
    if ($found.ContainsKey($at)) { foreach ($finding in $found[$at]) { $failures.Add($finding) } }
}

# ---- 4. Signatures ----------------------------------------------------------------------------------------------------
foreach ($item in $shipped) {
    $extension = [IO.Path]::GetExtension($item.Full).ToLowerInvariant()
    if ($extension -notin @(".exe", ".dll", ".msi")) { continue }
    $signature = Get-AuthenticodeSignature -LiteralPath $item.Full
    $name = [IO.Path]::GetFileName($item.Full)
    switch ($signature.Status.ToString()) {
        "Valid" { }
        "NotSigned" {
            if ($RequireSigned -and ($item.Installer -or $name -match $ours)) { $failures.Add("$($item.Label): unsigned (-RequireSigned)") }
            else { $notes.Add("$($item.Label): unsigned") }
        }
        default { $failures.Add("$($item.Label): Authenticode signature is $($signature.Status): $($signature.StatusMessage)") }
    }
}
$publicKeyFile = Join-Path $repo "installer\release-public-key.xml"
# Signing is configured when the release key's private file is where the installer build looks for it (only its
# existence is tested), or when -RequireSigned says it must be.
$signingConfigured = -not $NotSignedYet -and ($RequireSigned.IsPresent -or (Test-Path -LiteralPath (Join-Path $env:USERPROFILE ".nebula-release-key\nebula-release-private.xml")))
foreach ($item in $shipped) {
    if (-not $item.Installer) { continue }
    $signatureFile = $item.Full + ".sig"
    if (-not (Test-Path -LiteralPath $signatureFile)) {
        if ($signingConfigured) { $failures.Add("$($item.Label): no release-key .sig although signing is configured (updates will not run it)") }
        else { $notes.Add("$($item.Label): unsigned (no release-key .sig; updates will not run it)") }
        continue
    }
    if (-not (Test-Path -LiteralPath $publicKeyFile)) { $failures.Add("installer/release-public-key.xml is missing: $($item.Label) could not be verified"); continue }
    $rsa = New-Object System.Security.Cryptography.RSACryptoServiceProvider
    $rsa.PersistKeyInCsp = $false
    $rsa.FromXmlString((Get-Content -LiteralPath $publicKeyFile -Raw))
    try { $signatureBytes = [Convert]::FromBase64String((Get-Content -LiteralPath $signatureFile -Raw).Trim()) }
    catch { $failures.Add("$($item.Label): the .sig is not base64"); continue }
    $verified = $rsa.VerifyData([IO.File]::ReadAllBytes($item.Full), [Security.Cryptography.CryptoConfig]::MapNameToOID("SHA256"), $signatureBytes)
    if (-not $verified) { $failures.Add("$($item.Label): the release-key signature does not verify against installer/release-public-key.xml") }
}

# A package's manifest (<package>.manifest, tools/release_manifest.py; the Linux and macOS updates read it) names the package,
# its size and its SHA-256: each must be the package's beside it, and the manifest's own release-key signature
# (<package>.manifest.sig) must verify, or be missing only where signing is not configured.
foreach ($item in @($shipped | Where-Object { -not $_.Installer -and $_.Full -match '\.manifest$' -and $_.Label -notmatch ' > ' })) {
    $said = @{}
    foreach ($line in Get-Content -LiteralPath $item.Full) { if ($line -match '^([a-z0-9]+)=(.*)$') { $said[$Matches[1]] = $Matches[2] } }
    # A Windows program's side-by-side manifest (XML) is no package manifest.
    if ($said.Count -eq 0) { continue }
    $package = $item.Full.Substring(0, $item.Full.Length - ".manifest".Length)
    $packageName = [IO.Path]::GetFileName($package)
    if (-not $said.ContainsKey('asset') -or -not $said.ContainsKey('size') -or -not $said.ContainsKey('sha256') -or -not $said.ContainsKey('version')) {
        $failures.Add("$($item.Label): not a manifest of version, asset, size and sha256"); continue
    }
    if ($said['asset'] -ne $packageName) { $failures.Add("$($item.Label) names $($said['asset']), not $packageName") }
    if ($said['version'] -notmatch '^\d+\.\d+\.\d+(-beta\.\d+)?$') { $failures.Add("$($item.Label): version $($said['version']) is no release version") }
    if (-not (Test-Path -LiteralPath $package)) { $failures.Add("$($item.Label): its package $packageName is not beside it"); continue }
    if ([string](Get-Item -LiteralPath $package).Length -ne $said['size']) { $failures.Add("$($item.Label): size $($said['size']), the package has $((Get-Item -LiteralPath $package).Length) bytes") }
    if ((Get-FileHash -LiteralPath $package -Algorithm SHA256).Hash.ToLowerInvariant() -ne $said['sha256'].ToLowerInvariant()) {
        $failures.Add("$($item.Label): its SHA-256 is not the package's")
    }
    $signatureFile = $item.Full + ".sig"
    if (-not (Test-Path -LiteralPath $signatureFile)) {
        if ($signingConfigured) { $failures.Add("$($item.Label): no release-key .sig although signing is configured (updates will refuse $packageName)") }
        else { $notes.Add("$($item.Label): unsigned (no release-key .sig; updates will refuse $packageName)") }
        continue
    }
    if (-not (Test-Path -LiteralPath $publicKeyFile)) { $failures.Add("installer/release-public-key.xml is missing: $($item.Label) could not be verified"); continue }
    $rsa = New-Object System.Security.Cryptography.RSACryptoServiceProvider
    $rsa.PersistKeyInCsp = $false
    $rsa.FromXmlString((Get-Content -LiteralPath $publicKeyFile -Raw))
    try { $signatureBytes = [Convert]::FromBase64String((Get-Content -LiteralPath $signatureFile -Raw).Trim()) }
    catch { $failures.Add("$($item.Label): its .sig is not base64"); continue }
    if (-not $rsa.VerifyData([IO.File]::ReadAllBytes($item.Full), [Security.Cryptography.CryptoConfig]::MapNameToOID("SHA256"), $signatureBytes)) {
        $failures.Add("$($item.Label): its release-key signature does not verify against installer/release-public-key.xml")
    }
}

# ---- 5. Defender ------------------------------------------------------------------------------------------------------
# tools/defender_scan.ps1 on every path, its list dealt out to eight processes. Returns @{ the path's number = what it said }
# for each path not said to be clean; a path without its line (the script writes one for each, in order) is one of them.
function Invoke-Defender([string]$Script, [string[]]$Files) {
    $defects = @{}
    $work = Join-Path ([IO.Path]::GetTempPath()) ("nebula-release-defender-" + [Guid]::NewGuid().ToString("N"))
    New-Item -ItemType Directory $work | Out-Null
    try {
        $count = [Math]::Min(8, $Files.Count)
        $quoted = { param($text) "'" + $text.Replace("'", "''") + "'" }
        $running = @(for ($w = 0; $w -lt $count; $w++) {
            $numbers = @(for ($at = $w; $at -lt $Files.Count; $at += $count) { $at })
            $list = Join-Path $work "$w.txt"
            [IO.File]::WriteAllLines($list, [string[]]@($numbers | ForEach-Object { $Files[$_] }), (New-Object Text.UTF8Encoding $true))
            $command = "`$ProgressPreference = 'SilentlyContinue'; [Console]::OutputEncoding = New-Object Text.UTF8Encoding `$false; & $(& $quoted $Script) -Path @(Get-Content -LiteralPath $(& $quoted $list) -Encoding UTF8); exit `$LASTEXITCODE"
            $start = New-Object Diagnostics.ProcessStartInfo (Get-Process -Id $PID).Path
            $start.Arguments = "-NoProfile -ExecutionPolicy Bypass -EncodedCommand " + [Convert]::ToBase64String([Text.Encoding]::Unicode.GetBytes($command))
            $start.UseShellExecute = $false
            $start.RedirectStandardOutput = $true
            $start.StandardOutputEncoding = New-Object Text.UTF8Encoding $false
            $process = [Diagnostics.Process]::Start($start)
            @{ process = $process; numbers = $numbers; output = $process.StandardOutput.ReadToEndAsync() }
        })
        foreach ($one in $running) {
            $one.process.WaitForExit()
            $lines = @($one.output.Result -split "`r?`n" | Where-Object { $_.StartsWith("defender_scan: ") })
            for ($i = 0; $i -lt $one.numbers.Count; $i++) {
                if ($lines.Count -eq $one.numbers.Count -and $lines[$i].StartsWith("defender_scan: clean ")) { continue }
                $defects[$one.numbers[$i]] = if ($lines.Count -eq $one.numbers.Count) { $lines[$i] } else {
                    "Defender's verdict is missing (exit $($one.process.ExitCode)): nothing says this file was scanned" }
            }
        }
        return $defects
    } finally {
        Remove-Item -LiteralPath $work -Recurse -Force -ErrorAction SilentlyContinue
    }
}
# The SHA-256 of every file of -Path and every installer, each once: what a record of a clean scan stands for.
function Get-CheckedDigests {
    @(@(Get-ChildItem -LiteralPath $root -Recurse -File | ForEach-Object { $_.FullName }) + @($shipped | Where-Object { $_.Installer } | ForEach-Object { $_.Full }) |
        ForEach-Object { (Get-FileHash -LiteralPath $_ -Algorithm SHA256).Hash.ToLowerInvariant() } | Sort-Object -Unique) -join " "
}
if ($SkipDefender) {
    $notes.Add("Defender scan skipped (-SkipDefender)")
} else {
    $defender = Join-Path $PSScriptRoot "defender_scan.ps1"
    $definitions = ""
    $digests = ""
    $recorded = $false
    if ($DefenderRecord) {
        try { $definitions = "$((Get-MpComputerStatus).AntivirusSignatureVersion)" } catch { $definitions = "" }
        if ($definitions) {
            $digests = Get-CheckedDigests
            if (Test-Path -LiteralPath $DefenderRecord) {
                $lines = @(Get-Content -LiteralPath $DefenderRecord)
                $recorded = $lines.Count -eq 2 -and $lines[0] -eq $definitions -and $lines[1] -eq $digests
            }
        }
    }
    if ($recorded) {
        $notes.Add("Defender: these very files were scanned clean with definitions $definitions ($DefenderRecord)")
    } else {
        $defects = Invoke-Defender $defender @($shipped | ForEach-Object { $_.Full })
        for ($at = 0; $at -lt $shipped.Count; $at++) {
            if ($defects.ContainsKey($at)) { $failures.Add("$($shipped[$at].Label): $($defects[$at])") }
        }
        $clean = $defects.Count -eq 0
        if ($clean -and $digests) {
            if ((Get-CheckedDigests) -ne $digests) { $failures.Add("a file of $Path changed while Defender scanned it") }
            else { [IO.File]::WriteAllText($DefenderRecord, "$definitions`n$digests`n") }
        }
    }
}

foreach ($folder in $payloadFolders) { Remove-Item -LiteralPath $folder -Recurse -Force -ErrorAction SilentlyContinue }
foreach ($note in $notes) { Write-Output "release_check: note: $note" }
if ($failures.Count -ne 0) {
    Write-Output "release_check: $($failures.Count) failure(s) in $Path"
    $failures | ForEach-Object { Write-Output "  $_" }
    exit 1
}
Write-Output "release_check: $($shipped.Count) files passed (one build, version information, no test names, test parts or game files, user paths, e-mail or MAC addresses, the tracer, signatures, Defender)"
exit 0
