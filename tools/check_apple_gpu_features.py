"""Keeps the Metal renderer's Apple-GPU-only features behind the device's answers, so an Intel Mac (Intel or AMD
graphics, no MTLGPUFamilyApple) takes the fallbacks: render targets in memory, no tile shaders, no MetalFX, its
CPU-written textures managed and its GPU's own private.

  python tools/check_apple_gpu_features.py [--root <tree>]

Exit 0: every use is guarded. 1: a use is not (each printed with its file and line). Run by ctest
(galaxy_apple_gpu_features_check); its own checks are check_apple_gpu_features_test.py.

The rules:
  - Tile memory and tile shaders (memoryless storage, tile pipelines, imageblocks, raster order groups) appear only
    where a line at most GUARD_LINES above names the device's answer (memoryless, tile_based or apple_gpu).
  - MetalFX's classes appear only in metalfx_mtl.mm, whose makers each ask caps().metalfx_spatial or metalfx_temporal
    first, and as the class names mtl_context.mm asks supportsDevice: of.
  - An Apple family is asked of the device (supportsFamily:) only in mtl_context.mm's caps_of, and caps_of takes
    memoryless and MetalFX from apple_gpu_features (runtime/include/galaxy/render/apple_gpu_features.h).
  - A CPU-written texture is shared memory only on an Apple GPU (mtl_context.mm create_texture): managed on an Intel Mac.
"""
import argparse
import pathlib
import re
import sys

FOLDERS = ("runtime/src/render/mtl", "runtime/include/galaxy/render/mtl", "platform/apple")
SUFFIXES = {".mm", ".m", ".h", ".hpp", ".cpp", ".metal", ".msl"}
GUARD_LINES = 8
TILE_ONLY = re.compile(
    r"\b(MTLStorageModeMemoryless|MTLResourceStorageModeMemoryless|MTLTileRenderPipelineDescriptor|setTileBytes|"
    r"setTileBuffer|setTileTexture|setTileSamplerState|dispatchThreadsPerTile|tileWidth|tileHeight|"
    r"imageblockSampleLength|newRenderPipelineStateWithTileDescriptor|threadgroup_imageblock|raster_order_group|"
    r"imageblock_data_rate)\b|\[\[\s*imageblock|\bimageblock\s*<")
TILE_GUARD = re.compile(r"\b(memoryless|tile_based|apple_gpu)\b")
METALFX = re.compile(r"\bMTLFX\w*|<MetalFX/")
APPLE_FAMILY = re.compile(r"supportsFamily:\s*(MTLGPUFamilyApple\d+|static_cast<MTLGPUFamily>\(\s*1000)")
METALFX_FILE = "runtime/src/render/mtl/metalfx_mtl.mm"
CONTEXT_FILE = "runtime/src/render/mtl/mtl_context.mm"


def without_comment(line):
    at = line.find("//")
    return line if at < 0 else line[:at]


def sources(root):
    for folder in FOLDERS:
        base = root / folder
        if base.is_dir():
            for path in sorted(base.rglob("*")):
                if path.suffix in SUFFIXES and path.is_file():
                    yield path


def problems(root):
    found = []
    context_text = ""
    metalfx_text = ""
    for path in sources(root):
        name = path.relative_to(root).as_posix()
        lines = path.read_text(encoding="utf-8", errors="replace").splitlines()
        if name == CONTEXT_FILE:
            context_text = "\n".join(lines)
        if name == METALFX_FILE:
            metalfx_text = "\n".join(lines)
        for number, raw in enumerate(lines, 1):
            line = without_comment(raw)
            if TILE_ONLY.search(line):
                above = lines[max(0, number - 1 - GUARD_LINES):number]
                if not any(TILE_GUARD.search(without_comment(l)) for l in above):
                    found.append(f"{name}:{number}: tile memory or a tile shader with no device answer above it "
                                 f"(memoryless, tile_based or apple_gpu within {GUARD_LINES} lines): {raw.strip()}")
            if METALFX.search(line) and name != METALFX_FILE:
                quoted_only = name == CONTEXT_FILE and not METALFX.search(re.sub(r'"[^"]*"', '""', line))
                if not quoted_only:
                    found.append(f"{name}:{number}: MetalFX outside {METALFX_FILE}: {raw.strip()}")
            if APPLE_FAMILY.search(line) and name != CONTEXT_FILE:
                found.append(f"{name}:{number}: an Apple family asked outside {CONTEXT_FILE} caps_of: {raw.strip()}")
    if context_text:
        if "apple_gpu_features(" not in context_text:
            found.append(f"{CONTEXT_FILE}: caps_of does not take its answers from apple_gpu_features")
        for field in ("memoryless", "metalfx_spatial", "metalfx_temporal", "metalfx_interpolation"):
            for match in re.finditer(rf"caps\.{field}\s*=\s*([^;]+);", context_text):
                if match.group(1).strip() != f"features.{field}":
                    found.append(f"{CONTEXT_FILE}: caps.{field} = {match.group(1).strip()} (not apple_gpu_features')")
        if not re.search(r"mode\s*=\s*caps_\.apple_gpu\s*\?\s*MTLStorageModeShared\s*:\s*MTLStorageModeManaged", context_text):
            found.append(f"{CONTEXT_FILE}: a CPU-written texture is not managed on an Intel Mac (apple_gpu ? Shared : Managed)")
    else:
        found.append(f"{CONTEXT_FILE}: not found")
    if metalfx_text:
        for field in ("metalfx_spatial", "metalfx_temporal"):
            if f"caps().{field}" not in metalfx_text:
                found.append(f"{METALFX_FILE}: no maker asks caps().{field} first")
    return found


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--root", default=str(pathlib.Path(__file__).resolve().parent.parent))
    args = parser.parse_args(argv)
    root = pathlib.Path(args.root)
    found = problems(root)
    for problem in found:
        print(problem)
    if found:
        print(f"check_apple_gpu_features: {len(found)} use(s) an Intel Mac would take")
        return 1
    print("check_apple_gpu_features: every Apple-GPU-only feature is behind the device's answer")
    return 0


if __name__ == "__main__":
    sys.exit(main())
