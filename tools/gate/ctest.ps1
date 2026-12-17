# ctest.ps1 -Dir DIR [-Name TEST]: the unit tests of an MSVC build folder (build_windows.ps1's ROOT\msvc). Prints ctest's summary
# and every failed test; the exit code is ctest's. -Name: only the test of that name (a unit-test program, galaxy_pacing_tests); a
# name that no test has is a failure (ctest's --no-tests=error). Started by hand while a speed measure runs it says so and waits
# (tools/gate/measure_wait.py; the gate and a landing set NEBULA_NO_MEASURE_WAIT); a measure that still runs after the minutes
# ends the script with 3, nothing run.
param([Parameter(Mandatory = $true)][string]$Dir, [int]$Jobs = 8, [string]$Name = "",
      [string]$MeasureLock = "D:/NebulaWork/plan/measure.lock", [double]$MeasureWaitMinutes = 40)
if (-not $env:NEBULA_NO_MEASURE_WAIT) {
    $waitPython = Get-Command python -ErrorAction SilentlyContinue
    if ($waitPython) {
        & $waitPython.Source -X utf8 -I (Join-Path $PSScriptRoot "measure_wait.py") --lock $MeasureLock --minutes $MeasureWaitMinutes --stop
        if ($LASTEXITCODE -ne 0) { exit 3 }
    }
}
$env:PATH = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer;$env:PATH"
$vs = & vswhere.exe -latest -property installationPath
$vcvars = Join-Path $vs "VC\Auxiliary\Build\vcvars64.bat"
$ctest = Join-Path $vs "Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\ctest.exe"
# The tests' temporary files lie beside the build: many flush each file to the disk, and the system's drive can take several times as long.
$temp = Join-Path $Dir ("test-temp-" + $PID)
$null = New-Item -ItemType Directory -Force $temp
$env:TEMP = $env:TMP = (Resolve-Path $temp).Path
$only = ""
if ($Name) { $only = ' -R "^' + $Name + '$" --no-tests=error' }
# The background mode (tools/fleet/background.py): the tests that open a window do so on a desktop of their own.
$background = Join-Path $PSScriptRoot "..\fleet\background.py"
$quiet = ""
if (Test-Path $background) { $quiet = (& python -X utf8 -I $background prefix) }
cmd.exe /d /c "call `"$vcvars`" >nul && cd /d `"$Dir`" && $quiet `"$ctest`" --output-on-failure --timeout 600 -j $Jobs$only"
$code = $LASTEXITCODE
Remove-Item -Recurse -Force $temp -ErrorAction SilentlyContinue
exit $code
