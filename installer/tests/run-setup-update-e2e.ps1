# A built native Setup (-Setup, its version -New) on a copy of an installed Nebula (-Source, with its packed game): an update
# interrupted half way, the update, rollback, forward again, rollback refused while Nebula runs, and the installed
# version started to its title. Its own folders (-Work) and data root: the player's install, saves and settings stay.
#   run-setup-update-e2e.ps1 -Setup <Nebula-Setup-X.exe> -New <X> -Source <install root> -Work <folder> [-StartCheck]
# -StartCheck: where there is no game (CI, run-setup-ci.ps1's stand-in packed game), the last step is the installed
# version's own start check (--start-check, as .github/actions/start-check-windows runs it) instead of the title.
param([Parameter(Mandatory = $true)][string]$Setup, [Parameter(Mandatory = $true)][string]$New,
      [Parameter(Mandatory = $true)][string]$Source, [Parameter(Mandatory = $true)][string]$Work, [switch]$StartCheck)
$ErrorActionPreference = 'Stop'
$base = $Work
$source = $Source
$root = Join-Path $base 'Nebula'
$setupLocalAppData = Join-Path $base 'setup-localappdata'
$data = Join-Path $setupLocalAppData 'Nebula'
$old = (Get-Content -Raw (Join-Path $source 'current.json') | ConvertFrom-Json).version
$failures = 0
function Check([bool]$ok, [string]$what) { if ($ok) { "PASS: $what" } else { "FAIL: $what"; $script:failures++ } }
function Current() { Get-Content -Raw (Join-Path $root 'current.json') | ConvertFrom-Json }
function Hash-Tree([string]$dir) {
    (Get-ChildItem -LiteralPath $dir -Recurse -File | Sort-Object FullName | ForEach-Object { (Get-FileHash -LiteralPath $_.FullName).Hash + ' ' + $_.FullName.Substring($dir.Length) }) -join "`n"
}
function Version-Intact([string]$version) {
    $dir = Join-Path $root "versions\$version"
    $manifest = Get-Content -Raw (Join-Path $dir 'install.json') | ConvertFrom-Json
    foreach ($p in $manifest.files.PSObject.Properties) {
        $file = Join-Path $dir $p.Name
        if (-not (Test-Path -LiteralPath $file)) { return $false }
        if ((Get-FileHash -LiteralPath $file).Hash -ne ([string]$p.Value).ToUpper()) { return $false }
    }
    return $true
}
# -Interrupt: ended by force as soon as the new version's files begin to appear in staging (before the switch).
function Run-Setup([string[]]$Arguments, [switch]$Interrupt) {
    $userLocalAppData = $env:LOCALAPPDATA
    $env:LOCALAPPDATA = $setupLocalAppData
    $p = Start-Process -FilePath $Setup -ArgumentList (@('--unattended', '--root', "`"$root`"") + $Arguments) -PassThru -WindowStyle Hidden
    if ($Interrupt) {
        while (-not $p.HasExited) {
            $app = Get-ChildItem -LiteralPath (Join-Path $root 'staging') -Directory -ErrorAction SilentlyContinue |
                ForEach-Object { Join-Path $_.FullName 'app' } | Where-Object { Test-Path -LiteralPath $_ }
            if ($app) { Stop-Process -Id $p.Id -Force; $p.WaitForExit(); $env:LOCALAPPDATA = $userLocalAppData; return 'killed' }
            Start-Sleep -Milliseconds 5
        }
    }
    $p.WaitForExit()
    $env:LOCALAPPDATA = $userLocalAppData
    return $p.ExitCode
}

# A fresh copy: the program folders copied, each packed game hard-linked (the installed one and any kept content, such as
# the format-1 content an older store is cooked again from); saves and settings of the test's own.
if (Test-Path -LiteralPath $base) { Remove-Item -LiteralPath $base -Recurse -Force }
New-Item -ItemType Directory -Force $root, $data | Out-Null
& robocopy $source $root /E /XF game.pak /NFL /NDL /NJH /NJS /NP | Out-Null
$sourceFull = (Resolve-Path -LiteralPath $source).Path.TrimEnd('\')
Get-ChildItem -LiteralPath $sourceFull -Recurse -File -Filter game.pak | ForEach-Object {
    New-Item -ItemType HardLink -Path (Join-Path $root $_.FullName.Substring($sourceFull.Length + 1)) -Target $_.FullName | Out-Null
}
New-Item -ItemType Directory -Force (Join-Path $data 'saves\title\00010000\524d4745\data'), (Join-Path $data 'settings') | Out-Null
[IO.File]::WriteAllBytes((Join-Path $data 'saves\title\00010000\524d4745\data\GameData.bin'), [byte[]](1..200))
[IO.File]::WriteAllText((Join-Path $data 'settings\config.ini'), "bloom = 140`n")
$dataBefore = (Hash-Tree (Join-Path $data 'saves')) + (Hash-Tree (Join-Path $data 'settings'))
"installed: $old; updating to $New"

# 1. The update interrupted half way (Setup ended by force): the installed version is untouched and still current.
$result = Run-Setup @('--apply-update') -Interrupt
Check ($result -eq 'killed') "the update was interrupted half way ($result)"
Check ((Current).version -eq $old) "interrupted: $old is still the current version"
Check (Version-Intact $old) "interrupted: $old's files are whole"
Check (-not (Test-Path -LiteralPath (Join-Path $root "versions\$New"))) "interrupted: no half-made $New folder"

# 2. The update run to its end: the new version current, the old kept for rollback.
$result = Run-Setup @('--apply-update')
Check ($result -eq 0) "the update completes (exit $result)"
$c = Current
Check ($c.version -eq $New -and $c.previous -eq $old) "current $($c.version), previous $($c.previous)"
Check ((Version-Intact $New) -and (Version-Intact $old)) "both versions' files are whole"
Check (-not (Get-ChildItem -LiteralPath (Join-Path $root 'staging') -Directory -ErrorAction SilentlyContinue)) "the interrupted run's staging is cleaned up"

# 3. Rollback, then forward again.
$result = Run-Setup @('--rollback')
$c = Current
Check ($result -eq 0 -and $c.version -eq $old -and $c.previous -eq $New) "rollback: current $($c.version), previous $($c.previous)"
$result = Run-Setup @('--apply-update')
$c = Current
Check ($result -eq 0 -and $c.version -eq $New -and $c.previous -eq $old) "forward again: current $($c.version), previous $($c.previous)"

# 4. With Nebula running from the install (a stand-in named NebulaD11.exe), rollback refuses and changes nothing.
$fake = Join-Path $root "versions\$New\NebulaD11.exe.fake"
$runner = Join-Path $root "versions\$New\NebulaD11.exe"
$hadExe = Test-Path -LiteralPath $runner
if ($hadExe) { Move-Item -LiteralPath $runner $fake }
Copy-Item (Join-Path $env:WINDIR 'System32\cmd.exe') $runner
$held = Start-Process -FilePath $runner -ArgumentList '/c ping -n 8 127.0.0.1 > nul' -PassThru -WindowStyle Hidden
Start-Sleep -Milliseconds 400
$result = Run-Setup @('--rollback')
Check ($result -ne 0 -and (Current).version -eq $New) "with Nebula running, rollback refuses (exit $result) and $New stays"
# The stand-in and the ping it waits on: ending the stand-in alone leaves the ping running after the test.
& taskkill.exe /F /T /PID $held.Id | Out-Null; $held.WaitForExit()
Remove-Item -LiteralPath $runner -Force
if ($hadExe) { Move-Item -LiteralPath $fake $runner }

# 5. The installed version starts and reaches the title, hidden and silent (its sound to a file), with the test's own
# settings and app data.
$bin = Join-Path $root "versions\$New"
$appdata = Join-Path $base 'localappdata'
New-Item -ItemType Directory -Force $appdata, (Join-Path $base 'saves') | Out-Null
$env:NEBULA_WORK = $base; $env:NEBULA_APPDATA = $appdata; $env:NEBULA_SAVES = Join-Path $base 'saves'; $env:NEBULA_SETTINGS = Join-Path $base 'settings'
$env:LOCALAPPDATA = $appdata
$env:GALAXY_AUDIO_WAV_DUMP_ONLY = '1'; $env:GALAXY_AUDIO_WAV_DUMP = Join-Path $base 'audio.wav'
$log = Join-Path $base 'boot.log'
if ($StartCheck) {
    $p = Start-Process -FilePath (Join-Path $bin 'Nebula.exe') -ArgumentList @('--start-check', '300', '--data', "`"$appdata`"", '--settings', "`"$base`"", '--crash-dumps', "`"$base`"") -PassThru -WindowStyle Hidden -RedirectStandardOutput $log -RedirectStandardError (Join-Path $base 'boot-err.log')
    $null = $p.Handle
    if (-not $p.WaitForExit(300000)) { $p.Kill(); $p.WaitForExit() }
    Check ($p.ExitCode -eq 0) "the installed $New passes its start check (exit $($p.ExitCode))"
} else {
    $p = Start-Process -FilePath (Join-Path $bin 'Nebula.exe') -ArgumentList @('--pak', "`"$(Join-Path $root 'content\game.pak')`"", '--saves', "`"$(Join-Path $base 'saves')`"", '--settings', "`"$base`"", '--crash-dumps', "`"$base`"", '--seconds', '6') -PassThru -WindowStyle Hidden -RedirectStandardOutput $log -RedirectStandardError (Join-Path $base 'boot-err.log')
    $p.WaitForExit()
    Check ((Select-String -LiteralPath $log -Pattern 'boot: title screen' -Quiet)) "the installed $New starts and reaches the title"
}

$dataAfter = (Hash-Tree (Join-Path $data 'saves')) + (Hash-Tree (Join-Path $data 'settings'))
"setup logs written: $((Get-ChildItem -LiteralPath (Join-Path $data 'setup-logs') -File).Count)"
Check ($dataBefore -eq $dataAfter) "saves and settings unchanged through it all"
"$failures failure(s)"
# Said in both cases: a caller reads $LASTEXITCODE, which robocopy above left at 1 (files copied).
if ($failures -ne 0) { exit 1 }
exit 0
