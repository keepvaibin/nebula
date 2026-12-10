"""harness_save_test.py: a test's "save" as the game half's setup lines, without a game.

  1. grand_stars and power_stars become one line each (power_stars one a star, in the order given), after the file and
     before the stage, so the stage is built with them (the Observatory's domes and core read the save then);
  2. a grand_stars over 7, a power_stars that is not an object of star lists, a star number under 1 or not whole, and a
     galaxy name with a space are harness errors naming the item.
Exit 0 only when every check holds.
"""
import pathlib
import sys

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import luma_test  # noqa: E402


def setup(save):
    return luma_test.read_setup({"save": save, "stage": {"name": "AstroGalaxy", "scenario": 1}}, False, 7, None, {})


def main():
    failed = []

    def check(ok, what):
        if not ok:
            failed.append(what)

    lines = setup({"grand_stars": 3, "power_stars": {"EggStarGalaxy": [1, 2], "HeavensDoorGalaxy": [3]}})
    want = ["setup file 1", "setup save.grand_stars 3", "setup save.power_star EggStarGalaxy 1",
            "setup save.power_star EggStarGalaxy 2", "setup save.power_star HeavensDoorGalaxy 3", "setup seed 7"]
    check(lines[:len(want)] == want, "the save's stars before the seed and the stage: %r" % lines)
    check(any(line.startswith("setup stage AstroGalaxy 1") for line in lines) and lines[-1] == "setup done",
          "the stage after the save: %r" % lines)
    for bad, named in (({"grand_stars": 8}, "grand_stars"), ({"power_stars": ["EggStarGalaxy"]}, "power_stars"),
                       ({"power_stars": {"EggStarGalaxy": 1}}, "power_stars.EggStarGalaxy"),
                       ({"power_stars": {"EggStarGalaxy": []}}, "power_stars.EggStarGalaxy"),
                       ({"power_stars": {"EggStarGalaxy": [0]}}, "power_stars.EggStarGalaxy"),
                       ({"power_stars": {"EggStarGalaxy": [1.5]}}, "power_stars.EggStarGalaxy"),
                       ({"power_stars": {"EggStarGalaxy": [True]}}, "power_stars.EggStarGalaxy"),
                       ({"power_stars": {"Egg Star": [1]}}, "power_stars")):
        try:
            setup(bad)
            failed.append("%r was taken" % bad)
        except luma_test.HarnessError as e:
            check(named in str(e), "%r: the error names %s: %s" % (bad, named, e))
    if failed:
        print("harness_save_test.py: FAILED:\n  " + "\n  ".join(failed))
        return 1
    print("harness_save_test.py: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
