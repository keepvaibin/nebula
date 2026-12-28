"""powershell_names_test.py: no script gives one of its parameters another value by accident.

python -X utf8 -I tools/gate/tests/powershell_names_test.py

PowerShell's names ignore case: `$parts = @(...)` in a script with a parameter `[string]$Parts` writes the parameter, and turns the list into
one text. Setup's script lost the folder it was given that way, and the Android app its licence texts' blank lines (12-27). So every
tracked .ps1 is parsed, and an assignment (or a foreach variable) that spells a parameter of its own script or function in another case
is refused. One that means the parameter spells it as the parameter is spelled. The faults are planted and must be found.
Exit 0 when every case holds.
"""
import pathlib
import shutil
import subprocess
import sys
import tempfile

TREE = pathlib.Path(__file__).resolve().parents[3]
FIND = r"""param([string]$List)
$ErrorActionPreference = 'Stop'
$block = [Management.Automation.Language.ScriptBlockAst]
$function = [Management.Automation.Language.FunctionDefinitionAst]
$assignment = [Management.Automation.Language.AssignmentStatementAst]
$loop = [Management.Automation.Language.ForEachStatementAst]
$variable = [Management.Automation.Language.VariableExpressionAst]
$count = 0
foreach ($path in [IO.File]::ReadAllLines($List)) {
    $tokens = $null; $faults = $null
    $tree = [Management.Automation.Language.Parser]::ParseFile($path, [ref]$tokens, [ref]$faults)
    $count++
    foreach ($set in $tree.FindAll({ param($n) $n -is $assignment -or $n -is $loop }, $true)) {
        # The script or the function it stands in: the parameters of that one are what it can write.
        $over = $set.Parent
        while ($over.Parent -and -not ($over -is $block -and $over.Parent -is $function)) { $over = $over.Parent }
        $given = @()
        if ($over.ParamBlock) { $given = @($over.ParamBlock.Parameters) }
        elseif ($over.Parent -and $over.Parent.Parameters) { $given = @($over.Parent.Parameters) }
        $left = if ($set -is $loop) { $set.Variable } else { $set.Left }
        if ($left -is [Management.Automation.Language.ConvertExpressionAst]) { $left = $left.Child }
        if ($left -isnot $variable) { continue }
        $name = $left.VariablePath.UserPath
        foreach ($one in $given) {
            $is = $one.Name.VariablePath.UserPath
            if ($is -eq $name -and $is -cne $name) { "$($path):$($left.Extent.StartLineNumber): `$$name writes the parameter `$$is" }
        }
    }
}
"read $count"
"""
# name: (the script, the line that must be found, or 0)
PLANTED = {
    "script.ps1": ("param([string]$Parts = '')\n$parts = foreach ($x in 1, 2) { $x }\n", 2),
    "function.ps1": ("function Get-It([string]$Importer) {\n    'x'\n    $importer = 'y'\n}\n", 3),
    "loop.ps1": ("function Get-It {\n    param([string]$File)\n    foreach ($file in 1, 2) { $file }\n}\n", 3),
    "typed.ps1": ("param([string]$Version)\nif ($true) {\n    [int]$version = 1\n}\n", 3),
    "meant.ps1": ("param([string]$Parts = '')\n$Parts = $Parts.Trim()\n$other = 1\n", 0),
    "inner.ps1": ("param([string]$Parts = '')\nfunction Get-It { $parts = 1; $parts }\nGet-It\n", 0),
}
failures = []


def check(ok, what):
    if not ok:
        failures.append(what)


shell = shutil.which("pwsh") or shutil.which("powershell")
if not shell:
    sys.exit("powershell_names_test.py: no PowerShell here")


def find(folder, files):
    (folder / "find.ps1").write_text(FIND, encoding="utf-8")
    (folder / "list.txt").write_text("\n".join(map(str, files)), encoding="utf-8")
    done = subprocess.run([shell, "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", str(folder / "find.ps1"), "-List", str(folder / "list.txt")],
                          capture_output=True, text=True, encoding="utf-8", errors="replace")
    said = done.stdout.splitlines()
    check(done.returncode == 0 and said[-1:] == ["read %d" % len(files)], "the scripts are read: %s" % (done.stdout + done.stderr)[-600:])
    return said[:-1]


with tempfile.TemporaryDirectory() as folder:
    made = pathlib.Path(folder)
    for name, (text, _) in PLANTED.items():
        (made / name).write_text(text, encoding="utf-8")
    found = find(made, [made / name for name in PLANTED])
    for name, (_, line) in PLANTED.items():
        mine = [f for f in found if name + ":" in f]
        check(len(mine) == (1 if line else 0) and all(":%d: " % line in f for f in mine), "planted %s: %s" % (name, mine))
    listed = subprocess.run(["git", "ls-files", "-z", "--cached", "--others", "--exclude-standard", "*.ps1"], cwd=TREE, capture_output=True).stdout.decode()
    scripts = [TREE / f for f in listed.split("\0") if f and (TREE / f).is_file() and not f.startswith("third_party/")]
    check(len(scripts) > 10, "the tree's scripts are found: %d" % len(scripts))
    for line in find(made, scripts):
        check(False, line)

if failures:
    print("powershell_names_test.py: FAILED:\n  " + "\n  ".join(failures))
    sys.exit(1)
print("powershell_names_test.py: pass (%d scripts)" % len(scripts))
