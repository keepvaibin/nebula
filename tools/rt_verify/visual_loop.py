#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""visual_loop.py: the fast loop over shimmer_judge.py's targets. It keeps that judge as it is and changes what surrounds it:

    stage (no card)  ->  play (the card, one case a request)  ->  pictures, checks, judgement (no card)

    python -X utf8 -I tools/rt_verify/visual_loop.py stamp     --tree TREE --bin BIN --ninja NINJA --build BUILD
    python -X utf8 -I tools/rt_verify/visual_loop.py candidate --out DIR --bin BIN --pak PAK --warm WARM --targets shore
    python -X utf8 -I tools/rt_verify/visual_loop.py reference --store STORE --work DIR --bin BIN --pak PAK --warm WARM
                                                               --targets shore [--poses held,10,11] [--paths 256]
    python -X utf8 -I tools/rt_verify/visual_loop.py look      --out DIR --store STORE --bin BIN --pak PAK --targets shore,shallows
                                                               [--modes still,moving] [--paths 256]
    python -X utf8 -I tools/rt_verify/visual_loop.py compare   RUN_A RUN_B
    python -X utf8 -I tools/rt_verify/visual_loop.py self-test

candidate  One launch a target: the judge's own traced run, with the tracer started at the test's frame 0 (rt-from-zero).
           What the run really drew (sizes, denoiser, passes, parts) is read from its log and kept as observed.json.
reference  The path-traced pictures, one result a camera place, kept in STORE under an identity of everything the picture
           is made from. A place already there is not made again; a run that ends early leaves the places it finished.
look       Judges from pictures alone. References are found by identity, never by name or age. A reference of fewer
           paths than the judge's 4096 can only refuse a picture: its passes are written PROVISIONAL and exit 3.

Reference places are taken at the world step of the traced frame they are compared with: the plan is the traced run's
own, with the world held after each frame wanted (shimmer_judge's reference run is 18 steps behind its traced frames).

Exit 0: what was asked for passes; 1: it fails; 2: it could not be made or judged; 3: provisional only.
"""
from __future__ import annotations

import argparse
import concurrent.futures
import contextlib
import dataclasses
import hashlib
import importlib.util
import inspect
import io
import json
import os
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile
import time

import numpy as np
from PIL import Image

HERE = pathlib.Path(__file__).resolve().parent
TREE = HERE.parents[1]


def _module(name: str, path: pathlib.Path):
    if name in sys.modules:
        return sys.modules[name]
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    sys.modules[name] = module
    spec.loader.exec_module(module)
    return module


sj = _module("shimmer_judge", HERE / "shimmer_judge.py")

SCHEMA = "nebula-visual-reference/1"
WHOLE_PATHS = 4096
EACH = 16                       # paths a pixel a held frame (rt_walk.h kRtPathsEach)
# The frames from the hold to the picture: 4096 paths, then the frames in which the count comes back from the card and the
# run says the means are whole.
PROOF_FRAMES = 6
HELD_SHOTS = 3                  # the judge needs three pictures of the held reference; whole means do not change between them
HELD = "held"
FLEET = pathlib.Path(os.environ.get("NEBULA_FLEET", "D:/NebulaWork/v2-overhaul/builds/w8-fleet/bin/fleet.py"))

# Shaders no path-traced frame runs (rt_walk.cpp in_paths, and the traced water, which the reference leaves out). A change
# to one of these alone keeps a reference. Everything else that is built counts as a reference's input, so a file nobody
# thought of makes a new reference. reference_inputs() refuses an entry that a reference pass includes.
CANDIDATE_ONLY = (
    "runtime/shaders/rt/rt_accumulate.hlsl", "runtime/shaders/rt/rt_clear_time.hlsl", "runtime/shaders/rt/rt_denoise_blur.hlsl",
    "runtime/shaders/rt/rt_denoise_blur_last.hlsl", "runtime/shaders/rt/rt_denoise_preblur.hlsl", "runtime/shaders/rt/rt_denoise_temporal.hlsl",
    "runtime/shaders/rt/rt_denoise_short.hlsl", "runtime/shaders/rt/rt_denoise_rays.hlsli", "runtime/shaders/rt/rt_denoise_time.hlsli",
    "runtime/shaders/rt/rt_denoise_tile.hlsli", "runtime/shaders/rt/rt_raw_hold.hlsl", "runtime/shaders/rt/rt_surface_groups.hlsli",
    "runtime/shaders/rt/rt_indirect.hlsl", "runtime/shaders/rt/rt_lights.hlsl", "runtime/shaders/rt/rt_metalfx_guides.hlsl",
    "runtime/shaders/rt/rt_reactive.hlsl", "runtime/shaders/rt/rt_reflect.hlsl", "runtime/shaders/rt/rt_rr_guides.hlsl",
    "runtime/shaders/rt/rt_signals.hlsl", "runtime/shaders/rt/rt_signals_light.hlsl", "runtime/shaders/rt/rt_sun_blur.hlsl", "runtime/shaders/rt/rt_sun_tiles.hlsl",
    "runtime/shaders/rt/rt_sun_time.hlsl", "runtime/shaders/rt/rt_tile.hlsli", "runtime/shaders/rt/rt_transmit_glass.hlsl",
    "runtime/shaders/rt/rt_transmit_fall.hlsl",
    "runtime/shaders/rt/rt_transmit_under.hlsl", "runtime/shaders/water/water_displace_clipmap.hlsl",
    "runtime/shaders/water/water_fft_batched.hlsl", "runtime/shaders/water/water_ripple_fused.hlsl",
)
REFERENCE_ENTRIES = (
    "runtime/shaders/rt/rt_primary_vis.hlsl", "runtime/shaders/rt/rt_surface.hlsl", "runtime/shaders/rt/rt_reference.hlsl",
    "runtime/shaders/rt/rt_reference_out.hlsl", "runtime/shaders/rt/rt_apply.hlsl",
    "runtime/shaders/rt/rt_sun.hlsl", "runtime/shaders/rt/rt_clear.hlsl", "runtime/shaders/rt/rt_clear_glass.hlsl", "runtime/shaders/rt/rt_clear_fall.hlsl", "runtime/shaders/rt/rt_transmit_ref.hlsl",
    "runtime/shaders/rt/rt_volume_ref.hlsl", "runtime/shaders/rt/rt_scatter.hlsl", "runtime/shaders/rt/rt_sharc.hlsl",
    "runtime/shaders/rt/rt_surface_clear.hlsl", "runtime/shaders/rt/rt_apply_lens.hlsl", "runtime/shaders/rt/rt_sun_soft.hlsl",
)
# Files no build reads: they change neither look.
NOT_BUILT = ("docs/", "tests/", "tools/", ".github/")
BUILT_TOOLS = ("tools/dev/", "tools/test_driver/")


class Fault(Exception):
    """What was asked for could not be made or judged (exit 2)."""


# ---- identity --------------------------------------------------------------------------------------------------------

def digest(value) -> str:
    return hashlib.sha256(json.dumps(value, sort_keys=True, separators=(",", ":")).encode("utf-8")).hexdigest()


def file_sha(path: pathlib.Path, known: pathlib.Path | None = None) -> str:
    """The file's SHA-256. `known`: a small file of sizes, times and hashes (a 4 GB pak takes 8 s to read)."""
    path = pathlib.Path(path).resolve()
    stat = path.stat()
    key, mark = str(path), [stat.st_size, stat.st_mtime_ns]
    kept = {}
    if known is not None and known.is_file():
        with contextlib.suppress(ValueError, OSError):
            kept = json.loads(known.read_text(encoding="utf-8"))
        if kept.get(key, [None])[0] == mark:
            return kept[key][1]
    h = hashlib.sha256()
    with open(path, "rb") as f:
        while chunk := f.read(1 << 22):
            h.update(chunk)
    if known is not None:
        kept[key] = [mark, h.hexdigest()]
        write_whole(known, json.dumps(kept, indent=1).encode("utf-8"))
    return h.hexdigest()


def write_whole(path: pathlib.Path, data: bytes) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    part = path.with_name(f"{path.name}.{os.getpid()}.part")
    part.write_bytes(data)
    os.replace(part, path)


_INCLUDE = re.compile(rb'^\s*#\s*include\s+"([^"]+)"', re.M)


def include_closure(tree: pathlib.Path, entries) -> set:
    """Every file the entries include, themselves too, by the includer's folder then the shader folders."""
    roots = [tree / "runtime/shaders/rt", tree / "runtime/shaders/water", tree / "runtime/shaders", tree / "runtime/src/render", tree]
    seen, todo = set(), [(tree / e).resolve() for e in entries]
    while todo:
        path = todo.pop()
        name = path.relative_to(tree.resolve()).as_posix()
        if name in seen:
            continue
        if not path.is_file():
            raise Fault(f"a reference pass's source is not there: {name}")
        seen.add(name)
        for raw in _INCLUDE.findall(path.read_bytes()):
            want = raw.decode("utf-8")
            found = next((p for p in (root / want for root in [path.parent, *roots]) if p.is_file()), None)
            if found is None:
                raise Fault(f"{name} includes {want}, which is not found: its dependencies are not known")
            todo.append(found.resolve())
    return seen


def reference_inputs(tree: pathlib.Path, files: dict) -> dict:
    """Of every built file (name -> hash), those a reference is made from."""
    used = include_closure(tree, REFERENCE_ENTRIES)
    wrong = sorted(used & set(CANDIDATE_ONLY))
    if wrong:
        raise Fault(f"a reference pass includes a shader listed as the candidate's alone: {wrong}")
    return {name: sha for name, sha in files.items()
            if name not in CANDIDATE_ONLY and (not name.startswith(NOT_BUILT) or name.startswith(BUILT_TOOLS))}


def git(tree: pathlib.Path, *args) -> bytes:
    exe = next((p for p in ("C:/Program Files/Git/cmd/git.exe",) if pathlib.Path(p).is_file()), "git")
    env = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
    return subprocess.run([exe, "-C", str(tree), *args], check=True, stdout=subprocess.PIPE, env=env).stdout


def tree_files(tree: pathlib.Path) -> dict:
    """Every file git knows or would add, by its bytes as they are in the folder."""
    names = git(tree, "ls-files", "-z", "--cached", "--others", "--exclude-standard").decode("utf-8").split("\0")
    out = {}
    for name in sorted(set(n for n in names if n)):
        path = tree / name
        if path.is_file():
            out[name] = hashlib.sha256(path.read_bytes().replace(b"\r\n", b"\n")).hexdigest()
    return out


def stamp_of(bins: pathlib.Path) -> pathlib.Path:
    """The stamp of a bin folder, beside it (fast_build.py wants no file of another in its folder)."""
    return bins.with_name(bins.name + ".reference-inputs.json")


BINS = ("Nebula.exe", "NebulaVk.exe", "smg_game.dll", "smg_game_plain.dll", "nebula_test_extension.dll", "luma-test.dll")


def stamp(tree: pathlib.Path, bins: pathlib.Path, built: dict, ninja: str = "", build: pathlib.Path | None = None, kind: dict | None = None,
          files: dict | None = None) -> dict:
    """Ties a bin folder to the tree it was built from, so that a reference is asked for by its sources and not by the
    candidate's program. `built`: bin name -> the build folder's file, which must be the same bytes; with `ninja`, the
    build folder must have nothing left to do for them."""
    if ninja:
        # The tree must be the one these files came from: nothing to build, asked of the build itself (its dry run always
        # wants a configure, for the folders it looks through again; were there work, this does it and the bytes below differ).
        env = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
        said = subprocess.run([ninja, "-C", str(build), *[str(p) for p in built.values()]], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, env=env)
        if said.returncode != 0 or "no work to do" not in said.stdout:
            raise Fault(f"the build folder is behind the tree: {said.stdout.strip().splitlines()[-1:]}")
    made = {}
    for name in BINS:
        if (bins / name).is_file():
            made[name] = file_sha(bins / name)
            if name in built and file_sha(pathlib.Path(build or ".") / built[name]) != made[name]:
                raise Fault(f"{bins / name} is not the build folder's")
    files = files or tree_files(tree)
    inputs = {**reference_inputs(tree, files), "the build": how_built(build)}
    # A file of the bin folder the build folder did not make (a game module of another commit) is an input by its bytes.
    foreign = {n: s for n, s in made.items() if n not in built}
    record = {"schema": SCHEMA, "commit": git(tree, "rev-parse", "HEAD").decode().strip(), "dirty": bool(git(tree, "status", "--porcelain").strip()),
              **(kind or {"profile": "release", "local_only": False}), "bins": made, "foreign": foreign, "tree": digest(files), "reference": digest([inputs, {k: v for k, v in foreign.items() if k != "NebulaVk.exe"}])}
    write_whole(stamp_of(bins), json.dumps(record, indent=1).encode("utf-8"))
    return record


# fast_build.py's target -> the bin file it makes.
FAST_TARGETS = {"Nebula": "Nebula.exe", "NebulaVk": "NebulaVk.exe", "smg_game": "smg_game.dll", "smg_game_plain": "smg_game_plain.dll",
                "nebula_test_extension": "nebula_test_extension.dll", "luma-test": "luma-test.dll"}


def stamp_fast(tree: pathlib.Path, bins: pathlib.Path, result: pathlib.Path, build: pathlib.Path) -> dict:
    """stamp() for a folder fast_build.py made: its result says the bytes of each program and the tree they came from. Asked for
    nothing again: the tree now must be that tree, and the bin files those bytes."""
    said = json.loads(result.read_text(encoding="utf-8"))
    if said.get("schema") != "nebula-build/1" or said.get("state") != "built":
        raise Fault(f"{result}: the build ended {said.get('state')!r}")
    now = _module("fast_build", tree / "tools" / "dev" / "fast_build.py").Tree(tree)
    if said.get("tree_hash") != now.hash:
        raise Fault(f"the tree changed since the build of {result.name}")
    built = {}
    for target, facts in said["targets"].items():
        name, path = FAST_TARGETS.get(target), pathlib.Path(facts["path"])
        if name is None:
            continue
        if not (bins / name).is_file() or file_sha(bins / name) != facts["sha256"]:
            raise Fault(f"{bins / name} is not the program {result.name} names")
        built[name] = path
    if "Nebula.exe" not in built and "NebulaVk.exe" not in built:
        raise Fault(f"{result}: no renderer's program was built")
    return stamp(tree, bins, built, build=build, kind={"profile": said.get("profile"), "local_only": bool(said.get("local_only", True))},
                 files={n.decode("utf-8"): b.decode() for n, b in now.blobs.items()})


def how_built(build: pathlib.Path | None) -> str:
    """The compilers and options of a build folder, by the cache's own lines and the shader compilers' bytes."""
    if build is None:
        return ""
    cache = dict(m.groups() for m in re.finditer(r"^([A-Za-z0-9_]+):[A-Z]+=(.*)$", (build / "CMakeCache.txt").read_text(encoding="utf-8"), re.M))
    kept = {k: v for k, v in cache.items() if re.match(r"(CMAKE_(C|CXX)_(FLAGS|COMPILER)|CMAKE_BUILD_TYPE|CMAKE_LINKER|GALAXY_|NEBULA_)", k)}
    if not kept.get("CMAKE_CXX_COMPILER") or not kept.get("GALAXY_DXC"):
        raise Fault(f"{build}: its cache names no compiler")
    for name in ("GALAXY_DXC", "GALAXY_DXC_SPIRV"):
        exe = pathlib.Path(kept.get(name) or "none")
        for path in (exe, exe.with_name("dxcompiler.dll"), exe.with_name("dxil.dll")):
            kept[f"{name} {path.name}"] = file_sha(path) if path.is_file() else ""
    return digest(kept)


def algorithm(renderer: str, bins: pathlib.Path) -> dict:
    """What draws the reference: by the stamp where the bins are the stamped ones, else by the programs' own bytes (then
    any new build makes new references)."""
    exe = {"d3d12": "Nebula.exe", "vulkan": "NebulaVk.exe", "metal": "Nebula"}.get(renderer, "Nebula.exe")
    here = {n: file_sha(bins / n) for n in (exe, *BINS[2:]) if (bins / n).is_file()}
    path = stamp_of(bins)
    if path.is_file():
        record = json.loads(path.read_text(encoding="utf-8"))
        if record.get("schema") == SCHEMA and all(record["bins"].get(n) == s for n, s in here.items()):
            return {"by": "sources", "sha256": record["reference"]}
    return {"by": "programs", "sha256": digest(here)}


def machine(bins: pathlib.Path) -> dict:
    """The graphics card and its driver as Windows or the Mac names them (checked again against the run's own log)."""
    if sys.platform == "win32":
        said = subprocess.run(["nvidia-smi", "--query-gpu=name,driver_version", "--format=csv,noheader"], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True)
        if said.returncode == 0 and said.stdout.strip():
            name, _, driver = said.stdout.strip().splitlines()[0].partition(", ")
            return {"adapter": name, "driver": driver}
    raise Fault("the graphics card and its driver could not be named: no reference can be found or kept")


def driver_tail(text: str) -> str:
    """NVIDIA's own number (610.88) from Windows' (32.0.16.1088): its last five digits."""
    digits = re.sub(r"\D", "", text)
    return digits[-5:]


# ---- the reference's plan --------------------------------------------------------------------------------------------

def pose_frames(target) -> dict:
    """Each camera place (and `held`) -> the traced run's frame whose world and camera it shows."""
    first = sj.MOVE - sj.PREROLL            # place k is shown at first + k
    return {HELD: sj.HOLD, **{k: first + k for k in sj.reference_places()}}


def needed_poses() -> list:
    """What a verdict needs. The places one either side of the moving frames only help a guess the game's own frame numbers
    already settle."""
    return [HELD, *sj.moving_places()]


def trajectory(target) -> list:
    """The traced run's steps that move the world or the camera, without its pictures and its end."""
    return [s for s in sj.traced_test(target)["steps"] if "picture" not in s and "end" not in s]


def reference_test(target, poses, paths: int = WHOLE_PATHS) -> dict:
    """The traced run's own steps, with the world held after each frame wanted until the means hold `paths`."""
    if paths % EACH or not EACH <= paths <= WHOLE_PATHS:
        raise Fault(f"paths: a multiple of {EACH}, {WHOLE_PATHS} at most")
    hold = paths // EACH + (PROOF_FRAMES if paths == WHOLE_PATHS else 1)
    frames = pose_frames(target)
    steps, shift = [], 0
    wanted = {frames[p]: p for p in poses if p != HELD}
    last = max([frames[p] for p in poses])
    events = {}
    for s in trajectory(target):
        events.setdefault(s["at"], []).append({k: v for k, v in s.items() if k != "at"})
    for at in sorted(set(events) | set(wanted)):
        if at > last and at > sj.LET_GO:
            break
        if at == sj.HOLD:
            steps.append({"at": at + shift, "freeze": True})
            kept = hold + HELD_SHOTS + 1 if HELD in poses else 2
            if HELD in poses:
                steps += [{"at": at + shift + hold + j, "picture": f"h{j}"} for j in range(HELD_SHOTS)]
            # The traced run lets go at LET_GO; here as soon as the pictures are taken.
            shift += (at + kept) - sj.LET_GO
            continue
        if at in wanted:
            # Held after this frame. What the traced run does on the same step comes as the world is let go.
            steps += [{"at": at + shift, "freeze": True}, {"at": at + shift + hold, "picture": f"r{wanted[at]}"},
                      {"at": at + shift + hold + 2, "freeze": False}]
            shift += hold + 2
        steps += [{"at": at + shift, **e} for e in events.get(at, [])]
    steps.append({"at": steps[-1]["at"] + 4, "end": True})
    test = sj._test(f"reference-{target.run_key}", f"{target.title}: {paths} paths a pixel at the traced frames' own world steps", target,
                    sj.REFERENCE, steps, ("rt-paths", "rt-paths-held", "rt-from-zero"))
    test["limit_seconds"] = 3600
    return test


def world_step(target, pose) -> int:
    """The world steps from the hold to the pose's frame (the world stands while it is held)."""
    at = pose_frames(target)[pose]
    return 0 if pose == HELD else at - sj.LET_GO


def identity(target, pose, paths: int, renderer: str, drawn: dict, pak_sha: str, card: dict) -> dict:
    """Everything the pose's picture is made from. The steps up to its frame and no later ones: the game's own state follows
    from all of them (what a camera sees decides which actors move)."""
    at = pose_frames(target)[pose]
    test = sj.reference_test(target)
    return {"schema": SCHEMA,
            "scene": {"stage": test["stage"], "player": test.get("player"), "pak": pak_sha, "mods": [], "saves": "new"},
            "state": {"steps": [s for s in trajectory(target) if s["at"] <= at], "world_step": world_step(target, pose), "frame": at},
            "extent": {"window": test["window"], "settings": sorted(test["settings"])},
            "algorithm": drawn, "sampling": {"each": EACH, "paths": paths, "seeds": "from the means' start"},
            "platform": {"renderer": renderer, **card}}


def pose_folder(store: pathlib.Path, target, pose, ident: dict) -> pathlib.Path:
    return store / target.run_key / (pose if pose == HELD else f"place-{pose}") / digest(ident)[:24]


def pose_names(pose) -> list:
    return [f"h{j}" for j in range(HELD_SHOTS)] if pose == HELD else [f"r{pose}"]


def load_pose(folder: pathlib.Path, ident: dict) -> dict | None:
    """The kept pose, only where its record is this identity's and every picture is the bytes it names."""
    record = folder / "pose.json"
    if not record.is_file():
        return None
    try:
        kept = json.loads(record.read_text(encoding="utf-8"))
        if digest(kept["identity"]) != digest(ident) or digest({k: v for k, v in kept.items() if k != "sha256"}) != kept["sha256"]:
            return None
        for name, sha in kept["pictures"].items():
            if file_sha(folder / f"{name}.npy") != sha:
                return None
    except (ValueError, KeyError, OSError):
        return None
    return kept


# ---- runs ------------------------------------------------------------------------------------------------------------

class CardHold:
    """The card for as long as one game runs: the fleet's own lease around a child that says when it has it. The child lets go
    when this process says so, and, should this process die, once the game it started is gone too."""
    CHILD = """
import ctypes, pathlib, sys, time
folder, parent = pathlib.Path(sys.argv[1]), int(sys.argv[2])
def alive(pid):
    if sys.platform != "win32":
        import os
        try:
            os.kill(pid, 0)
            return True
        except ProcessLookupError:
            return False
        except PermissionError:
            return True
    k = ctypes.windll.kernel32
    k.OpenProcess.restype = ctypes.c_void_p
    h = k.OpenProcess(0x00100000, False, pid)
    if not h:
        return k.GetLastError() == 5
    k.WaitForSingleObject.argtypes = [ctypes.c_void_p, ctypes.c_uint32]
    gone = k.WaitForSingleObject(h, 0) == 0
    k.CloseHandle.argtypes = [ctypes.c_void_p]
    k.CloseHandle(h)
    return not gone
(folder / "granted").write_text(str(time.time()))
while not (folder / "release").exists():
    if not alive(parent):
        game = folder / "game"
        if not (game.exists() and alive(int(game.read_text()))):
            break
    time.sleep(0.02)
"""

    def __init__(self, agent: int, task: str, estimate: float, kind: str):
        self.folder = pathlib.Path(tempfile.mkdtemp(prefix="card-"))
        self.command = [sys.executable, "-X", "utf8", "-I", str(FLEET), "run", "--agent", str(agent), "--resources", "gpu", "--task-id", task,
                        "--class", kind, "--estimate", str(int(estimate)), "--limit", str(int(estimate * 4 + 120)), "--", sys.executable, "-I", "-c", self.CHILD,
                        str(self.folder), str(os.getpid())]
        self.process = None
        self.spans = {}

    def __enter__(self):
        self.spans["request"] = time.time()
        self.process = subprocess.Popen(self.command, stdin=subprocess.DEVNULL)
        while not (self.folder / "granted").exists():
            if self.process.poll() is not None:
                raise Fault(f"the card was not given: the lease ended with {self.process.returncode}")
            time.sleep(0.02)
        self.spans["grant"] = time.time()
        return self

    def started(self, pid):
        (self.folder / "game").write_text(str(pid))
        self.spans["launch"] = time.time()

    def __exit__(self, *_):
        self.spans["end"] = time.time()
        (self.folder / "release").write_text("")
        code = self.process.wait()
        self.spans["released"] = time.time()
        shutil.rmtree(self.folder, ignore_errors=True)
        if code:
            print(f"visual_loop: the lease ended with {code}", file=sys.stderr)


def fast_pictures(run_folder: pathlib.Path) -> list:
    """luma_test.finish_pictures's files with the same pixels, written by Pillow on several threads: its own pure Python took
    26 of a shore capture's 69 s, with the card held."""
    from PIL import Image
    lt = sys.modules["luma_test"]

    def one(ppm):
        w, h, rgb = lt.read_ppm(ppm)
        Image.frombytes("RGB", (w, h), bytes(rgb)).save(ppm.with_suffix(".png"), compress_level=1)
        ppm.unlink()
        return ppm.stem

    with concurrent.futures.ThreadPoolExecutor(8) as pool:
        return list(pool.map(one, sorted((run_folder / "pictures").glob("*.ppm"))))


def play(tests: list, bins: pathlib.Path, pak: pathlib.Path, warm: pathlib.Path, renderer: str, work: pathlib.Path, agent: int = 3,
         commit: str = "unknown", estimate: float = 60.0, kind: str = "check") -> dict:
    """Plays the tests with luma_test.py's own runner, unchanged: its staging runs before the card is asked for, its picture
    files and checks after the card is given back. Each test is one request. Name -> its run folder."""
    lt = _module("luma_test", TREE / "tools" / "lumacore" / "luma_test.py")
    shutil.rmtree(work, ignore_errors=True)
    for test in tests:
        folder = work / "tests" / test["name"]
        folder.mkdir(parents=True, exist_ok=True)
        (folder / "test.json").write_text(json.dumps(test, indent=1) + "\n", encoding="utf-8", newline="\n")
    spans, plain_place, plain_pictures, outside = {}, lt.Place, lt.finish_pictures, dict(os.environ)

    class HeldPlace(plain_place):
        def __init__(self, test, name):
            super().__init__(test, name)
            self.of, self.hold = test["name"], None

        def __enter__(self):
            # A speed measure on this computer comes first, as it does for luma_test.py's own command line.
            waiter = lt.gate_module("measure_wait")
            if waiter is not None and waiter.wait(minutes=waiter.AGENT_MINUTES) == "went on":
                raise lt.EnvRefused("the speed measure still runs")
            self.hold = CardHold(agent, f"w8-{agent}-{self.of}", estimate, kind).__enter__()
            spans[self.of] = self.hold.spans
            return super().__enter__()

        def started(self, pid):
            self.hold.started(pid)
            super().started(pid)

        def __exit__(self, *error):
            try:
                return super().__exit__(*error)
            finally:
                self.hold.__exit__(*error)

    runs = {}
    try:
        for key in [k for k in os.environ if k.startswith(("GALAXY_", "NEBULA_", "GIT_")) and not k.startswith("NEBULA_FLEET")]:
            del os.environ[key]
        lt.Place, lt.finish_pictures = HeldPlace, fast_pictures
        for test in tests:
            asked = time.time()
            args = argparse.Namespace(target=str(work / "tests" / test["name"]), bin=str(bins), pak=str(pak), pak_for=None, renderer=renderer, device=None,
                                      device_lock=None, work=str(work), who=f"w8-{agent}", module="hooks", commit=commit, extension=None, half=None,
                                      warm=str(warm) if warm else None, diagnostics=None, gpu_validation=0, software_device=0, gpu=None, test=[],
                                      lock=str(work / "run.lock"), yield_lock="", limit_scale=1.0)
            passed = lt.run_tests(args)
            folder = work / "runs" / test["name"] / test["name"] / renderer
            took = {"asked": asked, **spans.get(test["name"], {}), **log_spans(folder), "pictures": time.time()}
            (folder / "spans.json").write_text(json.dumps(took, indent=1), encoding="utf-8")
            runs[test["name"]] = {"folder": folder, "passed": type(passed) is int and passed == 0, "spans": took}
    finally:
        lt.Place, lt.finish_pictures = plain_place, plain_pictures
        os.environ.clear()
        os.environ.update(outside)
    return runs


def log_spans(folder: pathlib.Path) -> dict:
    """The run's own marks, in seconds of its clock (0 the program's start)."""
    text = run_text(folder)
    out = {}
    for key, pattern in (("renderer_s", r"\[\s*([\d.]+)\] boot: renderer started"), ("frame_zero_s", r"\[\s*([\d.]+)\] extension: harness: frame 0 is"),
                         ("game_end_s", r"\[\s*([\d.]+)\] host: the game ended")):
        if m := re.search(pattern, text):
            out[key] = float(m.group(1))
    return out


def run_text(folder: pathlib.Path) -> str:
    path = folder / "run.log"
    return path.read_text(encoding="utf-8", errors="replace") if path.is_file() else ""


def facts_of(folder: pathlib.Path) -> dict:
    out = {}
    path = folder / "facts.jsonl"
    for line in path.read_text(encoding="utf-8", errors="replace").splitlines() if path.is_file() else []:
        with contextlib.suppress(ValueError):
            fact = json.loads(line)
            out[fact["key"]] = fact.get("value")
    return out


def observed(folder: pathlib.Path) -> dict:
    """What the run says it drew with, in place of what its settings asked."""
    text = run_text(folder)

    def last(pattern):
        found = re.findall(pattern, text)
        return found[-1] if found else None

    dlss = last(r"\[Renderer\] DLSS (\d+x\d+) -> (\d+x\d+)")
    plain = last(r"\[Renderer\] internal resolution (\d+x\d+) -> (\d+x\d+)")
    # What each test picture was: the size it was drawn at, its own, and its window's (renderer_common.h say_capture_sizes).
    taken = sorted(set(re.findall(r"^\[capture\] drawn (\d+x\d+), picture (\d+x\d+), window (\d+x\d+)", text, re.M)))
    passes = last(r"scene built, (\d+) passes \((\d+) refused\)")
    water = last(r"\[water\] traced plan: (\d+) dispatches")
    return {"adapter": last(r'\[gpu\] adapter="([^"]+)"'), "driver": last(r"\[gpu\] driver=(\S+)"),
            "internal": dlss[0] if dlss else plain[1] if plain else None, "output": dlss[1] if dlss else plain[0] if plain else None, "taken": taken,
            "denoiser": last(r"\[rt\] denoiser: (.+)"), "parts": last(r"\[rt\] parts: (.+)"), "passes": int(passes[0]) if passes else 0,
            "refused": int(passes[1]) if passes else None, "water_dispatches": int(water) if water else 0,
            "started": "[rt] ray tracing started" in text, "gave_up": bool(re.search(r"\[rt\] ray tracing is off until", text)),
            "device_lost": bool(LOST.search(text)),
            "software": last(r"\[gpu\] adapter=.* software=(\d)"), "ended": "host: the game ended" in text}


# A lost card in every renderer's words (tools/fleet/verdict.py's own list).
LOST = re.compile(r"DEVICE REMOVED|DEVICE LOST|VK_ERROR_DEVICE_LOST|device was removed", re.I)
DENOISERS = {"dlss": "DLSS Ray Reconstruction", "built-in": "the tracer's own filters"}


def candidate_faults(seen: dict, denoiser: str) -> list:
    """Why a traced picture is no picture of what was asked: a run that fell back passes a check of camera places."""
    faults = []
    if not seen["started"] or seen["gave_up"] or not seen["passes"]:
        faults.append("the tracer did not draw (a fallback picture)")
    if seen["refused"]:
        faults.append(f"{seen['refused']} of the tracer's passes were refused")
    if not (seen["denoiser"] or "").startswith(DENOISERS[denoiser]):
        faults.append(f"the denoiser is {seen['denoiser']!r}, not {DENOISERS[denoiser]}")
    if not seen["internal"] or seen["internal"] == seen["output"]:
        faults.append(f"internal {seen['internal']} to output {seen['output']}: the upscaler did not run")
    asked = f"{sj.WINDOW[0]}x{sj.WINDOW[1]}"
    if seen["output"] != asked:
        faults.append(f"the output is {seen['output']}, not the {asked} asked for (a window cut to the desktop)")
    if seen.get("taken") and {(seen["internal"], asked, asked)} != set(seen["taken"]):
        faults.append(f"the pictures (drawn, picture, window) were {seen['taken']}, not all drawn at {seen['internal']} and shown at {asked}")
    if seen["device_lost"]:
        faults.append("the graphics device was lost")
    if seen["software"] != "0":
        faults.append("the run does not say it drew on a hardware adapter")
    if not (seen["parts"] or "").startswith("preset high "):
        faults.append(f"the tracer's parts are {seen['parts']!r}, not the high preset")
    if not seen["ended"]:
        faults.append("run.log stops before the game's own last line")
    return faults


def result_faults(folder: pathlib.Path) -> list:
    """Why the run whose result.json lies in `folder` did not pass, or does not name its programs."""
    try:
        result = json.loads((folder / "result.json").read_text(encoding="utf-8"))
        if not isinstance(result, dict):
            raise ValueError
    except (OSError, ValueError):
        return ["the run left no result.json"]
    faults = []
    if result.get("verdict") != "pass" or result.get("kind") != "pass":
        faults.append(f"the run ended {result.get('verdict')} ({result.get('kind')}): {str(result.get('reason'))[:160]}")
    if type(result.get("exit")) is not int or result["exit"] != 0:
        faults.append(f"the game ended with {result.get('exit')}")
    checks = result.get("checks") or []
    if not checks or any(c.get("result") != "pass" for c in checks):
        faults.append("a check of the run did not pass, or none was made")
    if not result.get("binaries"):
        faults.append("the run names no programs")
    return faults


def run_faults(folder: pathlib.Path, bins: pathlib.Path, test: str, renderer: str) -> list:
    """Why the run whose pictures lie in `folder` is no passed run of these programs (its result.json)."""
    faults = result_faults(folder)
    if not (folder / "result.json").is_file() or faults == ["the run left no result.json"]:
        return faults
    result = json.loads((folder / "result.json").read_text(encoding="utf-8"))
    if result.get("test") != test or result.get("renderer") != renderer:
        faults.append(f"it is {result.get('test')} on {result.get('renderer')}, not {test} on {renderer}")
    other = [n for n, sha in (result.get("binaries") or {}).items() if not (bins / n).is_file() or file_sha(bins / n) != sha]
    if other:
        faults.append(f"the pictures are of other programs than {bins}: {', '.join(other)}")
    return faults


def candidate_test(target, from_zero: bool = True, denoiser: str = "dlss") -> dict:
    test = sj.traced_test(target)
    test["settings"] = [f"GALAXY_RAY_TRACING_DENOISER={denoiser}" if s.startswith("GALAXY_RAY_TRACING_DENOISER=") else s for s in test["settings"]]
    if from_zero:
        test["diagnostics"] = ["rt-from-zero"]
    return test


# ---- keeping references ------------------------------------------------------------------------------------------------

_WHOLE = re.compile(r"paths whole: (\d+) pixels at (\d+) paths, game frame (\d+), stage time ([\d.]+)")


def proof_of(target, pose, paths: int, folder: pathlib.Path, test: dict, start: float | None = None) -> dict:
    """That the pose's picture is what its identity says, from the run's own log and facts; Fault where it is not.
    `start`: the stage's time at the hold, from the held pose."""
    facts, text = facts_of(folder), run_text(folder)
    if "DEVICE REMOVED" in text or "ray tracing is off until" in text:
        raise Fault("the reference run lost the device or the tracer gave up")
    base = (facts.get("harness.clock") or {}).get("game_frame")
    shot = facts.get(f"picture.{pose_names(pose)[0]}")
    if base is None or not shot:
        raise Fault(f"{pose}: the run says no frame for its picture")
    asked = next(s["at"] for s in test["steps"] if s.get("picture") == pose_names(pose)[0])
    held = max(s["at"] for s in test["steps"] if s.get("freeze") is True and s["at"] < asked)
    proof = {"held_at": base + held, "picture_at": shot["game_frame"], "paths": paths}
    whole = [(int(p), int(n), int(g), float(t)) for p, n, g, t in _WHOLE.findall(text)]
    if paths == WHOLE_PATHS:
        mine = [w for w in whole if base + held < w[2] <= shot["game_frame"]]
        if len(mine) != 1 or mine[0][1] != WHOLE_PATHS or not mine[0][0]:
            raise Fault(f"{pose}: the run does not say its means were whole before the picture ({len(mine)} lines)")
        proof.update(pixels=mine[0][0], stage_time=mine[0][3])
        if start is not None and round((mine[0][3] - start) * 60.0) != world_step(target, pose):
            raise Fault(f"place {pose}: its world is {round((mine[0][3] - start) * 60.0)} steps from the hold, the traced frame's is {world_step(target, pose)}")
    return proof


def keep_pose(store: pathlib.Path, target, pose, ident: dict, folder: pathlib.Path, test: dict, paths: int, start: float | None = None) -> pathlib.Path:
    """The pose's pictures into the store: a folder made whole beside its place and moved there at once."""
    proof = proof_of(target, pose, paths, folder, test, start)
    seen = observed(folder)
    if seen["adapter"] != ident["platform"]["adapter"] or driver_tail(seen["driver"] or "") != driver_tail(ident["platform"]["driver"]):
        raise Fault(f"the run drew on {seen['adapter']} driver {seen['driver']}, not {ident['platform']}")
    whole = f"{sj.WINDOW[0]}x{sj.WINDOW[1]}"
    if seen["taken"] != [(whole, whole, whole)]:
        raise Fault(f"the pictures (drawn, picture, window) were {seen['taken']}, a reference is {whole} throughout")
    place = pose_folder(store, target, pose, ident)
    place.parent.mkdir(parents=True, exist_ok=True)
    part = pathlib.Path(tempfile.mkdtemp(prefix="part-", dir=place.parent))
    pictures = {}
    for name in pose_names(pose):
        source = folder / "pictures" / f"{name}.png"
        if not source.is_file():
            shutil.rmtree(part)
            raise Fault(f"{pose}: no picture {name}")
        np.save(part / f"{name}.npy", rgb8(source))
        pictures[name] = file_sha(part / f"{name}.npy")
    kept = {"identity": ident, "pictures": pictures, "proof": proof, "observed": seen, "made": time.strftime("%Y-%m-%dT%H:%M:%S")}
    kept["sha256"] = digest(kept)
    (part / "pose.json").write_text(json.dumps(kept, indent=1), encoding="utf-8", newline="\n")
    if place.exists():
        # Only a folder load_pose refused is in the way: kept beside it for a look, never read again.
        place.rename(place.with_name(f"{place.name}.refused-{time.time_ns()}"))
    part.rename(place)
    return place


def rgb8(path) -> np.ndarray:
    from PIL import Image
    with Image.open(path) as image:
        return np.asarray(image.convert("RGB"))


def levels8(picture: np.ndarray) -> np.ndarray:
    """shimmer_judge's own levels of an 8-bit picture."""
    out = np.empty(picture.shape[:2], np.float32)
    for at in range(0, len(out), STRIP):   # a row is worked out alone: in strips the numbers are the same, without 200 MB between
        out[at:at + STRIP] = sj.levels(picture[at:at + STRIP].astype(np.float32) / 255.0)
    return out


# ---- judging -----------------------------------------------------------------------------------------------------------

def source_of(*functions) -> str:
    return hashlib.sha256("".join(inspect.getsource(f) for f in functions).encode("utf-8")).hexdigest()


FLOW_SOURCE = source_of(sj.block_flow, sj._median3, sj._half, sj._box_sum, sj.sample, sj.dense, sj.levels, levels8)
# Rows at a time: what is worked out between stays under the size Windows gives back, and fetches again, at each step.
STRIP, WORKERS = 8, 16


def kept_arrays(path: pathlib.Path, names, make):
    """(read, arrays): what `make` gives, kept at `path` with a hash of its own; a file that is not whole is made again."""
    if path.is_file():
        with contextlib.suppress(Exception):
            with np.load(path) as kept:
                arrays, check = [kept[n] for n in names], str(kept["check"])
            if check == marked(arrays):
                return True, arrays
    arrays = list(make())
    buffer = io.BytesIO()
    np.savez(buffer, **dict(zip(names, arrays)), check=marked(arrays))
    write_whole(path, buffer.getvalue())
    return False, arrays


def marked(arrays) -> str:
    mark = hashlib.sha256()
    for a in arrays:
        mark.update(f"{a.dtype} {a.shape}".encode("utf-8"))
        mark.update(np.ascontiguousarray(a))
    return mark.hexdigest()


class Later:
    """A reference picture moved onto another, not worked out: its jitter map alone is asked for, and that is kept."""

    def __init__(self, key: str, make):
        self.key, self.make = key, make


class Quick:
    """shimmer_judge's own steps with the same numbers, sooner. The judge asks for them through its own names, so its rule is its own code.

    - The reference's motion and its jitter map read the reference's pictures alone: each is kept under those pictures' hashes
      and the code that made it.
    - A pixel of a moved picture, and of a jitter map, is worked out from its own place alone: only the mask's box is, in strips
      on several threads, the rest is left 0 (nothing reads it).
    - A picture halved once is not halved again."""

    NAMES = ("block_flow", "dense", "warp", "jitter_map", "_half", "_shift")

    def __init__(self, folder: pathlib.Path, names: dict, box: tuple):
        self.folder, self.names, self.box, self.made, self.read = folder, names, box, 0, 0
        self.keys, self.halves, self.alive = {}, {}, []   # by id: `alive` holds each such array, so no id is used twice

    def mark(self, array, key):
        self.keys[id(array)] = key
        self.alive.append(array)
        return array

    def keep(self, key, names, make):
        read, arrays = kept_arrays(self.folder / (key[:32] + ".npz"), names, make)
        self.read, self.made = self.read + read, self.made + (not read)
        return arrays

    def strips(self, work, low=None, high=None, rows=STRIP):
        low, high = self.box[0] if low is None else low, self.box[1] if high is None else high
        list(self.pool.map(lambda at: work(at, min(at + rows, high)), range(low, high, rows)))

    def block_flow(self, a, b, block: int = 16, **kw):
        if kw or id(a) not in self.names or id(b) not in self.names:
            return self.plain["block_flow"](a, b, block=block, **kw)
        key = digest([self.names[id(a)], self.names[id(b)], block, FLOW_SOURCE])
        flow, error = self.keep(key, ("flow", "error"), lambda: self.plain["block_flow"](a, b, block=block))
        return self.mark(flow, key), error

    def dense(self, flow, shape, block: int = 16):
        """The field's value lies between four blocks', the same two columns for every pixel of a column and two rows for
        every one of a row: sj.sample's own products in its own order, first along each row of blocks, then between rows."""
        y0, y1, x0, x1 = self.box
        rows, cols = flow.shape[:2]

        def along(low, high, size):
            at = np.clip((np.arange(low, high).astype(np.float32) - (block - 1) / 2.0) / block, 0, size - 1.001)
            first = np.floor(at).astype(np.int64)
            return first, at - first
        (left, u), (top, v) = along(x0, x1, cols), along(y0, y1, rows)
        v = v[:, None]
        out = np.empty((2, y1 - y0, x1 - x0), np.float32)
        across = [flow[..., i][:, left] * (1 - u) + flow[..., i][:, left + 1] * u for i in (0, 1)]

        def work(at, end):
            part = slice(at - y0, end - y0)
            for i in (0, 1):
                out[i, part] = across[i][top[part]] * (1 - v[part]) + across[i][top[part] + 1] * v[part]
        self.strips(work)
        key = self.keys.get(id(flow))
        fx, fy = out[0], out[1]
        if key is not None:
            self.mark(fx, key), self.mark(fy, key)
        return fx, fy

    def warp(self, picture, fx, fy):
        moved = self.keys.get(id(fx)) if self.keys.get(id(fx)) == self.keys.get(id(fy)) else None
        if moved is not None and id(picture) in self.names:
            return Later(digest([self.names[id(picture)], moved]), lambda: self.moved(picture, fx, fy))
        return self.moved(picture, fx, fy)

    def moved(self, picture, fx, fy):
        y0, _, x0, x1 = self.box
        out = np.zeros(picture.shape, np.float32)

        def work(at, end):
            y, x = np.mgrid[at:end, x0:x1].astype(np.float32)
            out[at:end, x0:x1] = sj.sample(picture, x + fx[at - y0:end - y0], y + fy[at - y0:end - y0])
        self.strips(work)
        return out

    def jitter_map(self, frames):
        if any(isinstance(f, Later) for f in frames) or all(id(f) in self.names for f in frames):
            keys = [f.key if isinstance(f, Later) else self.names.get(id(f)) for f in frames]
            if None in keys:
                raise Fault("the reference's jitter was asked with a picture that is not the reference's")
            return self.keep(digest([keys, list(self.box), MAP_SOURCE, "jitter"]), ("map",),
                             lambda: [self.jitter([f.make() if isinstance(f, Later) else f for f in frames])])[0]
        return self.jitter(frames)

    def jitter(self, frames):
        _, _, x0, x1 = self.box
        out = np.zeros(frames[0].shape, np.float32)

        def work(at, end):
            out[at:end, x0:x1] = self.plain["jitter_map"]([f[at:end, x0:x1] for f in frames])
        self.strips(work)
        return out

    def _half(self, a):
        if id(a) not in self.halves:
            self.alive.append(a)
            h, w = a.shape[0] // 2, a.shape[1] // 2
            out = np.empty((h, w), self.plain["_half"](a[:2, :2]).dtype)

            def work(at, end):
                out[at:end] = self.plain["_half"](a[2 * at:2 * end])
            self.strips(work, 0, h)
            self.halves[id(a)] = out
        return self.halves[id(a)]

    def _shift(self, a, dx, dy):
        y0, y1, x0, x1 = self.box
        out = np.zeros_like(a)
        xs = np.clip(np.arange(x0, x1) + dx, 0, a.shape[1] - 1)

        def work(at, end):
            out[at:end, x0:x1] = a[np.ix_(np.clip(np.arange(at, end) + dy, 0, a.shape[0] - 1), xs)]
        self.strips(work, rows=64)   # one byte a pixel
        return out

    def __enter__(self):
        self.pool = concurrent.futures.ThreadPoolExecutor(WORKERS)
        self.plain = {n: getattr(sj, n) for n in self.NAMES}
        for n in self.NAMES:
            setattr(sj, n, getattr(self, n))
        return self

    def __exit__(self, *_):
        for n, plain in self.plain.items():
            setattr(sj, n, plain)
        self.pool.shutdown()


MAP_SOURCE = source_of(sj.jitter_map, sj.warp, sj.dense, sj.sample, sj.levels, levels8, Quick)


def mask_box(mask: np.ndarray) -> tuple:
    """The mask's box and a tile more each way (the judge looks at a mask's own pixels, and at tiles half in it)."""
    ys, xs = np.flatnonzero(mask.any(axis=1)), np.flatnonzero(mask.any(axis=0))
    pad = max(32, mask.shape[1] // 30)
    return max(0, int(ys[0]) - pad), min(mask.shape[0], int(ys[-1]) + 1 + pad), max(0, int(xs[0]) - pad), min(mask.shape[1], int(xs[-1]) + 1 + pad)


# shimmer_judge measures jitter alone, and a picture with half of the one before in it jitters less. This asks the kept
# reference how much of the place before is in each moving picture: m_i = r_i + a (r_(i-1) - r_i), block by block at a
# quarter of the size, on blocks both show alike and the place changes. a is 0 for the place's own picture, 1 for the one before.
HISTORY_BLOCK, HISTORY_ALIKE, HISTORY_CHANGE, HISTORY_BLOCKS = 24, 0.95, 4.0, 50
# Half way between the tracer's own filters at the shore (0.19) and the same pictures with a quarter of the one before (0.43).
HISTORY_LIMIT = 0.31
# A trail in a part of the picture moves no median. 24 clean shore captures: at most 0.013 of a picture's blocks hold over half of the
# picture before, each alone (no two touch). The left third holding it whole: 0.27 and more, 15 and more of them joined.
HISTORY_PART, HISTORY_PATCH = 0.04, 4
# A weaker trail holds no block over half. One block's share is noisy, the middle one of a block and those around it is not: the
# highest in a clean shore picture is .264 and .284 (two sizes; a repeat gives the same), a quarter of the picture before in 1280x720
# pixels of the sea reads .387, in 1920x960 .453, and 45 hundredths in the left third .68. NEAR_LEAST: of the nine, as many must be read.
HISTORY_NEAR, NEAR_LEAST = 0.36, 5


@dataclasses.dataclass
class History:
    target: str
    past: float
    blocks: int
    passed: bool
    mode: str = "history"
    limit: float = HISTORY_LIMIT
    part: float = 0.0   # the most of one picture's blocks that hold over half of the picture before
    patch: int = 0      # the most of them joined
    near: float = 0.0   # the highest middle share of a block and the eight around it

    @property
    def judged(self) -> bool:
        return self.blocks >= HISTORY_BLOCKS

    def line(self) -> str:
        if not self.judged:
            return f"NOT JUDGED {self.target} history: {self.blocks} blocks the picture and its reference show alike, {HISTORY_BLOCKS} are needed"
        return (f"{'PASS' if self.passed else 'FAIL'} {self.target} history: {self.past:.2f} of the picture before, limit {self.limit}; "
                f"{100 * self.part:.1f}% of the blocks hold over half of it, limit {100 * HISTORY_PART:.0f}%, {self.patch} joined, limit {HISTORY_PATCH - 1}; "
                f"the highest middle of nine {self.near:.2f}, limit {HISTORY_NEAR}; "
                f"{self.blocks} blocks (visual_loop's own check, not shimmer_judge's)")


def quarter(a: np.ndarray) -> np.ndarray:
    h, w = a.shape[0] // 4, a.shape[1] // 4
    return a[:h * 4, :w * 4].reshape(h, 4, w, 4).mean((1, 3))


def joined(flags: np.ndarray) -> int:
    """The most flags that touch each other, corners included."""
    left, most = {(int(y), int(x)) for y, x in zip(*np.nonzero(flags))}, 0
    while left:
        edge, n = [left.pop()], 0
        while edge:
            y, x = edge.pop()
            n += 1
            near = {(y + v, x + u) for v in (-1, 0, 1) for u in (-1, 0, 1)} & left
            left -= near
            edge += near
        most = max(most, n)
    return most


def middles(shares: np.ndarray, ok: np.ndarray) -> float:
    """The highest median share of a block that was read and the read ones among its eight neighbours."""
    if not ok.any():
        return 0.0
    padded = np.pad(np.where(ok, shares, np.nan), 1, constant_values=np.nan)
    rows, across = shares.shape
    nine = np.sort(np.stack([padded[y:y + rows, x:x + across] for y in range(3) for x in range(3)]), axis=0)   # the unread last
    count = np.isfinite(nine).sum(0)
    pick = lambda k: np.take_along_axis(nine, np.clip(k, 0, 8)[None], 0)[0]  # noqa: E731
    middle = (pick((count - 1) // 2) + pick(count // 2)) / 2
    return float(np.max(middle, where=ok & (count >= NEAR_LEAST), initial=0.0))


def history_of(frames: list, places: list, key: str = "") -> History:
    """`frames` and `places` at a quarter of the size: the moving pictures and the reference at each one's place."""
    n = HISTORY_BLOCK
    rows, across = places[0].shape[0] // n, places[0].shape[1] // n

    def blocks(a):
        x = a[:rows * n, :across * n].reshape(rows, n, across, n).transpose(0, 2, 1, 3).reshape(-1, n * n)
        return x - x.mean(1, keepdims=True)
    kept, shares, parts, patches, nears = [blocks(p) for p in places], [], [], [], []
    for i in range(1, len(frames)):
        y, now, change = blocks(frames[i]), kept[i], kept[i - 1] - kept[i]
        both = kept[i - 1] + now
        alike = (y * both).sum(1) / np.sqrt((y * y).sum(1) * (both * both).sum(1) + 1e-9)
        ok = (alike > HISTORY_ALIKE) & ((change * change).mean(1) > HISTORY_CHANGE)
        share = ((y - now) * change).sum(1) / ((change * change).sum(1) + 1e-9)
        shares.append(share[ok])
        over = ok & (share > 0.5)
        parts.append(float(over.sum() / max(ok.sum(), 1)))
        patches.append(joined(over.reshape(rows, across)))
        nears.append(middles(share.reshape(rows, across), ok.reshape(rows, across)))
    fewest = min(len(a) for a in shares)
    worst = max((float(np.median(a)) for a in shares if len(a)), default=1.0)
    part, patch, near = max(parts), max(patches), max(nears)
    return History(key, worst, fewest, fewest >= HISTORY_BLOCKS and worst <= HISTORY_LIMIT and part <= HISTORY_PART and patch < HISTORY_PATCH and near <= HISTORY_NEAR,
                   part=part, patch=patch, near=near)


def look_at(target, shots: pathlib.Path, facts: pathlib.Path, references: dict, modes, flows: pathlib.Path) -> list:
    """shimmer_judge's verdicts of the modes asked, from the candidate's pictures and the kept poses (pose -> folder, record)."""
    names, colours = {}, {}
    with concurrent.futures.ThreadPoolExecutor(WORKERS) as pool:
        def shot(name):
            path = shots / f"{name}.png"
            if not path.is_file():
                raise Fault(f"no picture {path}")
            picture = rgb8(path)
            colours[name] = picture
            return levels8(picture)

        def kept(pose, name):
            folder, record = references[pose]
            picture = np.load(folder / f"{name}.npy")
            colours[(pose, name)] = picture
            return levels8(picture), record["pictures"][name]

        want = [f"{k}{i}" for k, mode in (("s", "still"), ("m", "moving")) if mode in modes for i in range(sj.FRAMES)]
        frames = dict(zip(want, pool.map(shot, want)))
        asked = [(p, n) for p in references for n in pose_names(p)]
        got = dict(zip(asked, pool.map(lambda a: kept(*a), asked)))
        marks = dict(zip([*asked, *want], pool.map(lambda a: hashlib.sha256(np.ascontiguousarray(a)).digest(), [*(got[a][0] for a in asked), *(frames[n] for n in want)])))
    for (array, sha) in got.values():
        names[id(array)] = sha
    # Every traced frame has noise of its own: two alike are one picture kept twice, and one that is the reference's is it.
    seen_before = {marks[a]: f"the reference's {a[1]}" for a in asked}
    for name in want:
        mark = marks[name]
        if mark in seen_before:
            raise Fault(f"{name} is {seen_before[mark]} to the last bit: no second traced frame")
        seen_before[mark] = name
    held = [got[(HELD, n)][0] for n in pose_names(HELD)]
    shape = next(iter(frames.values())).shape
    if held[0].shape != shape:
        raise Fault(f"the candidate's pictures are {shape}, the reference's {held[0].shape}")
    mask = sj.mask_of(shape, target.mask, target.hud)
    mask &= held[0] > 0.5
    out = []
    try:
        if "still" in modes:
            with Quick(flows, names, mask_box(mask)):
                out.append(sj.judge_still([frames[f"s{i}"] for i in range(sj.FRAMES)], held, mask, target.key))
            out.append(sj.judge_pictures([colours[f"s{i}"] for i in range(sj.FRAMES)], [colours[(HELD, pose_names(HELD)[0])]] * sj.FRAMES, target.hud, target.key))
        if "moving" in modes:
            places = {p: got[(p, f"r{p}")][0] for p in references if p != HELD}
            game = sj.picture_frames(facts, [f"m{i}" for i in range(sj.FRAMES)])
            if game is None or any(g is None for g in game):
                raise Fault("the run says no game frame for its moving pictures: which place each shows is not known")
            with Quick(flows, names, mask_box(mask)) as cache:
                v = sj.judge_moving([frames[f"m{i}"] for i in range(sj.FRAMES)], places, sj.moving_places(), mask, target.key, game_frames=game)
            v.flows = (cache.read, cache.made)
            out.append(v)
            out.append(sj.judge_pictures([colours[f"m{i}"] for i in range(sj.FRAMES)], [colours[(p, f"r{p}")] for p in v.shown], target.hud, target.key, moving=True))
            if v.surface is not None:
                out.append(v.surface)
            at = sj.moving_places()
            with concurrent.futures.ThreadPoolExecutor(WORKERS) as pool:
                small = list(pool.map(quarter, [*(frames[f"m{i}"] for i in range(sj.FRAMES)), *(places[p] for p in at)]))
            out.append(history_of(small[:sj.FRAMES], small[sj.FRAMES:], target.key))
    except sj.CannotJudge as error:
        raise Fault(str(error)) from error
    return out


def pictures_in(folder: pathlib.Path) -> pathlib.Path:
    """The one folder of pictures in a capture's folder (or that folder itself)."""
    if any(folder.glob("*.png")):
        return folder
    found = sorted({p.parent for p in folder.rglob("*.png") if p.parent.name == "pictures"})
    if len(found) != 1:
        raise Fault(f"{folder} holds {len(found)} folders of pictures, not one")
    return found[0]


# Where two captures differ by more than two of the same program do: tiles of the still pictures, on the whole picture (the
# judge's masks leave the HUD's corners and the player out). A tile's figure is its share of pixels off by over 2 levels.
CHANGE_TILE, CHANGE_LEVELS, CHANGE_SHARE, CHANGE_TIMES = 128, 2, 0.005, 4.0
CHANGE_COLOUR, CHANGE_REPEATS = 0.5, 3


def tile_shares(a: np.ndarray, b: np.ndarray) -> np.ndarray:
    n = CHANGE_TILE
    off = np.abs(a.astype(np.int16) - b.astype(np.int16)).max(2) > CHANGE_LEVELS
    h, w = -(-off.shape[0] // n), -(-off.shape[1] // n)
    return np.array([[off[y * n:(y + 1) * n, x * n:(x + 1) * n].mean() for x in range(w)] for y in range(h)])


def tile_colours(a: np.ndarray) -> np.ndarray:
    n = CHANGE_TILE
    h, w = -(-a.shape[0] // n), -(-a.shape[1] // n)
    return np.array([[a[y * n:(y + 1) * n, x * n:(x + 1) * n].mean((0, 1), dtype=np.float64) for x in range(w)] for y in range(h)])


@dataclasses.dataclass
class Change:
    tiles: list     # (share, the repeats' most, x, y), the most changed first
    colours: list   # (levels, the repeats' most, x, y) of the tiles whose mean colour changed
    blind: int      # tiles in which one program's own runs differ so much that no share could be too large


def changed_tiles(a, b, repeats) -> Change:
    """Where `b` differs from `a` by more than `a`'s own program does in `repeats`."""
    if not repeats or any(len(x) != len(a) for x in (b, *repeats)) or not len(a):
        raise Fault("the captures have not the same pictures")
    if any(x.shape != a[0].shape for of in (a, b, *repeats) for x in of):
        raise Fault("the captures' pictures are not of one size")
    of = lambda p, q: np.mean([tile_shares(x, y) for x, y in zip(p, q)], axis=0)  # noqa: E731
    noise, change = np.max([of(a, x) for x in repeats], axis=0), of(a, b)
    limit = np.maximum(CHANGE_SHARE, CHANGE_TIMES * noise)
    mean = lambda p: np.mean([tile_colours(x) for x in p], axis=0)  # noqa: E731
    was = mean(a)
    moved, drift = np.abs(mean(b) - was).max(2), np.max([np.abs(mean(x) - was).max(2) for x in repeats], axis=0)
    rank = lambda flags, by, own: sorted(((float(by[y, x]), float(own[y, x]), int(x) * CHANGE_TILE, int(y) * CHANGE_TILE) for y, x in zip(*np.nonzero(flags))), reverse=True)  # noqa: E731
    return Change(rank(change > limit, change, noise), rank(moved > np.maximum(CHANGE_COLOUR, CHANGE_TIMES * drift), moved, drift), int((limit >= 1.0).sum()))


def same_start(firsts: dict) -> None:
    """A slow start can begin the tracer some frames later: every frame after it is then another phase of the upscaler's."""
    if None in firsts.values() or len(set(firsts.values())) != 1:
        raise Fault(f"not comparable pixel by pixel: the tracer's first frame is {firsts}")


def run_of(pictures: pathlib.Path) -> dict:
    """The passed run that made these pictures (its result.json), and what it drew, to tell a run given twice."""
    folder = pictures.parent
    if faults := result_faults(folder):
        raise Fault(f"{folder}: {'; '.join(faults)}")
    result = json.loads((folder / "result.json").read_text(encoding="utf-8"))
    drew = digest([file_sha(folder / "result.json"), *(file_sha(pictures / f"s{i}.png") for i in range(sj.FRAMES))])
    return {"programs": result["binaries"], "what": (result.get("test"), result.get("renderer")), "drew": drew}


def cmd_changed(args) -> int:
    if len(args.again) < CHANGE_REPEATS:
        raise Fault(f"{len(args.again)} more captures of A's program; {CHANGE_REPEATS} are needed to know its own noise")
    given = (args.a, args.b, *args.again)
    folders = [pictures_in(p) for p in given]
    names = [f"s{i}" for i in range(sj.FRAMES)]
    if missing := [str(f / f"{n}.png") for f in folders for n in names if not (f / f"{n}.png").is_file()]:
        raise Fault(f"no picture {missing[0]}")
    if len({f.resolve() for f in folders}) != len(folders):
        raise Fault("a capture is named twice: compared with itself nothing changes")
    runs = [run_of(f) for f in folders]
    if len({r["drew"] for r in runs}) != len(runs):
        raise Fault("two of the folders hold one run's pictures: a copy is no second run")
    if len({r["what"] for r in runs}) != 1:
        raise Fault(f"the captures are of {sorted({str(r['what']) for r in runs})}, not of one test on one renderer")
    if other := [p.name for p, r in zip(args.again, runs[2:]) if r["programs"] != runs[0]["programs"]]:
        raise Fault(f"{', '.join(other)} is no run of A's program: its differences are not A's noise")
    first = lambda f: next((int(n) for n in re.findall(r"^\[rt\] frame (\d+):", run_text(f.parent), re.M)), None)  # noqa: E731
    same_start({str(p): first(f) for p, f in zip(given, folders)})
    with concurrent.futures.ThreadPoolExecutor(8) as pool:
        sets = [list(pool.map(lambda n, f=f: rgb8(f / f"{n}.png"), names)) for f in folders]
    seen = changed_tiles(sets[0], sets[1], sets[2:])
    for share, noise, x, y in seen.tiles[:args.most]:
        print(f"  changed at ({x}, {y}): {100 * share:.1f}% of the tile, {100 * noise:.2f}% between runs of one program")
    for levels, drift, x, y in seen.colours[:args.most]:
        print(f"  another mean colour at ({x}, {y}): by {levels:.2f} levels, {drift:.2f} between runs of one program")
    if seen.blind:
        print(f"  {seen.blind} tiles differ so much between runs of one program that only their mean colour could be compared")
    if runs[1]["programs"] == runs[0]["programs"]:
        print("  A and B are runs of the same programs")
    tiles = {t[2:] for t in (*seen.tiles, *seen.colours)}
    print(f"{'CHANGED' if tiles else 'UNCHANGED'}: {len(tiles)} tiles of {CHANGE_TILE} pixels, still pictures (a difference, not a verdict)")
    return 1 if tiles else 0


def compare(a: pathlib.Path, b: pathlib.Path) -> dict:
    """Each picture both runs kept, pixel against pixel."""
    out = {}
    a, b = pictures_in(a), pictures_in(b)
    both = sorted({p.stem for p in a.glob("*.png")} & {p.stem for p in b.glob("*.png")} - {p.stem for p in a.glob("*.display.png")})
    for name in both:
        x, y = rgb8(a / f"{name}.png").astype(np.int16), rgb8(b / f"{name}.png").astype(np.int16)
        if x.shape != y.shape:
            out[name] = {"same": False, "why": f"{x.shape} and {y.shape}"}
            continue
        d = np.abs(x - y)
        most = d.max(axis=2)
        out[name] = {"same": not d.any(), "mean": round(float(d.mean()), 5), "most": int(d.max()), "share": round(float((most > 0).mean()), 6),
                     "over8": round(float((most > 8).mean()), 6)}
    return out


# ---- commands ---------------------------------------------------------------------------------------------------------

def targets_of(text: str) -> list:
    keys = [k for k in text.split(",") if k]
    if not keys or any(k not in sj.BY_KEY for k in keys):
        raise Fault(f"--targets {text!r}: names of {', '.join(sj.BY_KEY)} are needed")
    return [sj.BY_KEY[k] for k in keys]


def runs_of(targets) -> list:
    """The targets with runs of their own: two that share a run take one launch."""
    return list({t.run_key: sj.BY_KEY[t.run_key] for t in targets}.values())


def poses_of(text: str | None) -> list:
    return needed_poses() if not text else [p if p == HELD else int(p) for p in text.split(",") if p]


def find(args, target, poses) -> tuple:
    drawn, pak, card = algorithm(args.renderer, args.bin), file_sha(args.pak, args.store / "hashes.json"), machine(args.bin)
    idents = {p: identity(target, p, args.paths, args.renderer, drawn, pak, card) for p in poses}
    there = {p: (pose_folder(args.store, target, p, i), load_pose(pose_folder(args.store, target, p, i), i)) for p, i in idents.items()}
    return idents, {p: f for p, f in there.items() if f[1] is not None}


def of_other_sources(store: pathlib.Path, target, idents: dict) -> dict:
    """For an early word alone: the newest set of one other program's sources that has every pose asked, the same in all else
    (scene, steps, size, paths, machine). Nothing judged against it is a pass."""
    sets = {}
    for pose, ident in idents.items():
        for record in pose_folder(store, target, pose, ident).parent.glob("*/pose.json"):
            with contextlib.suppress(OSError, ValueError, KeyError):
                theirs = json.loads(record.read_text(encoding="utf-8"))["identity"]
                if digest({**theirs, "algorithm": 0}) == digest({**ident, "algorithm": 0}) and record.parent.name == digest(theirs)[:24]:
                    sets.setdefault(digest(theirs["algorithm"]), {})[pose] = (record.stat().st_mtime, record.parent, theirs)
    for found in sorted((v for v in sets.values() if set(v) == set(idents)), key=lambda v: max(x[0] for x in v.values()), reverse=True):
        there = {pose: (folder, load_pose(folder, theirs)) for pose, (_, folder, theirs) in found.items()}
        if all(record is not None for _, record in there.values()):
            return there
    return {}


def cmd_reference(args) -> int:
    poses, short = poses_of(args.poses), []
    for target in runs_of(targets_of(args.targets)):
        idents, there = find(args, target, poses)
        missing = [p for p in poses if p not in there]
        print(f"{target.run_key}: {len(there)} of {len(poses)} poses kept; to make: {missing or 'none'}", flush=True)
        if not missing or args.dry_run:
            short += missing if args.dry_run else []
            continue
        # One place a launch: the card goes back between them, and a place is the same picture whichever run makes it.
        for at in range(0, len(missing), args.each):
            group = missing[at:at + args.each]
            test = reference_test(target, group, args.paths)
            run = play([test], args.bin, args.pak, args.warm, args.renderer, args.work / f"{target.run_key}-{group[0]}", args.agent,
                       estimate=20 + len(group) * (args.paths // EACH + PROOF_FRAMES) * 0.16, kind="long")[test["name"]]
            for pose in group:
                held = load_pose(pose_folder(args.store, target, HELD, idents[HELD]), idents[HELD]) if HELD in idents and pose != HELD else None
                try:
                    print(f"  {pose}: kept in {keep_pose(args.store, target, pose, idents[pose], run['folder'], test, args.paths, held and held['proof'].get('stage_time'))}")
                except Fault as fault:
                    print(f"  {pose}: NOT KEPT: {fault}")
                    short.append(pose)
            print(f"  spans: {json.dumps({k: round(v, 3) for k, v in run['spans'].items()})}", flush=True)
    return 2 if short else 0


def cmd_candidate(args) -> int:
    worst = 0
    for target in runs_of(targets_of(args.targets)):
        test = candidate_test(target, not args.from_start, args.denoiser)
        run = play([test], args.bin, args.pak, args.warm, args.renderer, args.out / "runs" / target.run_key, args.agent)[test["name"]]
        seen = observed(run["folder"])
        faults = candidate_faults(seen, args.denoiser) + run_faults(run["folder"], args.bin, test["name"], args.renderer)
        faults += [] if run["passed"] else ["the runner does not say it passed"]
        (run["folder"] / "observed.json").write_text(json.dumps({**seen, "faults": faults}, indent=1), encoding="utf-8")
        print(f"{target.run_key}: {'; '.join(faults) if faults else 'captured'}; drawn at {seen['internal']}, shown at {seen['output']}, {seen['denoiser']}")
        print(f"  spans: {json.dumps({k: round(v, 3) for k, v in run['spans'].items()})}")
        worst = max(worst, 2 if faults else 0)
    return worst


def cmd_look(args) -> int:
    modes = [m for m in args.modes.split(",") if m]
    if not modes or any(m not in ("still", "moving") for m in modes):
        raise Fault(f"--modes {args.modes!r}: still, moving or both")
    poses = [HELD] + (sj.moving_places() if "moving" in modes else [])
    results, cannot, borrowed = [], [], 0
    for target in targets_of(args.targets):
        began = time.time()
        try:
            folder = args.out / "runs" / target.run_key / "runs" / f"shimmer-{target.run_key}-traced" / f"shimmer-{target.run_key}-traced" / args.renderer
            seen = observed(folder)
            faults = candidate_faults(seen, args.denoiser) + run_faults(folder, args.bin, f"shimmer-{target.run_key}-traced", args.renderer)
            if faults:
                raise Fault("; ".join(faults))
            idents, there = find(args, target, poses)
            early = False
            if getattr(args, "early", False) and len(there) < len(poses):
                there = of_other_sources(args.store, target, idents)
                early = bool(there)
            if missing := [p for p in poses if p not in there]:
                raise Fault(f"no reference of {args.paths} paths for {missing} (visual_loop.py reference makes them)")
            verdicts = look_at(target, folder / "pictures", folder / "facts.jsonl", there, modes, args.store / "flows")
            for v in verdicts:
                if not getattr(v, "judged", True):  # no pass, and no word on the judge's own verdicts beside it
                    cannot.append(v.line())
                    print(v.line())
                    continue
                results.append(v)
                print(v.line() if not v.passed or (args.paths == WHOLE_PATHS and not early) else v.line().replace("PASS", "PROVISIONAL", 1))
            borrowed += early
            if early:
                print("  against the references of other sources (--early): no pass; visual_loop.py reference makes this program's own")
            print(f"  drawn {seen['output']} from {seen['internal']}, {seen['denoiser']}; judged in {time.time() - began:.2f} s")
        except Fault as fault:
            cannot.append(f"{target.key}: {fault}")
            print(f"NOT JUDGED {target.key}: {fault}")
    left = [f"{t.key} {m}" for t in sj.TARGETS for m in ("still", "moving") if m not in modes or t.key not in args.targets.split(",")]
    write_whole(args.out / f"look-{args.renderer}.json", json.dumps(
        {"paths": args.paths, "certifies": args.paths == WHOLE_PATHS and not left and not borrowed, "early": bool(borrowed), "outstanding": left, "not_judged": cannot,
         "verdicts": [dataclasses.asdict(v) for v in results]}, indent=1).encode("utf-8"))
    print(f"outstanding ({len(left)}): {', '.join(left) or 'none'}")
    if any(not v.passed for v in results):
        return 1
    return 2 if cannot else 0 if args.paths == WHOLE_PATHS and not borrowed else 3


# ---- planted faults ------------------------------------------------------------------------------------------------------

def self_test() -> int:
    checks, refused = 0, []

    def expect(ok, what):
        nonlocal checks
        checks += 1
        if not ok:
            raise SystemExit(f"visual_loop self-test: {what}")

    def refuses(run, what):
        try:
            run()
        except (Fault, sj.CannotJudge) as fault:
            expect(True, what)
            refused.append(f"{what}: {fault}")
            return
        expect(False, f"not refused: {what}")

    shore = sj.BY_KEY["shore"]
    # The plan: at each wanted place the world has gone as far as at the traced frame, and the camera is that frame's.
    traced = {}
    camera = None
    by_frame = {}
    for s in sj.traced_test(shore)["steps"]:
        by_frame.setdefault(s["at"], []).append(s)
    frozen, world = False, 0
    for frame in range(0, 380):
        # A step of frame f shows from frame f + 1 (the harness's rule for a hold and for a camera).
        world += 0 if frozen else 1
        traced[frame] = (world, camera)
        for s in by_frame.get(frame, []):
            frozen = s.get("freeze", frozen)
            camera = json.dumps(s["camera"]) if "camera" in s else camera
    for wanted in ([HELD, *sj.moving_places()], [12, 15], [HELD], [17], needed_poses()[2:]):
        test = reference_test(shore, wanted)
        steps = {}
        for s in test["steps"]:
            steps.setdefault(s["at"], []).append(s)
        frozen, world, camera, since, shown = False, 0, None, 0, {}
        for frame in range(0, test["steps"][-1]["at"] + 1):
            world += 0 if frozen else 1
            since = since + 1 if frozen else 0
            for s in steps.get(frame, []):
                if "picture" in s:
                    shown[s["picture"]] = (world, camera, since)
            for s in steps.get(frame, []):
                frozen = s.get("freeze", frozen)
                camera = json.dumps(s["camera"]) if "camera" in s else camera
        for pose in wanted:
            for name in pose_names(pose):
                at = traced[pose_frames(shore)[pose]] if pose != HELD else traced[sj.STILL]
                expect(shown[name][:2] == at, f"{name}: the reference shows world step and camera {shown[name][:2]}, the traced frame {at}")
                expect(shown[name][2] * EACH >= WHOLE_PATHS, f"{name}: {shown[name][2]} held frames")
    # The identity: each input changes it; a later step of the plan does not.
    base = (shore, 12, 4096, "d3d12", {"by": "sources", "sha256": "a"}, "pak", {"adapter": "X", "driver": "1"})
    ident = digest(identity(*base))
    for at, other in ((1, 13), (2, 512), (3, "vulkan"), (4, {"by": "sources", "sha256": "b"}), (5, "other"), (6, {"adapter": "X", "driver": "2"})):
        changed = list(base)
        changed[at] = other
        expect(digest(identity(*changed)) != ident, f"the identity misses input {at}")
    for other in (dataclasses.replace(shore, camera=shore.camera.turned(0.01)), dataclasses.replace(shore, stage="EggStarGalaxy"),
                  dataclasses.replace(shore, scenario=2), dataclasses.replace(shore, player={"position": [0, 0, 0]}), dataclasses.replace(shore, turn=0.1)):
        expect(digest(identity(other, *base[1:])) != ident, "the identity misses the scene or the camera")
    expect(digest(identity(dataclasses.replace(shore, mask=((0, 0, 1, 1),)), *base[1:])) == ident, "the judge's mask is no input of a picture")
    # The sources: a reference pass may not include a shader listed as the candidate's; a new file counts.
    files = {n: "0" for n in [*CANDIDATE_ONLY, *REFERENCE_ENTRIES, "runtime/src/new.cpp", "docs/a.md", "tools/test_driver/x.cpp"]}
    inputs = reference_inputs(TREE, files)
    expect(all((TREE / n).is_file() for n in CANDIDATE_ONLY), "a shader listed as the candidate's is not there")
    expect(not set(inputs) & set(CANDIDATE_ONLY) and {"runtime/src/new.cpp", "tools/test_driver/x.cpp"} <= set(inputs) and "docs/a.md" not in inputs,
           "which files are a reference's")
    with tempfile.TemporaryDirectory() as folder:
        root = pathlib.Path(folder)
        for name in REFERENCE_ENTRIES:
            (root / name).parent.mkdir(parents=True, exist_ok=True)
            (root / name).write_text("", encoding="utf-8")
        (root / REFERENCE_ENTRIES[2]).write_text('#include "rt_lights.hlsl"\n', encoding="utf-8")
        refuses(lambda: reference_inputs(root, files), "a reference pass that includes an unknown file")
        (root / "runtime/shaders/rt/rt_lights.hlsl").write_text("", encoding="utf-8")
        refuses(lambda: reference_inputs(root, files), "a reference pass that includes a candidate's shader")
    # The judge: the same numbers as shimmer_judge's own through the store, kept flows and the box; then its planted faults.
    rng = np.random.default_rng(5)
    _, places = sj._scene(rng)
    expected = list(range(2, 2 + sj.FRAMES))
    mask = np.zeros(places[0].shape, bool)
    mask[60:200, 90:330] = True
    frames = [places[k] + rng.normal(0, 0.6, places[k].shape).astype(np.float32) for k in expected]
    plain = sj.judge_moving(frames, places, expected, mask, game_frames=list(range(100, 108)))
    with tempfile.TemporaryDirectory() as folder:
        names = {id(p): str(k) for k, p in places.items()}
        for turn, count in (("made", (0, 8)), ("read", (8, 0))):
            with Quick(pathlib.Path(folder), names, mask_box(mask)) as cache:
                again = sj.judge_moving(frames, places, expected, mask, game_frames=list(range(100, 108)))
            expect((cache.read, cache.made) == count, f"flows {turn}: {cache.read} read, {cache.made} made")
            expect(dataclasses.asdict(again) == dataclasses.asdict(plain) and dataclasses.asdict(again.surface) == dataclasses.asdict(plain.surface),
                   f"flows {turn}: the verdict is not shimmer_judge's: {again.line()} / {plain.line()}")
        broken = next(pathlib.Path(folder).glob("*.npz"))
        broken.write_bytes(broken.read_bytes()[:-40])
        with Quick(pathlib.Path(folder), names, mask_box(mask)) as cache:
            again = sj.judge_moving(frames, places, expected, mask, game_frames=list(range(100, 108)))
        expect(cache.made == 1 and dataclasses.asdict(again) == dataclasses.asdict(plain), "a cut-short kept flow is read")
    expect(sj.block_flow.__name__ == "block_flow" and sj.warp.__module__ == "shimmer_judge", "the judge is not put back as it was")
    box = mask_box(mask)
    inside, field = np.s_[box[0]:box[1], box[2]:box[3]], rng.normal(0, 3, (frames[0].shape[0] // 16, frames[0].shape[1] // 16, 2))
    with tempfile.TemporaryDirectory() as folder, Quick(pathlib.Path(folder), {}, box) as quick:
        fx, fy = quick.dense(field, frames[0].shape)
        gx, gy = quick.plain["dense"](field, frames[0].shape)
        moved_by = [sj.sample(frames[0], *(np.mgrid[:frames[0].shape[0], :frames[0].shape[1]][::-1].astype(np.float32) + np.stack([gx, gy]))), quick.warp(frames[0], fx, fy)]
        steps_same = {"dense": np.array_equal(fx, gx[inside]) and np.array_equal(fy, gy[inside]), "warp": np.array_equal(moved_by[0][inside], moved_by[1][inside]),
                      "jitter_map": np.array_equal(quick.jitter_map(frames)[inside], quick.plain["jitter_map"](frames)[inside]),
                      "_half": np.array_equal(quick._half(frames[0]), quick.plain["_half"](frames[0])),
                      "_shift": np.array_equal(quick._shift(frames[0], 3, -2)[inside], quick.plain["_shift"](frames[0], 3, -2)[inside])}
    expect(all(steps_same.values()), f"a quick step is not the judge's own to the last bit: {steps_same}")
    expect(sj.dense.__module__ == sj._half.__module__ == "shimmer_judge", "the judge is not put back as it was")
    shot = rng.integers(0, 256, (200, 333, 3)).astype(np.uint8)
    expect(np.array_equal(levels8(shot), sj.levels(shot.astype(np.float32) / 255.0)), "levels8 are not shimmer_judge's levels")
    # The light: a tenth off over the mask fails, darker or brighter, in any one of the frames.
    lit, whole = np.full((40, 40), 120.0), np.ones((40, 40), bool)
    for share, passes in ((1.0, True), (0.95, True), (0.85, False), (1.15, False), (0.55, False)):
        said = sj._mean_check([lit] * 7 + [lit * share], lit, whole)
        expect(bool(said) != passes, f"{share} of the light: {said}")
        if not passes:
            refused.append(f"light: {said}")
    # The history check: a place's own picture reads 0, half of the one before one half; too little to look at is no pass.
    wide = np.asarray(Image.fromarray(rng.normal(100, 40, (50, 75)).astype(np.float32)).resize((600, 400), Image.BICUBIC))
    moved = [wide[:, i:i + 560] for i in range(4)]
    for share, passes in ((0.0, True), (0.25, True), (0.5, False), (1.0, False)):
        got = history_of([moved[0]] + [(1 - share) * moved[i] + share * moved[i - 1] for i in range(1, 4)], moved)
        expect(abs(got.past - share) < 0.05 and got.passed == passes, f"{share} of the picture before reads {got.past:.3f}")
        if not passes:
            refused.append(f"history: {got.line()}")
    for side, passes in ((0, True), (200, False)):   # the left 200 of 560 columns hold the whole picture before
        got = history_of([moved[0]] + [np.concatenate([moved[i - 1][:, :side], moved[i][:, side:]], axis=1) for i in range(1, 4)], moved)
        expect(got.past <= HISTORY_LIMIT and got.passed == passes, f"a trail in {side} of 560 columns: {got.line()}")
        if not passes:
            refused.append(f"history: {got.line()}")
    # A weaker one there: no block holds over half of it, so only the middle of nine can tell; under the limit it passes.
    for share, passes in ((0.45, False), (0.15, True)):
        got = history_of([moved[0]] + [np.concatenate([(1 - share) * moved[i][:, :200] + share * moved[i - 1][:, :200], moved[i][:, 200:]], axis=1) for i in range(1, 4)], moved)
        expect(got.past <= HISTORY_LIMIT and got.part <= HISTORY_PART and got.patch < HISTORY_PATCH and got.passed == passes, f"{share} of the picture before in a part: {got.line()}")
        if not passes:
            refused.append(f"history: {got.line()}")
    alone = np.zeros((6, 6))
    alone[2, 2] = 1.0
    few = np.zeros((6, 6), bool)
    few[0, :4] = True
    expect(middles(alone, np.ones((6, 6), bool)) == 0.0 and middles(np.ones((6, 6)), few) == 0.0 and middles(np.full((6, 6), 0.5), np.ones((6, 6), bool)) == 0.5,
           "the middle of nine: a block alone, too few read, or an even picture")
    expect(joined(np.array([[1, 0, 0, 1], [0, 1, 0, 0], [1, 0, 0, 1]], bool)) == 3 and joined(np.zeros((2, 2), bool)) == 0, "the blocks that touch are miscounted")
    blank = history_of([np.full((400, 560), 100.0)] * 4, moved)
    expect(not blank.judged and not blank.passed, "a picture nothing of which is the reference's passes the history check")
    refused.append(f"history: {blank.line()}")
    # Changed tiles: a repeat's noise is no change, a small thing in one place is found there.
    flat = rng.integers(60, 190, (512, 768, 3)).astype(np.uint8)
    noisy = lambda: [np.clip(flat + rng.integers(-1, 2, flat.shape), 0, 255).astype(np.uint8) for _ in range(2)]  # noqa: E731
    one, two, again = noisy(), noisy(), noisy()
    got = changed_tiles(one, two, [again])
    expect(not got.tiles and not got.colours and not got.blind, "the noise of a repeat is a change")
    for picture in two:
        picture[300:312, 400:412] = 255
    got = changed_tiles(one, two, [again])
    expect([t[2:] for t in got.tiles] == [(384, 256)], f"a patch of 12 pixels is found at {got.tiles}")
    refused.append(f"changed: a patch of 12 pixels, found in the tile at {got.tiles[0][2:]}")
    # A tile whose own runs differ in a third of its pixels: no share could be too large, its mean colour tells.
    def rough(colour=0):
        sets = noisy()
        for picture in sets:
            tile = picture[128:256, 256:384]
            tile[rng.random(tile.shape[:2]) < 0.17] += 12
            tile += np.uint8(colour)
        return sets
    one, again = rough(), [rough() for _ in range(3)]
    got = changed_tiles(one, rough(), again)
    expect(got.blind == 1 and not got.tiles and not got.colours, f"a noisy tile that did not change: {got}")
    got = changed_tiles(one, rough(3), again)
    expect(got.blind == 1 and [t[2:] for t in got.colours] == [(256, 128)], f"a noisy tile 3 levels brighter: {got}")
    refused.append("changed: a noisy tile 3 levels brighter, by its mean colour")
    # The whole command: what it is given is three more passed runs of A's program, none of them named or copied twice.
    with tempfile.TemporaryDirectory() as folder:
        root = pathlib.Path(folder)

        def run(name, program="1", verdict="pass", patch=False):
            made = root / name / "runs" / "x" / "d3d12"
            (made / "pictures").mkdir(parents=True)
            for i in range(sj.FRAMES):
                picture = np.clip(flat[:256, :256] + rng.integers(-1, 2, (256, 256, 3)), 0, 255).astype(np.uint8)
                if patch:
                    picture[40:60, 40:60] = 255
                Image.fromarray(picture).save(made / "pictures" / f"s{i}.png", compress_level=1)
            (made / "run.log").write_text("[rt] frame 960: traced\n")
            (made / "result.json").write_text(json.dumps({"verdict": verdict, "kind": verdict, "exit": 0, "checks": [{"result": "pass"}], "test": "x",
                                                          "renderer": "d3d12", "binaries": {"Nebula.exe": program * 64}}))
            return root / name
        a, same, other, more = run("a"), run("same", "2"), run("other", "2", patch=True), [run(f"r{i}") for i in range(3)]
        bad, foreign = run("bad", "2", "fail"), run("foreign", "3")
        shutil.copytree(other, root / "copy")

        def said(b, again):
            with contextlib.redirect_stdout(io.StringIO()):
                return cmd_changed(argparse.Namespace(a=a, b=b, again=again, most=8))
        expect(said(same, more) == 0, "another program that draws the same is a change")
        expect(said(other, more) == 1, "a changed patch is no change")
        refused.append("changed: a patch of 20 pixels, by the whole command")
        for what, b, again in (("the same folder twice", a, more), ("the changed run among the repeats", other, [*more[:2], other]),
                               ("a copy of the changed run among the repeats", other, [*more[:2], root / "copy"]), ("two repeats", same, more[:2]),
                               ("a failed run", bad, more), ("a repeat of another program", same, [*more[:2], foreign])):
            refuses(lambda: said(b, again), f"changed: {what}")
    one, two, again = noisy(), noisy(), noisy()
    refuses(lambda: changed_tiles(one, two[:1], [again]), "changed: captures of different lengths")
    refuses(lambda: same_start({"a": 960, "b": 962}), "changed: a tracer that started two frames later")
    refuses(lambda: same_start({"a": 960, "b": None}), "changed: a run that does not say its first frame")
    # The store: a changed picture, a changed record and another identity are no reference.
    with tempfile.TemporaryDirectory() as folder:
        store, pose = pathlib.Path(folder), 12
        want = identity(*base)
        place = pose_folder(store, shore, pose, want)
        place.mkdir(parents=True)

        def put(**change):
            np.save(place / "r12.npy", np.zeros((4, 4, 3), np.uint8))
            kept = {"identity": want, "pictures": {"r12": file_sha(place / "r12.npy")}, **change}
            kept["sha256"] = digest(kept)
            (place / "pose.json").write_text(json.dumps(kept), encoding="utf-8")

        put()
        expect(load_pose(place, want) is not None, "a kept pose is not read")
        edited, smaller = {**want, "algorithm": {"by": "sources", "sha256": "e"}}, {**want, "extent": {"window": [1280, 720]}}
        expect(of_other_sources(store, shore, {pose: edited})[pose][0] == place, "the set of other sources is not found")
        expect(not of_other_sources(store, shore, {pose: smaller}), "a set of another size is found")
        expect(not of_other_sources(store, shore, {pose: edited, HELD: edited}), "a set without every place is found")
        expect(load_pose(place, {**want, "sampling": {}}) is None, "a pose of another identity is read")
        np.save(place / "r12.npy", np.ones((4, 4, 3), np.uint8))
        expect(load_pose(place, want) is None, "a pose whose picture changed is read")
        put()
        (place / "pose.json").write_text((place / "pose.json").read_text(encoding="utf-8").replace('"r12"', '"r13"'), encoding="utf-8")
        expect(load_pose(place, want) is None, "a pose whose record changed is read")
        put()
        (place / "r12.npy").unlink()
        expect(load_pose(place, want) is None, "a pose without its picture is read")
        # The proof a run must give: the means whole within the pose's own hold.
        run = store / "run"
        run.mkdir()
        test = reference_test(shore, [pose])
        shot = next(s["at"] for s in test["steps"] if "picture" in s)
        facts = [{"key": "harness.clock", "value": {"game_frame": 900}}, {"key": "picture.r12", "value": {"game_frame": 900 + shot}}]
        (run / "facts.jsonl").write_text("\n".join(json.dumps(f) for f in facts), encoding="utf-8")
        line = "[rt] frame 9: paths whole: 100 pixels at 4096 paths, game frame %d, stage time 2.0000\n"
        for name, log in (("no line of whole means", ""), ("means whole before the hold alone", line % (900 + shot - 300)),
                          ("means whole after the picture", line % (900 + shot + 2)), ("the device lost", line % (899 + shot) + "DEVICE REMOVED")):
            (run / "run.log").write_text(log, encoding="utf-8")
            refuses(lambda: proof_of(shore, pose, WHOLE_PATHS, run, test), f"a reference with {name}")
        (run / "run.log").write_text(line % (899 + shot), encoding="utf-8")
        expect(proof_of(shore, pose, WHOLE_PATHS, run, test)["pixels"] == 100, "a whole reference is refused")
    # A picture the tracer did not draw is no candidate.
    good = {"started": True, "gave_up": False, "passes": 38, "refused": 0, "denoiser": "DLSS Ray Reconstruction (x)", "internal": "2560x1440",
            "output": "3840x2160", "taken": [("2560x1440", "3840x2160", "3840x2160")], "device_lost": False, "software": "0", "ended": True, "parts": "preset high sun high"}
    expect(not candidate_faults(good, "dlss") and candidate_faults(good, "built-in"), "a traced run is refused")
    for change in ({"started": False}, {"gave_up": True}, {"passes": 0}, {"refused": 2}, {"denoiser": "the tracer's own filters"}, {"denoiser": None},
                   {"internal": "3840x2160"}, {"output": "3840x2119"},
                   {"taken": [("2560x1413", "3840x2119", "3840x2119"), ("2560x1440", "3840x2160", "3840x2160")]}, {"taken": [("2560x1440", "3840x2160", "3840x2119")]}, {"device_lost": True}, {"software": "1"}, {"software": None}, {"ended": False}, {"parts": "preset low sun low"}):
        faults = candidate_faults({**good, **change}, "dlss")
        expect(faults, f"a run with {change} is a candidate")
        refused.append(f"candidate {change}: {faults[0]}")
    for words in ("DEVICE REMOVED (0x887A0006)", "vkQueueSubmit: VK_ERROR_DEVICE_LOST", "the Device Lost"):
        expect(LOST.search(words), f"{words!r} is no lost card")
    # The run's own result: one fault at a time.
    with tempfile.TemporaryDirectory() as folder:
        root = pathlib.Path(folder)
        (root / "Nebula.exe").write_bytes(b"a")
        sound = {"verdict": "pass", "kind": "pass", "exit": 0, "checks": [{"result": "pass"}], "test": "t", "renderer": "d3d12",
                 "binaries": {"Nebula.exe": file_sha(root / "Nebula.exe")}}
        expect(run_faults(root, root, "t", "d3d12"), "a run with no result is a candidate")
        for change in ({}, {"verdict": "fail"}, {"kind": "env"}, {"exit": 1}, {"exit": False}, {"exit": None}, {"checks": []}, {"checks": [{"result": "fail"}]},
                       {"test": "u"}, {"renderer": "vulkan"}, {"binaries": {}}, {"binaries": {"Nebula.exe": "0"}}):
            (root / "result.json").write_text(json.dumps({**sound, **change}), encoding="utf-8")
            faults = run_faults(root, root, "t", "d3d12")
            expect(bool(faults) == bool(change), f"a run with {change}: {faults}")
            refused.extend(f"result {change}: {f}" for f in faults[:1])
    for text in ("", ",", "shoer", "shore,shoer"):
        refuses(lambda: targets_of(text), f"--targets {text!r}")
    for line in refused:
        print(f"  refused: {line}")
    print(f"visual_loop self-test: pass ({checks} checks, {len(refused)} planted faults refused)")
    return 0


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="what", required=True)
    folder = lambda text: pathlib.Path(text).resolve()  # noqa: E731
    p = sub.add_parser("stamp")
    p.add_argument("--tree", type=folder, required=True)
    p.add_argument("--bin", type=folder, required=True)
    p.add_argument("--build", type=folder, required=True)
    how = p.add_mutually_exclusive_group(required=True)
    how.add_argument("--ninja", help="this build folder's own ninja: it is asked whether anything is left to build")
    how.add_argument("--fast", type=folder, metavar="RESULT.json", help="fast_build.py's result in place of --ninja and --built")
    p.add_argument("--built", action="append", default=[], metavar="NAME=PATH", help="a bin file and the build folder's path of it")
    for name in ("candidate", "reference", "look"):
        p = sub.add_parser(name)
        p.add_argument("--targets", required=True)
        p.add_argument("--bin", type=folder, required=True)
        p.add_argument("--pak", type=folder, required=True)
        p.add_argument("--renderer", default="d3d12", choices=("d3d12", "vulkan"))
        if name != "look":
            p.add_argument("--warm", type=folder)
            p.add_argument("--agent", type=int, default=3)
        if name != "reference":
            p.add_argument("--out", type=folder, required=True)
            p.add_argument("--denoiser", default="dlss", choices=tuple(DENOISERS), help="the one the run must have drawn with")
        if name != "candidate":
            p.add_argument("--store", type=folder, required=True)
            p.add_argument("--paths", type=int, default=WHOLE_PATHS)
        if name == "candidate":
            p.add_argument("--from-start", action="store_true", help="the tracer from the program's start, as shimmer_judge captures (the control)")
        if name == "reference":
            p.add_argument("--work", type=folder, required=True)
            p.add_argument("--poses", help="held and camera places, by comma (default: what a verdict needs)")
            p.add_argument("--dry-run", action="store_true")
            p.add_argument("--each", type=int, default=1, help="places a launch")
        if name == "look":
            p.add_argument("--modes", default="still,moving")
            p.add_argument("--early", action="store_true", help="with no reference of this program, judge against the newest of other sources: an early word, never a pass")
    p = sub.add_parser("compare")
    p.add_argument("a", type=folder)
    p.add_argument("b", type=folder)
    p = sub.add_parser("changed", help="the tiles in which b's still pictures differ from a's by more than a repeat of a's does")
    p.add_argument("a", type=folder)
    p.add_argument("b", type=folder)
    p.add_argument("--again", type=folder, required=True, nargs="+", help="more captures of a's program: three or more")
    p.add_argument("--most", type=int, default=8)
    sub.add_parser("self-test")
    args = parser.parse_args(argv)
    try:
        if args.what == "self-test":
            return self_test()
        if args.what == "stamp":
            record = (stamp_fast(args.tree, args.bin, args.fast, args.build) if args.fast else
                      stamp(args.tree, args.bin, dict(b.split("=", 1) for b in args.built), args.ninja, args.build))
            print(json.dumps({k: record[k] for k in ("commit", "dirty", "profile", "local_only", "tree", "reference")}))
            return 0
        if args.what == "compare":
            found = compare(args.a, args.b)
            for name, d in found.items():
                print(name, json.dumps(d))
            if not found:
                raise Fault("the two captures have no picture in common")
            return 0 if all(d["same"] for d in found.values()) else 1
        return {"candidate": cmd_candidate, "reference": cmd_reference, "look": cmd_look, "changed": cmd_changed}[args.what](args)
    except Fault as fault:
        print(f"visual_loop: {fault}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    # Its games are started here, not by luma_test.py's own command: silent, unseen and watched while the background mode is on.
    sys.path.append(str(pathlib.Path(__file__).resolve().parents[1] / "fleet"))
    import background
    started_again = background.again() if sys.argv[1:2] in (["candidate"], ["reference"]) else None
    sys.exit(main() if started_again is None else started_again)
