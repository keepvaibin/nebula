"""The groups of groups.py together hold every test of the two files they share out: each once, but for the two tests that
look at judged cases, which each share of the cases plays for its own."""

import os
import pathlib
import subprocess
import sys

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

import groups  # noqa: E402
PER_SHARE = ("test_judging_twice_gives_one_answer", "test_the_limit_shown_is_the_limit_judged")


def collected(words: list, share: str) -> list:
    done = subprocess.run([sys.executable, "-I", "-m", "pytest", "--collect-only", *words], capture_output=True, text=True, encoding="utf-8",
                          env=dict(os.environ, NEBULA_JUDGE_SHARE=share), cwd=HERE)
    assert done.returncode in (0, 5), done.stdout + done.stderr
    return [line.split("::", 1)[1] for line in done.stdout.splitlines() if "::" in line]


def test_every_test_is_in_a_group():
    for file in ("test_gpu_verify.py", "test_judges.py"):
        whole = collected(["-q", "-p", "no:cacheprovider", str(HERE / file)], "")
        parts = [collected(groups.words(name), share) for name, (of, _, share) in groups.groups().items() if of == file]
        twice = [t for t in PER_SHARE if t in whole]
        for part in parts:
            assert part, "a group holds no test"
        held = [t for part in parts for t in part if t not in twice]
        assert sorted(held) == sorted(t for t in whole if t not in twice), f"{file}: {len(held)} held, {len(whole) - len(twice)} there"
        for t in twice:
            assert sum(t in part for part in parts) == groups.SHARDS
        print(f"{file}: {len(whole)} tests, held by {len(parts)} groups")
