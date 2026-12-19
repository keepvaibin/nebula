"""guarded.py SCRIPT [ARGS...]: runs a self-test with the live-state guard installed (tools/gate/selftest_guard.py).

The gate's harness/self check starts every self-test through this, with NEBULA_SELF_TEST=1 and NEBULA_SELF_TEST_LOG=<a file of its
own in the script's work folder>: the guard is installed first, then the script runs as `__main__` with its own arguments. Not a test
itself (the gate runs only *_test.py).

Run by hand (the gate sets NEBULA_NO_MEASURE_WAIT) it first waits while a speed measure runs on this PC, and says so
(tools/gate/measure_wait.py), at most 40 minutes; a measure that still runs then: exit 3, the script is not started. By hand:
NEBULA_SELF_TEST=1 python -X utf8 -I tools/gate/tests/guarded.py tools/gate/tests/<name>_test.py --work <folder>
"""
import os
import pathlib
import runpy
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent))
import measure_wait  # noqa: E402
import selftest_guard  # noqa: E402

# What a job's lease puts into its environment (tools/fleet/fleet.py run): the self-tests ask for leases and locks of their own making, and
# one started inside a job would read that job's as theirs ("this run already holds build").
LEASE_ENV = ("NEBULA_FLEET_TOKEN", "NEBULA_FLEET_ATTEMPT", "NEBULA_FLEET_RESOURCES", "WAVE7_LOCK_AGENT", "W7_RUN_LOCK")
WAITED_ENV = "NEBULA_MEASURE_WAITED"      # this process has waited: what the self-test starts through here does not look again

if len(sys.argv) < 2:
    raise SystemExit("guarded.py SCRIPT [ARGS...]")
script = str(pathlib.Path(sys.argv[1]).resolve())
sys.argv = [script] + sys.argv[2:]
if not os.environ.get(WAITED_ENV):
    # Before the guard: the machine's own lock is read here, by name.
    if measure_wait.wait(lock=os.environ.get("NEBULA_MEASURE_LOCK") or measure_wait.LOCK, minutes=float(
            os.environ.get("NEBULA_MEASURE_WAIT_MINUTES") or measure_wait.AGENT_MINUTES)) == "went on":
        print("guarded.py: the speed measure still runs: nothing is started; run the command again when it has ended", flush=True)
        raise SystemExit(3)
    os.environ[WAITED_ENV] = "1"
for name in LEASE_ENV:
    os.environ.pop(name, None)
selftest_guard.install_if_asked()
sys.path.remove(str(pathlib.Path(__file__).resolve().parent.parent))
runpy.run_path(script, run_name="__main__")
