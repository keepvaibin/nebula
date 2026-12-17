"""harness_rt_probe_test.py: tools/rt_verify/rt_probe.py answers from a whole run alone (its own --self-test). Exit 0 when every case holds."""
import pathlib
import subprocess
import sys

PROBE = pathlib.Path(__file__).resolve().parents[2] / "rt_verify" / "rt_probe.py"
sys.exit(subprocess.run([sys.executable, "-X", "utf8", "-I", str(PROBE), "--self-test"]).returncode)
