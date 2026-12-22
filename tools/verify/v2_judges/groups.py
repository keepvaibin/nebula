"""The judges' own tests in groups that run side by side, so that no one of them holds a build's check for minutes.

    python -I groups.py --list                 every group's name, one a line
    python -I groups.py GROUP                  plays that group (CMakeLists.txt registers one CTest test a group)

A `run_` group is some of test_gpu_verify.py's tests, told by their names; `run_rest` is all the others, so a new test is
played without a word here. A `cases_` group is a share of test_judges.py's judged cases (test_judges.py SHARD), and
`judges_rest` its other tests. test_groups.py proves that the groups together hold every test.
"""

import os
import pathlib
import sys

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))       # python -I leaves the script's folder out
RUN = {
    "run_end_to_end": "test_a_live_run_from_end_to_end",
    "run_old_pictures": "old_picture",
    "run_faulty_game": "faulty_game",
    "run_made_before": "made_before",
    "run_folders": "programs_come",
    "run_other_trees": "another_tree or needs_what",
    "run_milestones": "judges_the_milestones or milestones_are_whole or milestones_missing or milestones_stage",
    "run_cannot": "cannot_be_made or benchmark_that_dies",
    "run_bad_cook": "cook_that_fails",
    "run_dry": "dry_run",
    "run_measures": "flip or ssim or psnr or measure or error or sheet or heat or sizes",
}
SHARDS = 6
# The tests of test_judges.py that look at the judged cases: each share of the cases plays them for its own.
BY_CASE = "test_a_fault_is_caught or test_a_clean_picture_passes or test_judging_twice or test_the_limit_shown"


def groups() -> dict:
    """{name: (test file, -k expression, the case share or "")}."""
    out = {name: ("test_gpu_verify.py", said, "") for name, said in RUN.items()}
    out["run_rest"] = ("test_gpu_verify.py", "not (" + " or ".join(RUN.values()) + ")", "")
    out |= {f"cases_{n + 1}": ("test_judges.py", BY_CASE, f"{n}/{SHARDS}") for n in range(SHARDS)}
    out["judges_both_sides"] = ("test_judges.py", "held_from_both_sides", "")
    out["judges_rest"] = ("test_judges.py", f"not ({BY_CASE} or held_from_both_sides)", "")
    return out


def words(name: str) -> list:
    """pytest's arguments for a group, and the environment it needs, set."""
    file, said, share = groups()[name]
    os.environ["NEBULA_JUDGE_SHARE"] = share
    return ["-q", "-p", "no:cacheprovider", str(HERE / file), "-k", said]


def main(argv) -> int:
    if argv == ["--list"]:
        print("\n".join(groups()))
        return 0
    if len(argv) != 1 or argv[0] not in groups():
        print("groups.py: one of --list, " + ", ".join(groups()))
        return 2
    import pytest
    return int(pytest.main(words(argv[0])))


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
