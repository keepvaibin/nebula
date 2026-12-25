"""harness_companions_test.py: a run's own copy of the bin folder holds what a player's copy has beside the program
(luma_test.py copy_companions): the Direct3D runtime in D3D12, the shader compiler in dxc, a trial's shaders in dev, the denoiser's plug-in in plugins. Without the first the
game draws with Windows' own runtime and says "Windows' own (D3D12\\ missing or not accepted)".

python -X utf8 -I tools/lumacore/tests/harness_companions_test.py

  copied      each folder the build has, with all its files and their bytes; a folder the build has not is not made
  own         the runtime and the compiler are copies (a build that writes its files again does not change a run that is on), the
              fonts, 236 MB a run only reads, are the same file again where the disk can do it
  nothing     no other folder or file of the build is taken
  used        run_one calls it: the runner's source copies no such folder by itself
Exit 0 when it holds.
"""
import pathlib
import sys
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
import luma_test  # noqa: E402

failures = []


def check(ok, what):
    if not ok:
        failures.append(what)


def main():
    with tempfile.TemporaryDirectory() as folder:
        work = pathlib.Path(folder)
        build, run = work / "bin", work / "run-bin"
        files = {"D3D12/D3D12Core.dll": b"runtime", "D3D12/d3d12SDKLayers.dll": b"layers", "dev/rt_shaders.bin": b"trial",
                 "plugins/nrd/nebula_nrd.dll": b"denoiser"}
        # A build folder an older build left a folder of fonts in: a run takes none (the disc's fonts draw every text).
        for name, data in dict(files, **{"generated/a.bin": b"x", "Nebula.exe": b"x", "fonts/old.bin": b"fonts"}).items():
            (build / name).parent.mkdir(parents=True, exist_ok=True)
            (build / name).write_bytes(data)
        run.mkdir()
        luma_test.copy_companions(build, run)
        there = {p.relative_to(run).as_posix(): p.read_bytes() for p in run.rglob("*") if p.is_file()}
        check(there == files, "the run's folder holds %s" % sorted(there))
        check(not (run / "dxc").exists(), "a folder the build has not was made")
        with open(build / "D3D12" / "D3D12Core.dll", "r+b") as f:
            f.write(b"REBUILT")
        check((run / "D3D12" / "D3D12Core.dll").read_bytes() == b"runtime", "a build that writes its runtime again changes a run that is on")
        luma_test.copy_companions(work / "no-such-build", work / "other-run")
        check(not (work / "other-run").exists(), "something was made of a build that has none of them")
    source = (HERE.parent / "luma_test.py").read_text(encoding="utf-8")
    check(source.count('copy_companions(bin_folder, run_folder / "bin")') == 1, "a run does not take them")
    for what in failures:
        print("FAIL: " + what)
    print("harness_companions_test: %s" % ("%d failed" % len(failures) if failures else "pass"))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
