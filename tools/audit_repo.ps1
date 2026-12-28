# Checks the tracked files. The repository holds source code, metadata, scripts, tests and documentation only;
# the user's game content and everything derived from it stay on the user's computer, untracked. Refused:
#   - Nintendo game files and containers (.dol, .arc, .rso, .iso, .rvz, .wbfs, .szs, .thp and the rest below);
#   - build outputs: modules, programs, objects, libraries, debug databases;
#   - diagnostics, frame dumps, shader caches, saves, build trees and launch logs (ignored, so tracked ones fail);
#   - files over 5 MiB (the shader-cache seed, the game's profile and LumaKit may be 16 MiB);
#   - credentials;
#   - a C runtime fma call in the runtime.
# game.pak is packed from the user's own disc on the user's computer: never tracked, attached to a release or
# downloaded by the updater. Nebula.exe and smg_game.dll ship in Setup, built only from this repository.
[CmdletBinding()]
param()

$ErrorActionPreference = "Stop"
$Root = Split-Path -Parent $PSScriptRoot
$ForbiddenExtensions = @(
    ".arc", ".ast", ".aw", ".bnr", ".ciso", ".dol", ".gcz", ".img",
    ".iso", ".rso", ".rvz", ".szs", ".thp", ".wad", ".wbfs", ".wia",
    ".bin", ".pak", ".nds", ".sel", ".brres", ".bmg", ".rarc"
)
$AllowedBinaries = @()
$ForbiddenBuildExtensions = @(
    ".dll", ".exe", ".exp", ".ilk", ".lib", ".obj", ".pdb"
)
$SecretPatterns = @(
    ("sk-" + "ant-"),
    ("ANTHROPIC_" + "API_KEY="),
    ("OPENAI_" + "API_KEY="),
    ("<" + "P>"),
    ("-----BEGIN " + "PRIVATE KEY")
)

$Failures = [System.Collections.Generic.List[string]]::new()
$TrackedFiles = @(& git -C $Root ls-files)
if ($LASTEXITCODE -ne 0) {
    throw "git ls-files failed while auditing repository content."
}

$TrackedIgnoredFiles = @(& git -C $Root ls-files -ci --exclude-standard)
if ($LASTEXITCODE -ne 0) {
    throw "git ls-files -ci failed while auditing ignored tracked files."
}
foreach ($RelativePath in $TrackedIgnoredFiles) {
    if (-not [string]::IsNullOrWhiteSpace($RelativePath)) {
        $Failures.Add("Ignored local/build artifact is still tracked: $RelativePath")
    }
}

foreach ($RelativePath in $TrackedFiles) {
    if ([string]::IsNullOrWhiteSpace($RelativePath)) {
        continue
    }

    $FullPath = Join-Path -Path $Root -ChildPath $RelativePath
    if (-not (Test-Path -LiteralPath $FullPath -PathType Leaf)) {
        continue
    }

    # -Force: on Linux a name that begins with a dot is a hidden file, which Get-Item passes over without it.
    $File = Get-Item -LiteralPath $FullPath -Force
    # The shader-cache seed is DXBC that Nebula generates.
    if ($RelativePath -like 'installer/shadercache-seed/*') {
        if ($File.Length -gt 16MB) { $Failures.Add("Shader-cache seed larger than 16 MiB: $($File.FullName)") }
        continue
    }
    # The mod validator's test inputs (crates/luma-validate/tests/data): programs built from lib.c by build.sh and
    # synthetic saves written by saves/make.py, none of them game content.
    $ValidatorInput = $RelativePath -like 'crates/luma-validate/tests/data/*'
    # The hostile files (tests/hostile, N-2044): small files in the game's forms, each written by its maker in
    # crates/nebula-import/tests/hostile.rs, which holds every stored file equal to what its maker makes.
    $HostileInput = $RelativePath -like 'tests/hostile/*'
    if ($File.Extension.ToLowerInvariant() -in $ForbiddenExtensions -and
        $RelativePath -notin $AllowedBinaries -and -not $ValidatorInput -and -not $HostileInput) {
        $Failures.Add("Forbidden game-content extension: $($File.FullName)")
    }
    if ($File.Extension.ToLowerInvariant() -in $ForbiddenBuildExtensions -and -not $ValidatorInput) {
        $Failures.Add("Forbidden tracked build/binary output: $($File.FullName)")
    }
    # LumaKit (built from LumaLink's source; tools/build_lumakit.py checks it is that build) up to 16 MiB; the game's two
    # profiles up to 48 MiB, under GitHub's 50 MiB warning: each holds every function of both game modules (smg_game, whose
    # hooked copies of the game's sources are functions of their own, and smg_game_plain), the never-run ones too, since
    # pgo.py check fails a build on a file the profile does not know (a sparse profile would leave those files out).
    $SizeLimit = if ($RelativePath -in @("native/pgo/game.profdata", "native/pgo/game-itanium.profdata")) { 48MB }
                 elseif ($RelativePath -eq "installer/lumakit/lumakit.luma") { 16MB } else { 5MB }
    if ($File.Length -gt $SizeLimit) {
        $Failures.Add("Unexpected tracked file larger than $([int]($SizeLimit / 1MB)) MiB: $($File.FullName)")
    }

    if ($File.Extension -in @(".cpp", ".h", ".inl", ".json", ".md", ".ps1", ".rs", ".toml", ".txt", ".cs", ".xml", ".py")) {
        $Text = [string](Get-Content -LiteralPath $File.FullName -Raw -ErrorAction Stop)
        foreach ($Pattern in $SecretPatterns) {
            if ($Text.Contains($Pattern)) {
                $Failures.Add("Possible API credential in $($File.FullName): pattern $Pattern")
            }
        }
        # On an SSE2 build std::fma is a C runtime call, a soft-float routine on CPUs
        # without FMA3, far too slow for the THP decoder. Tests may use it as the
        # reference.
        if ($RelativePath -like 'runtime/*' -and $File.Extension -in @(".cpp", ".h", ".inl") -and
            $RelativePath -notlike '*_tests.cpp' -and $RelativePath -ne 'runtime/include/galaxy/fused_multiply_add.h' -and
            $Text -match '(std::|[^\w.])fmaf?\s*\(') {
            $Failures.Add("std::fma/fmaf in $RelativePath; use galaxy::fused_multiply_add (galaxy/fused_multiply_add.h)")
        }
    }
}

if ($Failures.Count -ne 0) {
    $Failures | ForEach-Object { Write-Error $_ }
    exit 1
}

Write-Host "[PASS] Tracked repository content contains no forbidden game content, oversized files, API-key patterns, or C runtime fma calls in the runtime."
