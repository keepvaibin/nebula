# release_check.ps1 -Path <folder> [-Installer <file>...] [-Allow <file>] [-RequireSigned] [-SkipDefender] [-SkipSource] [-NoPrivateTerms] [-NotSignedYet] [-ReleaseNotes <file>...]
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
#      as a float constant's last byte "@" before a string, and a name right after another "@" is part of a decorated C++
#      name; the sums of a Mac program's pages in its code signature are left out, each held to its page first; a license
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
#      -SkipDefender leaves this out.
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
    [switch]$NotSignedYet
)
$ErrorActionPreference = "Stop"
$failures = New-Object System.Collections.Generic.List[string]
$notes = New-Object System.Collections.Generic.List[string]
$repo = Split-Path -Parent $PSScriptRoot

# ---- 0. The release's notes (-ReleaseNotes; alone, without -Path, nothing else is checked) ----------------------------
# The text a release is published with holds no figure still to be filled in (a "...-TBD" mark) and no table without its
# figures: no rows under the heading, or a row with an empty cell.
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
}
if ($SourceOnly -and ($Path -or $SkipSource -or $Installer.Count)) { Write-Output "release_check: -SourceOnly checks the sources and nothing else"; exit 1 }
if (-not $Path -and -not $SourceOnly) {
    if (-not $ReleaseNotes.Count) { $failures.Add("nothing to check: give -Path or -ReleaseNotes") }
    if ($failures.Count -ne 0) {
        Write-Output "release_check: $($failures.Count) failure(s) in the release notes"
        $failures | ForEach-Object { Write-Output "  $_" }
        exit 1
    }
    Write-Output "release_check: the release notes passed (no figure still to be filled in, no empty table)"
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
$terms = New-Object System.Collections.Generic.List[string]
$privateTerms = Join-Path "$(if ($env:USERPROFILE) { $env:USERPROFILE } else { $HOME })" (Join-Path ".nebula-release-key" "private-terms.txt")
if ($NoPrivateTerms) {
    $notes.Add("the personal terms were not checked here (-NoPrivateTerms): installer/sign-release.ps1 checks them before it signs")
} elseif (Test-Path -LiteralPath $privateTerms) {
    foreach ($line in Get-Content -LiteralPath $privateTerms) { if ($line.Trim() -ne "") { $terms.Add($line.Trim()) } }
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

$scanner = @'
using System;
using System.Collections.Generic;
using System.IO;
using System.IO.Compression;
using System.Security.Cryptography;
using System.Text;
using System.Text.RegularExpressions;

public sealed class NebulaScanOptions
{
    public string[] Prefixes = new string[0];
    public string[] Names = new string[0];
    public string[] Terms = new string[0];
    public string[] Allow = new string[0];
    public bool LineMarkers = false;  // tracked files: "release-check: allow" on a finding's line or the line above
    public bool PackageRules = false;  // shipped files: the names no release holds, and the tracer in the programs
    public int MaxPerKind = 8;
}

// Reads a file (and the entries of a zip-format file) in windows of 8 MiB that overlap by 2 KiB, as Latin-1 text (bytes, ASCII and
// UTF-8), and as UTF-16 text at both byte alignments. A finding is reported once, by the window that holds its start.
public static class NebulaReleaseScan
{
    private const int Chunk = 8 * 1024 * 1024;
    private const int Overlap = 2048;
    private static readonly Encoding Latin1 = Encoding.GetEncoding(28591);
    private static readonly TimeSpan Limit = TimeSpan.FromSeconds(120);
    private const RegexOptions Opt = RegexOptions.CultureInvariant | RegexOptions.Compiled;

    private static readonly Regex Token = new Regex("(?:GALAXY|NEBULA)_[A-Z0-9_]+", Opt, Limit);
    private static readonly Regex WinUser = new Regex(
        @"(?<![A-Za-z0-9])[A-Za-z]:[\\/]{1,2}Users[\\/]{1,2}(?!(?:Public|Default|All Users|Default User)[\\/])(?![%<{$\[])(?!(?:user|username|name|yourname|you)[\\/])[^\\/:*?""<>|\x00-\x1f]{1,64}[\\/]",
        Opt | RegexOptions.IgnoreCase, Limit);
    private static readonly Regex UnixUser = new Regex(
        @"(?<![A-Za-z0-9._~-])/(?:Users|home)/(?!(?:user|username|name|yourname|you)/)[A-Za-z0-9._-]{1,32}/", Opt, Limit);
    private static readonly Regex Email = new Regex(
        @"(?<![A-Za-z0-9._%+-])([A-Za-z0-9._%+-]{1,64})@((?:[A-Za-z0-9-]{1,63}\.){1,4}[A-Za-z]{2,24})(?![A-Za-z0-9-])", Opt, Limit);
    private static readonly Regex MacSeparated = new Regex(
        @"(?<![0-9A-Fa-f:-])[0-9A-Fa-f]{2}([:-])[0-9A-Fa-f]{2}(?:\1[0-9A-Fa-f]{2}){4}(?![0-9A-Fa-f:-])", Opt, Limit);
    private static readonly Regex MacDotted = new Regex(
        @"(?<![0-9A-Fa-f.])[0-9A-Fa-f]{4}\.[0-9A-Fa-f]{4}\.[0-9A-Fa-f]{4}(?![0-9A-Fa-f.])", Opt, Limit);
    private static readonly Regex MacBare = new Regex(
        @"(?:bd_?addr|mac(?:[ _-]?addr(?:ess)?)?|bluetooth(?: address)?)\W{1,4}([0-9a-f]{12})(?![0-9a-f])",
        Opt | RegexOptions.IgnoreCase, Limit);

    private static readonly Regex TestPart = new Regex(
        @"^(?:(?:lib)?nebula_test_extension\.[a-z]+|luma-test\.(?:dll|so|dylib)|(?:lib)?galaxy_[a-z0-9_]+_tests(?:\.exe)?)$",
        Opt | RegexOptions.IgnoreCase, Limit);
    private static readonly Regex GameFile = new Regex(
        @"^(?:boot\.bin|bi2\.bin|fst\.bin|apploader\.img|[^/]+\.(?:arc|ast|aw|baa|bmg|bnr|brres|brstm|ciso|dol|gcz|iso|nds|pak|rarc|rel|rso|rvz|sel|szs|thp|wad|wbfs|wia))$",
        Opt | RegexOptions.IgnoreCase, Limit);
    private static readonly Regex VendorPart = new Regex(
        @"^(?:nvngx_[a-z0-9_]+\.(?:dll|so)|sl\.[a-z0-9_.]+\.dll|libxess[a-z0-9_]*\.dll|(?:lib)?nebula_nrd\.(?:dll|so|dylib))$",
        Opt | RegexOptions.IgnoreCase, Limit);
    private static readonly Regex DenoiserArchive = new Regex(@"^nebula-nrd-[a-z0-9]+\.zip!(?:lib)?nebula_nrd\.[a-z]+$", Opt, Limit);
    // A program that must hold the ray tracer: the Windows programs that draw with Direct3D 12 or Vulkan, in Setup's app
    // folder (start\Nebula.exe is only the starter) or as files of a folder, and the Linux program, in the archive
    // (files/nebula) or in the AppImage.
    private static readonly Regex TracerProgram = new Regex(
        @"(?:> app/|^(?!start\\)(?:[^!>]*\\)?)Nebula(?:Vk)?(?:-x86-64-v2)?\.exe$|(?:!(?:[^!]*/)?files/|AppImage > )nebula$", Opt, Limit);
    // Only a program built with the tracer's shaders holds it (runtime/src/render/rt/rt_shaders.cpp).
    private const string TracerText = "[dev-shaders] dev/rt_shaders.bin refused";

    // A file that may not be in a release by its name alone; `name` is a path or an archive entry's name.
    public static string NameFault(string name, string label, NebulaScanOptions o)
    {
        string file = name.Replace('\\', '/').TrimEnd('/');
        file = file.Substring(file.LastIndexOf('/') + 1);
        string kind = TestPart.IsMatch(file) ? "a test part: tests attach it, a release never holds it"
                    : GameFile.IsMatch(file) ? "a Nintendo game file by its name: no release holds the game's data"
                    : VendorPart.IsMatch(file) && !DenoiserArchive.IsMatch(label)
                        ? "a library of NVIDIA's or Intel's: players download it, a package never holds it" : null;
        if (kind == null) return null;
        foreach (string allowed in o.Allow)
        {
            if (name.IndexOf(allowed, StringComparison.OrdinalIgnoreCase) >= 0) return null;
        }
        return label + ": " + kind;
    }

    private static void CheckName(string name, string label, NebulaScanOptions o, List<string> results)
    {
        string fault = o.PackageRules ? NameFault(name, label, o) : null;
        if (fault != null) results.Add(fault);
    }

    // Many files at once, on every processor; the findings come in the files' order.
    public static List<string> ScanFiles(string[] paths, string[] labels, NebulaScanOptions options)
    {
        var found = new List<string>[paths.Length];
        // The largest first and one at a time to each processor, so that none of them is started last.
        var order = new List<KeyValuePair<long, int>>();
        for (int i = 0; i < paths.Length; i++) order.Add(new KeyValuePair<long, int>(-new FileInfo(paths[i]).Length, i));
        order.Sort((x, y) => x.Key != y.Key ? x.Key.CompareTo(y.Key) : x.Value.CompareTo(y.Value));
        int next = -1;
        System.Threading.Tasks.Parallel.For(0, Environment.ProcessorCount, worker =>
        {
            int at;
            while ((at = System.Threading.Interlocked.Increment(ref next)) < order.Count)
            {
                int i = order[at].Value;
                found[i] = ScanFile(paths[i], labels[i], options);
            }
        });
        var all = new List<string>();
        foreach (List<string> one in found) all.AddRange(one);
        return all;
    }

    public static List<string> ScanFile(string path, string label, NebulaScanOptions options)
    {
        List<string> results = new List<string>();
        using (FileStream stream = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite))
        {
            ScanStream(stream, label, options, results, 0);
        }
        return results;
    }

    // A file with one byte range read as zeros: an installer's payload, whose unpacked entries are checked on their own.
    public static List<string> ScanFile(string path, string label, NebulaScanOptions options, long skipAt, long skipLength)
    {
        byte[] bytes = File.ReadAllBytes(path);
        Array.Clear(bytes, checked((int)skipAt), checked((int)skipLength));
        List<string> results = new List<string>();
        using (MemoryStream stream = new MemoryStream(bytes, false))
        {
            ScanStream(stream, label, options, results, 0);
        }
        return results;
    }

    private static bool IsZip(string name)
    {
        string lower = name.ToLowerInvariant();
        return lower.EndsWith(".zip") || lower.EndsWith(".apk") || lower.EndsWith(".jar") || lower.EndsWith(".nupkg") ||
               lower.EndsWith(".aar") || lower.EndsWith(".luma");
    }

    // A tar file, plain or gzip-compressed (the Linux package, Nebula-Linux-<arch>.tar.gz).
    private static bool IsTar(string name)
    {
        string lower = name.ToLowerInvariant();
        return lower.EndsWith(".tar.gz") || lower.EndsWith(".tgz") || lower.EndsWith(".tar");
    }

    private static void ScanStream(Stream stream, string label, NebulaScanOptions o, List<string> results, int depth)
    {
        // A zip-format file is read as its entries, a tar file as its entries, a PNG as its text chunks; their bytes as
        // they are only when they do not open as one (which is a finding of its own).
        if (depth < 2 && stream.CanSeek && IsZip(label) && ScanArchive(stream, label, o, results, depth)) return;
        if (depth < 2 && IsTar(label) && ScanTar(stream, label, o, results, depth)) return;
        if (label.EndsWith(".png", StringComparison.OrdinalIgnoreCase) || StartsAsPng(stream))
        {
            MemoryStream copy = new MemoryStream();
            stream.CopyTo(copy);
            byte[] png = copy.ToArray();
            if (ScanPngText(png, label, o, results)) return;
            stream = new MemoryStream(png);
        }
        // No longer than the file and one byte (which shows its end): thousands of small sources need no 8 MiB each.
        byte[] buffer = new byte[stream.CanSeek ? (int)Math.Max(4096, Math.Min(Chunk + Overlap, stream.Length - stream.Position + 1)) : Chunk + Overlap];
        int ahead = 0, more;
        while (ahead < 4 && (more = stream.Read(buffer, ahead, 4 - ahead)) > 0) ahead += more;
        if (ahead == 4 && StartsAsMacProgram(buffer))
        {
            MemoryStream whole = new MemoryStream();
            whole.Write(buffer, 0, ahead);
            stream.CopyTo(whole);
            PageSumsAsZeros(whole.GetBuffer(), whole.Length);
            whole.Position = 0;
            stream = whole;
            ahead = 0;
        }
        Dictionary<string, int> counts = new Dictionary<string, int>();
        bool tracer = o.PackageRules && TracerProgram.IsMatch(label);
        int carry = 0;
        long baseOffset = 0;
        while (true)
        {
            int got = ahead;
            ahead = 0;
            while (carry + got < buffer.Length)
            {
                int n = stream.Read(buffer, carry + got, buffer.Length - carry - got);
                if (n <= 0) break;
                got += n;
            }
            int length = carry + got;
            if (length == 0) break;
            bool last = carry + got < buffer.Length;
            int limit = last ? length : length - Overlap;
            string latin = Latin1.GetString(buffer, 0, length);
            if (tracer && latin.IndexOf(TracerText, StringComparison.Ordinal) >= 0) tracer = false;
            ScanText(latin, 0, 1, baseOffset, limit, label, o, results, counts, false);
            for (int align = 0; align < 2; align++)
            {
                int wideBytes = (length - align) & ~1;
                if (wideBytes <= 0) continue;
                string wide = Encoding.Unicode.GetString(buffer, align, wideBytes);
                ScanText(wide, align, 2, baseOffset, limit, label, o, results, counts, true);
            }
            if (last) break;
            Buffer.BlockCopy(buffer, length - Overlap, buffer, 0, Overlap);
            baseOffset += length - Overlap;
            carry = Overlap;
        }
        if (tracer) results.Add(label + ": holds no ray tracer: it was built without the tracer's shaders");
        foreach (KeyValuePair<string, int> pair in counts)
        {
            if (pair.Value > o.MaxPerKind) results.Add(label + ": " + pair.Key + ": " + (pair.Value - o.MaxPerKind) + " more");
        }
    }

    // Each entry's name, then its unpacked contents; false when the file does not open as a zip archive.
    private static bool ScanArchive(Stream stream, string label, NebulaScanOptions o, List<string> results, int depth)
    {
        stream.Position = 0;
        try
        {
            using (ZipArchive archive = new ZipArchive(stream, ZipArchiveMode.Read, true))
            {
                Dictionary<string, int> counts = new Dictionary<string, int>();
                foreach (ZipArchiveEntry entry in archive.Entries)
                {
                    string name = entry.FullName;
                    ScanText(name, 0, 1, 0, name.Length, label + "!" + name + " (its name)", o, results, counts, false);
                    CheckName(name, label + "!" + name, o, results);
                    if (entry.Length == 0) continue;
                    using (Stream inner = entry.Open())
                    {
                        if (IsZip(name) && entry.Length < int.MaxValue)
                        {
                            MemoryStream copy = new MemoryStream((int)entry.Length);
                            inner.CopyTo(copy);
                            copy.Position = 0;
                            ScanStream(copy, label + "!" + name, o, results, depth + 1);
                        }
                        else
                        {
                            ScanStream(inner, label + "!" + name, o, results, depth + 1);
                        }
                    }
                }
            }
            return true;
        }
        catch (InvalidDataException)
        {
            results.Add(label + ": an archive that could not be opened, its bytes were read as they are");
            stream.Position = 0;
            return false;
        }
    }

    // A tar entry's bytes, at most its size, read from the archive's stream.
    private sealed class EntryStream : Stream
    {
        private readonly Stream inner;
        private long left;
        public EntryStream(Stream inner, long size) { this.inner = inner; left = size; }
        public long Left { get { return left; } }
        public override bool CanRead { get { return true; } }
        public override bool CanSeek { get { return false; } }
        public override bool CanWrite { get { return false; } }
        public override long Length { get { throw new NotSupportedException(); } }
        public override long Position { get { throw new NotSupportedException(); } set { throw new NotSupportedException(); } }
        public override void Flush() { }
        public override long Seek(long offset, SeekOrigin origin) { throw new NotSupportedException(); }
        public override void SetLength(long value) { throw new NotSupportedException(); }
        public override void Write(byte[] buffer, int offset, int count) { throw new NotSupportedException(); }
        public override int Read(byte[] buffer, int offset, int count)
        {
            if (left <= 0) return 0;
            int n = inner.Read(buffer, offset, (int)Math.Min(count, left));
            if (n <= 0) throw new InvalidDataException("the archive ends inside an entry");
            left -= n;
            return n;
        }
    }

    private static bool ReadBlock(Stream stream, byte[] block)
    {
        int got = 0, n;
        while (got < block.Length && (n = stream.Read(block, got, block.Length - got)) > 0) got += n;
        if (got == 0) return false;
        if (got != block.Length) throw new InvalidDataException("the archive ends inside a header");
        return true;
    }

    private static void Skip(Stream stream, long count)
    {
        byte[] sink = new byte[65536];
        while (count > 0)
        {
            int n = stream.Read(sink, 0, (int)Math.Min(sink.Length, count));
            if (n <= 0) throw new InvalidDataException("the archive ends inside an entry");
            count -= n;
        }
    }

    private static string Field(byte[] block, int at, int length)
    {
        int end = at;
        while (end < at + length && block[end] != 0) end++;
        return Encoding.UTF8.GetString(block, at, end - at);
    }

    // A header's number: octal digits, or GNU's base-256 form (the top bit of its first byte set) for a large size.
    private static long Number(byte[] block, int at, int length)
    {
        if ((block[at] & 0x80) != 0)
        {
            long big = block[at] & 0x7F;
            for (int i = 1; i < length; i++) big = checked((big << 8) | block[at + i]);
            return big;
        }
        string text = Field(block, at, length).Trim(' ', '\0');
        if (text.Length == 0) return 0;
        long value = 0;
        foreach (char c in text)
        {
            if (c < '0' || c > '7') throw new InvalidDataException("a header's number is not octal");
            value = checked(value * 8 + (c - '0'));
        }
        return value;
    }

    // Each entry's name (and a link's target), then its contents; false when the file does not read as a tar archive,
    // plain or gzip-compressed. GNU long names (L) and POSIX extended headers' paths (x) name the entry after them.
    private static bool ScanTar(Stream stream, string label, NebulaScanOptions o, List<string> results, int depth)
    {
        long start = stream.CanSeek ? stream.Position : -1;
        string lower = label.ToLowerInvariant();
        bool gzip = lower.EndsWith(".gz") || lower.EndsWith(".tgz");
        Dictionary<string, int> counts = new Dictionary<string, int>();
        try
        {
            Stream tar = gzip ? (Stream)new GZipStream(stream, CompressionMode.Decompress, true) : stream;
            byte[] block = new byte[512];
            string nextName = null;
            int entries = 0;
            while (ReadBlock(tar, block))
            {
                bool empty = true;
                foreach (byte b in block) { if (b != 0) { empty = false; break; } }
                if (empty) break;
                long sum = 0;
                for (int i = 0; i < 512; i++) sum += (i >= 148 && i < 156) ? 32 : block[i];
                if (Number(block, 148, 8) != sum) throw new InvalidDataException("a header's checksum does not match");
                entries++;
                string name = Field(block, 0, 100);
                if (Field(block, 257, 5) == "ustar")
                {
                    string prefix = Field(block, 345, 155);
                    if (prefix.Length != 0) name = prefix + "/" + name;
                }
                if (nextName != null) { name = nextName; nextName = null; }
                long size = Number(block, 124, 12);
                char type = (char)block[156];
                long padding = (512 - size % 512) % 512;
                if (type == 'L' || type == 'x' || type == 'g' || type == 'K')
                {
                    if (size > 1 << 20) throw new InvalidDataException("a long name or extended header of " + size + " bytes");
                    byte[] data = new byte[size];
                    int got = 0, n;
                    while (got < size && (n = tar.Read(data, got, (int)size - got)) > 0) got += n;
                    if (got != size) throw new InvalidDataException("the archive ends inside a header's data");
                    Skip(tar, padding);
                    if (type == 'L') nextName = Field(data, 0, data.Length);
                    if (type == 'x')
                    {
                        foreach (string record in Encoding.UTF8.GetString(data).Split('\n'))
                        {
                            int space = record.IndexOf(' ');
                            if (space > 0 && record.Substring(space + 1).StartsWith("path=")) nextName = record.Substring(space + 6);
                        }
                    }
                    continue;
                }
                ScanText(name, 0, 1, 0, name.Length, label + "!" + name + " (its name)", o, results, counts, false);
                CheckName(name, label + "!" + name, o, results);
                if (type == '1' || type == '2')
                {
                    string target = Field(block, 157, 100);
                    ScanText(target, 0, 1, 0, target.Length, label + "!" + name + " (its link)", o, results, counts, false);
                }
                bool contents = type == '0' || type == '\0' || type == '7';
                if (contents && size > 0)
                {
                    EntryStream entry = new EntryStream(tar, size);
                    if (size <= 64 * 1024 * 1024)
                    {
                        // Small enough to hold: a zip or a PNG inside is read as one, which needs a seekable stream.
                        MemoryStream copy = new MemoryStream((int)size);
                        entry.CopyTo(copy);
                        copy.Position = 0;
                        ScanStream(copy, label + "!" + name, o, results, depth + 1);
                    }
                    else
                    {
                        ScanStream(entry, label + "!" + name, o, results, depth + 1);
                        Skip(entry, entry.Left);
                    }
                }
                else
                {
                    Skip(tar, size);
                }
                Skip(tar, padding);
            }
            if (entries == 0) throw new InvalidDataException("no entry");
            return true;
        }
        catch (InvalidDataException e)
        {
            results.Add(label + ": a tar archive that could not be read (" + e.Message + "), its bytes were read as they are");
            if (start >= 0) stream.Position = start;
            return false;
        }
    }

    private static void Add(string kind, string shown, long offset, string raw, string label, NebulaScanOptions o,
                            List<string> results, Dictionary<string, int> counts)
    {
        foreach (string allowed in o.Allow)
        {
            if (raw.IndexOf(allowed, StringComparison.OrdinalIgnoreCase) >= 0) return;
        }
        int count;
        counts.TryGetValue(kind, out count);
        counts[kind] = count + 1;
        if (count < o.MaxPerKind) results.Add(label + ": " + kind + " at 0x" + offset.ToString("x") + " (" + shown + ")");
    }

    private static string Hide(string raw, int keep)
    {
        return raw.Substring(0, Math.Min(keep, raw.Length)) + "*** (" + raw.Length + " chars)";
    }

    // A PNG's text chunks (tEXt, and zTXt and iTXt unpacked), where a name or path would be; false when it is no PNG.
    // A PNG by its signature, whatever its name (a test's picture kept without an extension): its compressed bytes are
    // arbitrary, so it is read as its text chunks like a .png.
    private static bool StartsAsPng(Stream stream)
    {
        if (!stream.CanSeek) return false;
        long at = stream.Position;
        byte[] head = new byte[8];
        int got = 0, n;
        while (got < 8 && (n = stream.Read(head, got, 8 - got)) > 0) got += n;
        stream.Position = at;
        return got == 8 && head[0] == 0x89 && head[1] == 0x50 && head[2] == 0x4E && head[3] == 0x47 && head[4] == 0x0D && head[5] == 0x0A
            && head[6] == 0x1A && head[7] == 0x0A;
    }

    // ---- A Mac program's code signature holds the sum of each of the program's pages: bytes like any others, among which chance puts
    // what reads as an address (2.0.1's first package held one). An entry that is its page's sum is read as zeros, as nobody can
    // write a text into one; an entry that is not, and everything else in the signature, is read like the rest of the file.
    private static uint Big(byte[] b, long at)
    {
        return ((uint)b[at] << 24) | ((uint)b[at + 1] << 16) | ((uint)b[at + 2] << 8) | b[at + 3];
    }

    private static uint Little(byte[] b, long at)
    {
        return ((uint)b[at + 3] << 24) | ((uint)b[at + 2] << 16) | ((uint)b[at + 1] << 8) | b[at];
    }

    private static bool StartsAsMacProgram(byte[] b)
    {
        uint magic = Big(b, 0);  // one processor's program (64 or 32 bits), or several in one file
        return magic == 0xCFFAEDFE || magic == 0xCEFAEDFE || magic == 0xCAFEBABE || magic == 0xCAFEBABF;
    }

    private static void PageSumsAsZeros(byte[] b, long length)
    {
        uint magic = Big(b, 0);
        if (magic != 0xCAFEBABE && magic != 0xCAFEBABF)
        {
            ProgramSums(b, 0, length, length);
            return;
        }
        bool wide = magic == 0xCAFEBABF;
        int step = wide ? 32 : 20;
        if (length < 8) return;
        uint programs = Big(b, 4);
        for (long i = 0, at = 8; i < programs && i < 16 && at + step <= length; i++, at += step)
        {
            if (wide && (Big(b, at + 8) != 0 || Big(b, at + 16) != 0)) continue;  // past 4 GB: no such file is read here
            ProgramSums(b, Big(b, at + (wide ? 12 : 8)), Big(b, at + (wide ? 20 : 12)), length);
        }
    }

    // One processor's program: its load commands name where the signature lies.
    private static void ProgramSums(byte[] b, long start, long size, long length)
    {
        if (size < 32 || start > length - size) return;
        uint magic = Big(b, start);
        if (magic != 0xCFFAEDFE && magic != 0xCEFAEDFE) return;
        long end = start + size;
        uint commands = Little(b, start + 16);
        long at = start + (magic == 0xCFFAEDFE ? 32 : 28);
        for (uint i = 0; i < commands && at + 16 <= end; i++)
        {
            uint bytes = Little(b, at + 4);
            if (bytes < 8) return;
            if (Little(b, at) == 0x1D) SignatureSums(b, start, end, start + Little(b, at + 8), Little(b, at + 12));
            at += bytes;
        }
    }

    private static void SignatureSums(byte[] b, long start, long end, long at, long size)
    {
        long stop = at + size;
        if (size < 12 || stop > end || Big(b, at) != 0xFADE0CC0) return;
        uint parts = Big(b, at + 8);
        for (long i = 0; i < parts && at + 20 + 8 * i <= stop; i++)
        {
            long d = at + Big(b, at + 16 + 8 * i);  // a code directory: the pages' sums by one algorithm
            if (d + 64 > stop || Big(b, d) != 0xFADE0C02) continue;
            long sums = d + Big(b, d + 16), limit = Big(b, d + 32);
            uint pages = Big(b, d + 28);
            int bytes = b[d + 36], kind = b[d + 37], shift = b[d + 39];
            if (Big(b, d + 8) >= 0x20300 && Big(b, d + 56) != 0) continue;  // a program past 4 GB
            if (limit > at - start || shift > 24 || !((kind == 1 && bytes == 20) || (kind == 2 && bytes == 32) || (kind == 3 && bytes == 20) || (kind == 4 && bytes == 48))) continue;
            long page = shift == 0 ? limit : 1L << shift;
            using (HashAlgorithm sum = kind == 1 ? (HashAlgorithm)SHA1.Create() : kind == 4 ? (HashAlgorithm)SHA384.Create() : SHA256.Create())
            {
                for (long n = 0; n < pages && n * page < limit && sums + (n + 1) * bytes <= stop; n++)
                {
                    byte[] own = sum.ComputeHash(b, checked((int)(start + n * page)), checked((int)Math.Min(page, limit - n * page)));
                    long entry = sums + n * bytes;
                    int same = 0;
                    while (same < bytes && own[same] == b[entry + same]) same++;
                    if (same == bytes) Array.Clear(b, checked((int)entry), bytes);
                }
            }
        }
    }

    private static bool ScanPngText(byte[] b, string label, NebulaScanOptions o, List<string> results)
    {
        if (b.Length < 8 || b[0] != 0x89 || b[1] != 0x50 || b[2] != 0x4E || b[3] != 0x47) return false;
        Dictionary<string, int> counts = new Dictionary<string, int>();
        int at = 8;
        while (at + 12 <= b.Length)
        {
            long length = ((long)b[at] << 24) | ((long)b[at + 1] << 16) | ((long)b[at + 2] << 8) | b[at + 3];
            if (at + 12 + length > b.Length) break;
            string type = Encoding.ASCII.GetString(b, at + 4, 4);
            int data = at + 8;
            byte[] text = type == "tEXt" ? Slice(b, data, (int)length)
                        : type == "zTXt" || type == "iTXt" ? ChunkText(type, b, data, (int)length) : null;
            if (text != null) ScanText(Latin1.GetString(text), 0, 1, data, text.Length, label + " (" + type + ")", o, results, counts, false);
            if (type == "IEND") break;
            at = data + (int)length + 4;
        }
        return true;
    }

    // A zTXt or iTXt chunk's keyword and text, the text unpacked when the chunk holds it compressed.
    private static byte[] ChunkText(string type, byte[] b, int data, int length)
    {
        int end = data + length;
        int nul = Array.IndexOf(b, (byte)0, data, length);
        if (nul < 0) return Slice(b, data, length);
        bool compressed;
        int at;
        if (type == "zTXt")
        {
            compressed = true;
            at = nul + 2;  // the compression method byte
        }
        else
        {
            compressed = nul + 1 < end && b[nul + 1] != 0;
            at = nul + 3;  // the compression flag and method; then the language tag and translated keyword, each ending in 0
            for (int field = 0; field < 2 && at < end; field++)
            {
                int zero = Array.IndexOf(b, (byte)0, at, end - at);
                at = zero < 0 ? end : zero + 1;
            }
        }
        if (at > end) at = end;
        byte[] body = Slice(b, at, end - at);
        if (compressed) body = Inflate(body);
        byte[] all = new byte[nul - data + 1 + body.Length];
        Buffer.BlockCopy(b, data, all, 0, nul - data);
        all[nul - data] = (byte)' ';
        Buffer.BlockCopy(body, 0, all, nul - data + 1, body.Length);
        return all;
    }

    // zlib data unpacked; as it is when it does not unpack, so nothing goes unread.
    private static byte[] Inflate(byte[] z)
    {
        if (z.Length < 2) return z;
        try
        {
            using (MemoryStream input = new MemoryStream(z, 2, z.Length - 2))
            using (DeflateStream inflate = new DeflateStream(input, CompressionMode.Decompress))
            using (MemoryStream output = new MemoryStream())
            {
                inflate.CopyTo(output);
                return output.ToArray();
            }
        }
        catch (InvalidDataException)
        {
            return z;
        }
    }

    private static byte[] Slice(byte[] b, int at, int count)
    {
        byte[] s = new byte[Math.Max(0, count)];
        Buffer.BlockCopy(b, at, s, 0, s.Length);
        return s;
    }

    // A license text names its authors: the shipped copy of what docs/licenses/ and third_party/ hold in the repository.
    private static bool LicenseText(string label)
    {
        string name = label.Substring(label.LastIndexOf('!') + 1).Replace('\\', '/').ToLowerInvariant();
        int inside = name.LastIndexOf("> ", StringComparison.Ordinal);  // "<AppImage or Setup> > <path>"
        if (inside >= 0) name = name.Substring(inside + 2);
        if (name.Contains("/licenses/") || name.StartsWith("licenses/")) return true;
        string file = name.Substring(name.LastIndexOf('/') + 1);
        return file.StartsWith("license") || file.StartsWith("licence") || file.StartsWith("notice") ||
               file.StartsWith("copying") || file.StartsWith("third-party-notices");
    }

    private const string Marker = "release-check: allow";

    // A tracked file marks a test's made-up text where it is written: the marker on the finding's line or the line above.
    private static bool Marked(string text, int index, NebulaScanOptions o)
    {
        if (!o.LineMarkers) return false;
        int start = text.LastIndexOf('\n', index) + 1;
        int above = start >= 2 ? text.LastIndexOf('\n', start - 2) + 1 : 0;
        int end = text.IndexOf('\n', index);
        if (end < 0) end = text.Length;
        return text.IndexOf(Marker, above, end - above, StringComparison.Ordinal) >= 0;
    }

    // A one-letter name glued to a control byte is binary data (a constant whose last byte is "@" before a string). A
    // name right after another "@" is part of a decorated C++ name (MSVC's ?Place@Class@@QEAAXPEA_K@Z, as a profile's
    // name table holds them): no address follows an "@".
    private static bool BinaryEmail(Match m, string text)
    {
        if (m.Index > 0 && text[m.Index - 1] == '@') return true;
        if (m.Groups[1].Length != 1 || m.Index == 0) return false;
        char before = text[m.Index - 1];
        return (before < ' ' && before != '\t' && before != '\n' && before != '\r') || (before > '~' && !AfterText(text, m.Index));
    }

    // A one-letter name after a byte that is not ASCII, with no readable text before it, is compressed or hashed data (the page hashes of a
    // Mac program's code signature); after readable text it may be a sentence in another script, and stays a finding.
    private static bool AfterText(string text, int at)
    {
        int readable = 0;
        for (int i = Math.Max(0, at - 9); i < at - 1; i++) { if (text[i] >= ' ' && text[i] <= '~') readable++; }
        return readable >= 7;
    }

    private static bool Inside(Match m, int align, int step, long baseOffset, int limit, out long offset)
    {
        long local = align + (long)step * m.Index;
        offset = baseOffset + local;
        return local < limit;
    }

    private static bool Same(string hex)
    {
        string digits = Regex.Replace(hex, "[^0-9A-Fa-f]", "");
        for (int i = 2; i < digits.Length; i += 2)
        {
            if (!string.Equals(digits.Substring(i, 2), digits.Substring(0, 2), StringComparison.OrdinalIgnoreCase)) return false;
        }
        return true;
    }

    private static bool EmailAllowed(string local, string domain)
    {
        string d = domain.ToLowerInvariant();
        string l = local.ToLowerInvariant();
        if (d == "users.noreply.github.com") return true;
        if (d == "github.com" && (l == "noreply" || l == "git")) return true;
        if (d == "example.com" || d == "example.org" || d == "example.net") return true;
        if (Regex.IsMatch(d, @"^[0-9]+x\.")) return true;
        // NASM's name for a macro's own label ("..@900.end", dav1d's assembly): the Mac program's symbol table keeps them.
        if (l == ".." && Regex.IsMatch(d, @"^[0-9]+\.[a-z]+$")) return true;
        return false;
    }

    private static void ScanText(string text, int align, int step, long baseOffset, int limit, string label, NebulaScanOptions o,
                                 List<string> results, Dictionary<string, int> counts, bool wide)
    {
        long offset;
        foreach (Match m in Token.Matches(text))
        {
            if (!Inside(m, align, step, baseOffset, limit, out offset)) continue;
            string name = m.Value;
            bool bad = false;
            foreach (string prefix in o.Prefixes) { if (name.StartsWith(prefix, StringComparison.Ordinal)) { bad = true; break; } }
            if (!bad) { foreach (string known in o.Names) { if (name.StartsWith(known, StringComparison.Ordinal)) { bad = true; break; } } }
            if (bad) Add("test switch", name, offset, name, label, o, results, counts);
        }
        foreach (Match m in WinUser.Matches(text))
        {
            if (!Inside(m, align, step, baseOffset, limit, out offset) || Marked(text, m.Index, o)) continue;
            int at = m.Value.IndexOf("Users", StringComparison.OrdinalIgnoreCase) + 5;
            while (at < m.Value.Length && (m.Value[at] == '\\' || m.Value[at] == '/')) at++;
            Add("user path", m.Value.Substring(0, at) + "***", offset, m.Value, label, o, results, counts);
        }
        foreach (Match m in UnixUser.Matches(text))
        {
            if (!Inside(m, align, step, baseOffset, limit, out offset) || Marked(text, m.Index, o)) continue;
            int at = m.Value.IndexOf('/', 1) + 1;
            Add("user path", m.Value.Substring(0, at) + "***", offset, m.Value, label, o, results, counts);
        }
        foreach (Match m in Email.Matches(text))
        {
            if (!Inside(m, align, step, baseOffset, limit, out offset) || Marked(text, m.Index, o)) continue;
            if (EmailAllowed(m.Groups[1].Value, m.Groups[2].Value) || BinaryEmail(m, text) || LicenseText(label)) continue;
            Add("e-mail address", "***@" + m.Groups[2].Value, offset, m.Value, label, o, results, counts);
        }
        foreach (Match m in MacSeparated.Matches(text))
        {
            if (!Inside(m, align, step, baseOffset, limit, out offset) || Same(m.Value) || Marked(text, m.Index, o)) continue;
            Add("MAC address", Hide(m.Value, 0), offset, m.Value, label, o, results, counts);
        }
        foreach (Match m in MacDotted.Matches(text))
        {
            if (!Inside(m, align, step, baseOffset, limit, out offset) || Same(m.Value) || !Regex.IsMatch(m.Value, "[A-Fa-f]") ||
                Marked(text, m.Index, o)) continue;
            Add("MAC address", Hide(m.Value, 0), offset, m.Value, label, o, results, counts);
        }
        foreach (Match m in MacBare.Matches(text))
        {
            if (!Inside(m, align, step, baseOffset, limit, out offset) || Same(m.Groups[1].Value) || Marked(text, m.Index, o)) continue;
            Add("MAC address", Hide(m.Value, 0), offset, m.Value, label, o, results, counts);
        }
        for (int t = 0; t < o.Terms.Length; t++)
        {
            string term = wide ? o.Terms[t] : Latin1.GetString(Encoding.UTF8.GetBytes(o.Terms[t]));
            int start = 0;
            while (term.Length > 0 && (start = text.IndexOf(term, start, StringComparison.OrdinalIgnoreCase)) >= 0)
            {
                long local = align + (long)step * start;
                if (local < limit)
                {
                    Add("personal term", "term " + (t + 1) + " of private-terms.txt", baseOffset + local, term, label, o, results, counts);
                }
                start += term.Length;
            }
        }
    }
}
'@
if (-not ('NebulaReleaseScan' -as [type])) {
    # Windows PowerShell adds .NET's own assemblies by itself; PowerShell 7 has them taken apart and takes only the ones that are named.
    $assemblies = if ($PSVersionTable.PSVersion.Major -lt 6) { @("System.IO.Compression") } else {
        @("System.IO.Compression", "System.Collections", "System.Linq", "System.Memory", "System.Runtime", "System.Security.Cryptography",
          "System.Text.RegularExpressions", "System.Threading", "System.Threading.Tasks.Parallel", "netstandard") }
    Add-Type -TypeDefinition $scanner -ReferencedAssemblies $assemblies
}
$options = New-Object NebulaScanOptions
$options.Prefixes = [string[]]$prefixes
$options.Terms = [string[]]$terms.ToArray()
$options.Allow = [string[]]$allowed.ToArray()
$options.PackageRules = $true

# ---- 2b. The files git tracks --------------------------------------------------------------------------------------------
if ($SkipSource) {
    $notes.Add("the sources were not checked here (-SkipSource): -SourceOnly checks them")
} else {
    $sourceOptions = New-Object NebulaScanOptions
    $sourceOptions.Terms = $options.Terms
    $sourceOptions.Allow = $options.Allow
    $sourceOptions.LineMarkers = $true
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
            foreach ($finding in [NebulaReleaseScan]::ScanFiles($read.ToArray(), $names.ToArray(), $sourceOptions)) { $failures.Add($finding) }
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

foreach ($item in $shipped) {
    $extension = [IO.Path]::GetExtension($item.Full).ToLowerInvariant()
    $named = [NebulaReleaseScan]::NameFault([IO.Path]::GetFileName($item.Full), $item.Label, $options)
    if ($named) { $failures.Add($named) }
    if ($extension -in @(".exe", ".dll")) {
        $info = [Diagnostics.FileVersionInfo]::GetVersionInfo($item.Full)
        if ([string]::IsNullOrWhiteSpace($info.ProductName) -or [string]::IsNullOrWhiteSpace($info.FileVersion) -or
            [string]::IsNullOrWhiteSpace($info.FileDescription)) {
            $failures.Add("$($item.Label): no version information (product, file version and description)")
        }
        # The programs that read mods, saves and the net check their indirect calls (D-43; CMakeLists.txt nebula_host_guard_link).
        if ([IO.Path]::GetFileName($item.Full) -match '^Nebula(Vk|D11)?(-x86-64-v2)?\.exe$' -and -not [NebulaPayload]::GuardsCalls($item.Full)) {
            $failures.Add("$($item.Label) is linked without control flow guard")
        }
        # 3b. Native programs only: the .NET builds of 1.0.0 and 1.0.1 were flagged, 1.0.2's native ones were not.
        if ([NebulaPayload]::IsDotNet($item.Full)) { $failures.Add("$($item.Label) is a .NET assembly: Nebula ships native programs only") }
    }
    if ($item.PSObject.Properties['PayloadAt']) {
        $findings = [NebulaReleaseScan]::ScanFile($item.Full, $item.Label, $options, $item.PayloadAt, $item.PayloadLength)
    } else {
        $findings = [NebulaReleaseScan]::ScanFile($item.Full, $item.Label, $options)
    }
    foreach ($finding in $findings) { $failures.Add($finding) }
}

# ---- 4. Signatures ----------------------------------------------------------------------------------------------------
$ours = '^(Nebula.*\.exe|smg_game.*\.dll)$'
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
if ($SkipDefender) {
    $notes.Add("Defender scan skipped (-SkipDefender)")
} else {
    $defender = Join-Path $PSScriptRoot "defender_scan.ps1"
    foreach ($item in $shipped) {
        $output = & $defender -Path $item.Full
        if ($LASTEXITCODE -ne 0) { $failures.Add("$($item.Label): $(($output | Select-Object -Last 3) -join ' ')") }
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
