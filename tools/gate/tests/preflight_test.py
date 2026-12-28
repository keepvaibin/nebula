"""preflight_test.py: tools/preflight.py, the first job of check.yml and release.yml, on small trees made here.

python -X utf8 -I tools/gate/tests/preflight_test.py

- A tree whose scan and tests pass passes; one failing test, a scan that fails, a test that is left out without a reason, a row that names no
  test, and a test that has to run but is left out or gone each fail, and what failed is shown.
- The tree's own list (tools/gate/preflight_skips.tsv) is right, and both workflows start with the job: every other job waits for it.
"""
import importlib.util
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile

TREE = pathlib.Path(__file__).resolve().parents[3]
TOOL = TREE / "tools" / "preflight.py"
failures = []


def check(ok, what):
    if not ok:
        failures.append(what)


spec = importlib.util.spec_from_file_location("preflight", TOOL)
preflight = importlib.util.module_from_spec(spec)
spec.loader.exec_module(preflight)


def run(change=lambda tree: None, skips="slow\ttakes a minute\n"):
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as folder:
        tree = pathlib.Path(folder)
        (tree / "tools" / "gate" / "tests").mkdir(parents=True)
        shutil.copy(TOOL, tree / "tools" / "preflight.py")
        (tree / "tools" / "release_check.ps1").write_text("param([switch]$SourceOnly, [switch]$NoPrivateTerms)\nif (-not $SourceOnly) { exit 3 }\n'scanned'\nexit 0\n")
        (tree / "tools" / "audit_repo.ps1").write_text("'audited'\nexit 0\n")
        for _, (script, *_) in preflight.CHECKS:
            (tree / script).parent.mkdir(parents=True, exist_ok=True)
            (tree / script).write_text("print('checked')\n")
        for name in preflight.ALWAYS + ("another",):
            (tree / "tools" / "gate" / "tests" / (name + "_test.py")).write_text("print('fine')\n")
        (tree / "tools" / "gate" / "tests" / "slow_test.py").write_text("raise SystemExit('slow ran')\n")
        (tree / "tools" / "gate" / "preflight_skips.tsv").write_text("# why\ntest\twhy\n" + skips, encoding="utf-8")
        change(tree)
        done = subprocess.run([sys.executable, "-X", "utf8", "-I", str(tree / "tools" / "preflight.py")], capture_output=True, text=True, encoding="utf-8")
        return done.returncode, done.stdout + done.stderr


def write(name, text):
    return lambda tree: (tree / "tools" / name).write_text(text)


if preflight.powershell():
    code, said = run()
    check(code == 0 and "preflight: passed, %d checks" % (len(preflight.ALWAYS) + len(preflight.CHECKS) + 3) in said, "a tree with nothing wrong passes: %s" % said[-600:])
    for what, change, skips, says in (
            ("a failing test", write("gate/tests/another_test.py", "print('the reason')\nraise SystemExit(1)\n"), None, "the reason"),
            ("a scan that fails", write("release_check.ps1", "'a private path'\nexit 1\n"), None, "a private path"),
            ("a credential the audit finds", write("audit_repo.ps1", "'a key'\nexit 1\n"), None, "a key"),
            ("a check of the tree that fails", write("nebula_text.py", "raise SystemExit('a text is missing')\n"), None, "a text is missing"),
            ("a test left out with no reason", lambda tree: None, "slow\t\n", "has no reason"),
            ("a row that names no test", lambda tree: None, "slow\tslow\ngone\tslow\n", "names no test"),
            ("a test that has to run, left out", lambda tree: None, "slow\tslow\nnasm_build\tslow\n", "nasm_build_test.py is not run"),
            ("a test that has to run, gone", lambda tree: (tree / "tools" / "gate" / "tests" / "nasm_build_test.py").unlink(), None, "nasm_build_test.py is not run")):
        code, said = run(change, skips or "slow\ttakes a minute\n")
        check(code == 1 and says in said, "planted: %s is refused and named: exit %s, %s" % (what, code, said[-600:]))
else:
    check(False, "no PowerShell here")

run_here, _, wrong = preflight.tests(TREE)
check(not wrong and len(run_here) > 60, "the tree's own list: %s, %d tests run" % (wrong, len(run_here)))


def waits(text, first="preflight"):
    """What is wrong with a workflow's first job (`first`, which runs the preflight): one that compiles before it, or a job that is
    not this."""
    found = {m.group(1): m.group(2) for m in re.finditer(r"(?ms)^  ([a-z0-9-]+):\n(.*?)(?=^  [a-z0-9-]+:\n|\Z)", text.partition("\njobs:\n")[2])}
    bad = [] if "run: python3 -X utf8 -I tools/preflight.py\n" in found.get(first, "") else ["no job %s that runs tools/preflight.py" % first]
    needs = {}
    for name, job in found.items():
        line = re.search(r"(?m)^    needs: \[?([^\]\n]*)", job)
        needs[name] = [n.strip() for n in line.group(1).split(",")] if line else []
        # A job whose condition has a status function of its own goes on after a failure: those name what they wait for by its result.
        condition = re.search(r"(?m)^    if: (.*)$", job)
        if condition and re.search(r"always\(\)|cancelled\(\)|failure\(\)", condition.group(1)) and "needs.release.result == 'success'" not in condition.group(1):
            bad.append("%s goes on whatever failed before it" % name)
    for name in found:
        before, waiting = set(), [name]
        while waiting:
            for n in needs.get(waiting.pop(), []):
                if n not in before:
                    before.add(n)
                    waiting.append(n)
        if name != first and first not in before:
            bad.append("%s does not wait for the preflight" % name)
    return bad


# The release's preflight is the first step of the job that guards it and makes the draft (release.yml, release).
for file, job in (("check.yml", "preflight"), ("release.yml", "release")):
    text = (TREE / ".github" / "workflows" / file).read_text(encoding="utf-8").replace("\r\n", "\n")
    check(not waits(text, job), "%s: %s" % (file, waits(text, job)))
    first = re.search(r"(?m)^    needs: %s\n" % job, text)
    check(first and waits(text.replace(first.group(0), "", 1), job), "planted: %s with a job that does not wait for it is refused" % file)
    check(waits(text.replace("tools/preflight.py", "tools/other.py"), job), "planted: %s without the preflight is refused" % file)

if failures:
    print("preflight_test.py: FAILED:\n  " + "\n  ".join(failures))
    sys.exit(1)
print("preflight_test.py: pass")
