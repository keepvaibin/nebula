# The finished Setup run the way a player's PC runs it, where there is no game (D-11): the install (the programs put
# around a kept packed game), the installed programs' start checks, an update from an older install
# (run-setup-update-e2e.ps1 -StartCheck: interrupted half way, completed, rolled back, forward again, refused while Nebula
# runs), the uninstall, and a portable copy's whole life (moved, started, updated where it was moved to, removed).
# The packed game is a stand-in: content\ holds this tree's content marker and a game.pak that is a store header of this
# tree's version, which Setup keeps as the packed game it has (setup_engine.cpp ContentValid), so no disc is read. The
# folder starts as one of Setup's roots (its nebula-setup.json, ownership.cpp IsInstallRoot) whose program folders are gone:
# Setup installs only into an empty folder or its own, and from its own it puts the programs back around the kept game.
# Its own folders (-Work) and its own LOCALAPPDATA for Setup, by which Setup leaves the PC's shortcuts, Apps and Features
# entry and registry alone (setup_engine.cpp Register and Uninstall): the PC's own install, saves and settings stay as they are.
#   run-setup-ci.ps1 -Setup <Nebula-Setup-X.exe> -Version <X> -Work <folder> [-Loader <folder with vulkan-1.dll>] [-NoMods]
# -Loader: the Vulkan loader for NebulaVk's start check (a runner has none installed; the start check action builds one).
param([Parameter(Mandatory = $true)][string]$Setup, [Parameter(Mandatory = $true)][string]$Version,
      [Parameter(Mandatory = $true)][string]$Work, [string]$Loader = '', [switch]$NoMods)
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '..\..')).Path
$Setup = (Resolve-Path -LiteralPath $Setup).Path
$format = [regex]::Match((Get-Content -Raw (Join-Path $repo 'installer\native\setup_engine.h')), 'kContentFormatVersion = (\d+);').Groups[1].Value
$store = (Get-Content -Raw (Join-Path $repo 'runtime\include\galaxy\store_version.inc')).Trim()
if (-not $format -or $store -notmatch '^\d+$') { throw "the content format ('$format') or the store version ('$store') could not be read from the tree" }

$base = [IO.Path]::GetFullPath($Work)
$root = Join-Path $base 'Nebula'
$setupLocalAppData = Join-Path $base 'setup-localappdata'
$data = Join-Path $setupLocalAppData 'Nebula'
$failures = 0
function Check([bool]$ok, [string]$what) { if ($ok) { "PASS: $what" } else { "FAIL: $what"; $script:failures++ } }
function Hash-Tree([string]$dir) {
    (Get-ChildItem -LiteralPath $dir -Recurse -File | Sort-Object FullName | ForEach-Object { (Get-FileHash -LiteralPath $_.FullName).Hash + ' ' + $_.FullName.Substring($dir.Length) }) -join "`n"
}
function Version-Intact([string]$version) {
    $dir = Join-Path $root "versions\$version"
    if (-not (Test-Path -LiteralPath (Join-Path $dir 'install.json'))) { return $false }
    $manifest = Get-Content -Raw (Join-Path $dir 'install.json') | ConvertFrom-Json
    $count = 0
    foreach ($p in $manifest.files.PSObject.Properties) {
        $file = Join-Path $dir $p.Name
        if (-not (Test-Path -LiteralPath $file)) { return $false }
        if ((Get-FileHash -LiteralPath $file).Hash -ne ([string]$p.Value).ToUpper()) { return $false }
        $count++
    }
    return $count -gt 0
}
function Run-Setup([string[]]$Arguments, [string]$At = $root, [string]$LocalAppData = $setupLocalAppData) {
    $userLocalAppData = $env:LOCALAPPDATA
    $env:LOCALAPPDATA = $LocalAppData
    try {
        $p = Start-Process -FilePath $Setup -ArgumentList (@('--unattended', '--root', "`"$At`"") + $Arguments) -PassThru -WindowStyle Hidden
        $null = $p.Handle
        if (-not $p.WaitForExit(900000)) { $p.Kill(); $p.WaitForExit(); return 'no end in 15 minutes' }
        return $p.ExitCode
    } finally {
        $env:LOCALAPPDATA = $userLocalAppData
    }
}
function Setup-Errors() {
    Get-ChildItem -LiteralPath (Join-Path $data 'setup-logs') -File -ErrorAction SilentlyContinue | ForEach-Object { Get-Content -LiteralPath $_.FullName -Tail 20 }
}

if (Test-Path -LiteralPath $base) { Remove-Item -LiteralPath $base -Recurse -Force }
$content = Join-Path $root 'content'
New-Item -ItemType Directory -Force $content, (Join-Path $data 'saves\title\00010000\524d4745\data'), (Join-Path $data 'settings') | Out-Null
# The stand-in packed game: the marker, and a store header ("NBSTORE\0", the version) padded past the 1 MB a packed game
# must have (setup_engine.cpp StoreOpens).
[IO.File]::WriteAllText((Join-Path $root 'nebula-setup.json'), "{`"schema`": `"nebula.root.v1`", `"legacyTools`": false}`n")
[IO.File]::WriteAllText((Join-Path $content 'content.json'), "{`"formatVersion`": $format}`n")
$pak = New-Object byte[] (1280 * 1024)
[Text.Encoding]::ASCII.GetBytes("NBSTORE`0").CopyTo($pak, 0)
[BitConverter]::GetBytes([uint32]$store).CopyTo($pak, 8)
[IO.File]::WriteAllBytes((Join-Path $content 'game.pak'), $pak)
$pakHash = (Get-FileHash -LiteralPath (Join-Path $content 'game.pak')).Hash
[IO.File]::WriteAllBytes((Join-Path $data 'saves\title\00010000\524d4745\data\GameData.bin'), [byte[]](1..200))
[IO.File]::WriteAllText((Join-Path $data 'settings\config.ini'), "bloom = 140`n")
$dataBefore = (Hash-Tree (Join-Path $data 'saves')) + (Hash-Tree (Join-Path $data 'settings'))
"Setup $Version into $root (content format $format, store $store)"

# 1. The install into Setup's root that holds only the packed game.
$result = Run-Setup @()
Check ($result -eq 0) "the install completes (exit $result)"
if ($result -ne 0) { Setup-Errors; "$failures failure(s)"; exit 1 }
$current = Get-Content -Raw (Join-Path $root 'current.json') | ConvertFrom-Json
Check ($current.version -eq $Version) "current.json names $($current.version)"
Check (Version-Intact $Version) "every file install.json names is there with its hash"
$dir = Join-Path $root "versions\$Version"
$programs = @('Nebula', 'Nebula-x86-64-v2', 'NebulaVk', 'NebulaVk-x86-64-v2', 'NebulaD11', 'NebulaD11-x86-64-v2')
$modules = if ($NoMods) { @('smg_game_plain.dll', 'x86-64-v2\smg_game_plain.dll') } else { @('smg_game.dll', 'smg_game_plain.dll', 'x86-64-v2\smg_game.dll', 'x86-64-v2\smg_game_plain.dll') }
$missing = @($programs | ForEach-Object { "$_.exe" }) + $modules + @('D3D12\D3D12Core.dll', 'nebula-import.exe') | Where-Object { -not (Test-Path -LiteralPath (Join-Path $dir $_)) }
Check ($missing.Count -eq 0) "the installed version has its programs, game modules, Direct3D 12 runtime and importer$(if ($missing.Count) { ' (missing: ' + ($missing -join ', ') + ')' })"
$parts = @('nebula_test_extension.dll', 'luma-test.dll') | Where-Object { Test-Path -LiteralPath (Join-Path $dir $_) }
Check ($parts.Count -eq 0) "no test part is installed$(if ($parts.Count) { ' (' + ($parts -join ', ') + ')' })"
Check (Test-Path -LiteralPath (Join-Path $root 'Nebula.exe')) "the install root has its Nebula.exe"
Check ((Get-FileHash -LiteralPath (Join-Path $content 'game.pak')).Hash -eq $pakHash) "the packed game is kept as it was"
# The steps below start, relabel and update this install: with it wrong they would only fail again.
if ($failures -ne 0) { Setup-Errors; "$failures failure(s)"; exit 1 }

# 2. Each installed program passes its start check, run from a copy of the installed folder (the loader a runner needs is
# put beside the copy, not into the install).
$copy = Join-Path $base 'start-check'
& robocopy $dir $copy /E /NFL /NDL /NJH /NJS /NP | Out-Null
if ($Loader) { Copy-Item -LiteralPath (Join-Path $Loader 'vulkan-1.dll') $copy }
foreach ($exe in $programs) {
    $d = Join-Path $base "start-$exe"
    New-Item -ItemType Directory -Force (Join-Path $d 'data'), (Join-Path $d 'settings') | Out-Null
    $p = Start-Process -FilePath (Join-Path $copy "$exe.exe") -WindowStyle Hidden -PassThru `
        -ArgumentList '--start-check', '300', '--data', "`"$d\data`"", '--settings', "`"$d\settings`"", '--crash-dumps', "`"$d`"" `
        -RedirectStandardOutput (Join-Path $d 'out.txt') -RedirectStandardError (Join-Path $d 'err.txt')
    $null = $p.Handle
    if (-not $p.WaitForExit(300000)) { $p.Kill(); $p.WaitForExit() }
    Check ($p.ExitCode -eq 0) "the installed $exe passes its start check (exit $($p.ExitCode))"
    if ($p.ExitCode -ne 0) { Get-Content -LiteralPath (Join-Path $d 'err.txt') -Tail 40 }
}

# 3. An update from an older install: this install relabelled as 0.0.1 (its folder, install.json and current.json), then
# run-setup-update-e2e.ps1 on a copy of it.
$older = '0.0.1'
Rename-Item -LiteralPath $dir -NewName $older
$installJson = Join-Path $root "versions\$older\install.json"
$install = Get-Content -Raw $installJson | ConvertFrom-Json
$install.version = $older
[IO.File]::WriteAllText($installJson, ($install | ConvertTo-Json -Depth 8))
[IO.File]::WriteAllText((Join-Path $root 'current.json'), (@{ version = $older } | ConvertTo-Json))
& (Join-Path $PSScriptRoot 'run-setup-update-e2e.ps1') -Setup $Setup -New $Version -Source $root -Work (Join-Path $base 'update') -StartCheck
Check ($LASTEXITCODE -eq 0) "update, rollback and refusal while running (run-setup-update-e2e.ps1 -StartCheck, exit $LASTEXITCODE)"

# 4. The uninstall: Setup's own files go, the player's data stays. The update's copy is uninstalled too, so no entry of
# the test's is left in Apps and Features.
$updated = Join-Path $base 'update\Nebula'
if (Test-Path -LiteralPath (Join-Path $updated 'current.json')) {
    $result = Run-Setup @('--uninstall') $updated (Join-Path $base 'update\setup-localappdata')
    Check ($result -eq 0) "the updated copy's uninstall completes (exit $result)"
}
$result = Run-Setup @('--uninstall')
Check ($result -eq 0) "the uninstall completes (exit $result)"
$left = @('current.json', 'Nebula.exe', 'versions', 'content\game.pak') | Where-Object { Test-Path -LiteralPath (Join-Path $root $_) }
Check ($left.Count -eq 0) "Setup's files are gone$(if ($left.Count) { ' (left: ' + ($left -join ', ') + ')' })"
$dataAfter = (Hash-Tree (Join-Path $data 'saves')) + (Hash-Tree (Join-Path $data 'settings'))
Check ($dataBefore -eq $dataAfter) "saves and settings unchanged through it all"

# 5. A portable copy's life (GitHub 20, 100): put into a folder the player chose, moved to another, started there, updated
# there and removed. Its saves and the player's own file stay, and nothing is written outside its folder.
$first = Join-Path $base 'portable first\Nebula copy'
$moved = Join-Path $base 'another drive\Nebula'
$outside = Join-Path $base 'portable-localappdata'
New-Item -ItemType Directory -Force (Join-Path $first 'content'), (Split-Path -Parent $moved), $outside | Out-Null
[IO.File]::WriteAllText((Join-Path $first 'portable.txt'), "portable`n")
[IO.File]::WriteAllText((Join-Path $first 'nebula-setup.json'), "{`"schema`": `"nebula.root.v1`", `"legacyTools`": false}`n")
[IO.File]::WriteAllText((Join-Path $first 'content\content.json'), "{`"formatVersion`": $format}`n")
[IO.File]::WriteAllBytes((Join-Path $first 'content\game.pak'), $pak)
$result = Run-Setup @('--portable') $first $outside
Check (($result -eq 0) -and (Test-Path -LiteralPath (Join-Path $first 'Nebula.exe'))) "portable: installed into the chosen folder (exit $result)"
$save = 'data\saves\title\00010000\524d4745\data\GameData.bin'
New-Item -ItemType Directory -Force (Split-Path -Parent (Join-Path $first $save)) | Out-Null
[IO.File]::WriteAllBytes((Join-Path $first $save), [byte[]](1..200))
[IO.File]::WriteAllText((Join-Path $first 'my notes.txt'), 'mine')
$saved = (Get-FileHash -LiteralPath (Join-Path $first $save)).Hash
# It becomes an older one, as above, then the folder is moved.
Rename-Item -LiteralPath (Join-Path $first "versions\$Version") -NewName $older
$installJson = Join-Path $first "versions\$older\install.json"
$install = Get-Content -Raw $installJson | ConvertFrom-Json
$install.version = $older
[IO.File]::WriteAllText($installJson, ($install | ConvertTo-Json -Depth 8))
[IO.File]::WriteAllText((Join-Path $first 'current.json'), (@{ version = $older } | ConvertTo-Json))
Move-Item -LiteralPath $first -Destination $moved
$check = @('--start-check', '60')
if ($env:NEBULA_BACKGROUND -eq '1') {
    # A hidden start must name these two (runtime/include/galaxy/hidden_start.h): the copy's own. The data folder stays unnamed: the copy finds it.
    $check += '--settings', "`"$moved\data\settings`"", '--crash-dumps', "`"$moved\data\crashes`""
}
$userLocalAppData = $env:LOCALAPPDATA
$env:LOCALAPPDATA = $outside
try {
    $p = Start-Process -FilePath (Join-Path $moved "versions\$older\NebulaD11.exe") -WindowStyle Hidden -PassThru -ArgumentList $check `
        -RedirectStandardOutput (Join-Path $base 'portable-out.txt') -RedirectStandardError (Join-Path $base 'portable-err.txt')
    $null = $p.Handle
    if (-not $p.WaitForExit(300000)) { $p.Kill(); $p.WaitForExit() }
} finally { $env:LOCALAPPDATA = $userLocalAppData }
Check ($p.ExitCode -eq 0) "portable: it starts from the folder it was moved to (exit $($p.ExitCode))"
if ($p.ExitCode -ne 0) { Get-Content -LiteralPath (Join-Path $base 'portable-err.txt') -Tail 20 }
$result = Run-Setup @() $moved $outside
$now = (Get-Content -Raw (Join-Path $moved 'current.json') | ConvertFrom-Json).version
Check (($result -eq 0) -and ($now -eq $Version)) "portable: updated where it was moved to (exit $result, now $now)"
Check (((Get-FileHash -LiteralPath (Join-Path $moved 'content\game.pak')).Hash -eq $pakHash) -and ((Get-FileHash -LiteralPath (Join-Path $moved $save)).Hash -eq $saved)) "portable: the packed game and the saves are as they were"
$result = Run-Setup @('--uninstall') $moved $outside
$left = @('current.json', 'Nebula.exe', 'versions') | Where-Object { Test-Path -LiteralPath (Join-Path $moved $_) }
Check (($result -eq 0) -and ($left.Count -eq 0)) "portable: removed (exit $result)$(if ($left.Count) { ' (left: ' + ($left -join ', ') + ')' })"
Check ((Test-Path -LiteralPath (Join-Path $moved $save)) -and (Test-Path -LiteralPath (Join-Path $moved 'my notes.txt'))) "portable: the saves and the player's own file stay"
$written = @(Get-ChildItem -LiteralPath $outside -Recurse -File | ForEach-Object { $_.FullName.Substring($outside.Length) })
Check (($written.Count -eq 0) -and -not (Test-Path -LiteralPath $first)) "portable: nothing is written outside its folder$(if ($written.Count) { ' (' + (($written | Select-Object -First 6) -join ', ') + ')' })"
if ($failures -ne 0) { Setup-Errors }
"$failures failure(s)"
if ($failures -ne 0) { exit 1 }
exit 0
