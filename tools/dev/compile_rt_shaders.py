# SPDX-License-Identifier: GPL-3.0-only
"""The tracer's shaders, compiled at build into one header: compile_rt_shaders.py dxil|spirv DXC OUT.h

runtime/shaders/rt/shaders.tsv lists them (name, file, entry, use). The rows whose use is `table` are the shader table, in
RtShader's order (galaxy/render/rt/rt_shaders.h): the header's kRtShaders holds exactly those, and rt_shaders.cpp refuses
a table of another length. The rows whose use is `extra` (the denoisers' and MetalFX's guide packers, which the tier
that runs them binds on its own) go into kRtExtraShaders, by name. The rows whose use is `raster` are pixel stages the
renderer draws with (the visibility buffer's, vis_buffer.hlsl: shader model 6.6 pixel shaders), in kRtRasterShaders by
name. One HLSL source serves every back end: dxc writes DXIL
(shader model 6.6) for Direct3D 12 and SPIR-V (Vulkan 1.2) for Vulkan; Metal translates the SPIR-V
(tools/dev/translate_rt_shaders_msl.py). Every shader compiles with warnings as errors.

Vulkan: registers keep their numbers within a kind (rt_bindings.hlsli): t at 0, s at 100, u at 200, b at 300 of the set
their space names.

The bindings are one file. In a tree that also holds the host's copy (runtime/src/render/rt/rt_bindings.hlsli, which the
host's binding test reads), the two must be the same bytes: a build with two different tables is refused here.

compile_rt_shaders.py query DXC [SPIRV_VAL]: the ray-query form (rt_query.hlsli) compiled for every output from its one
source (audit 02 section 11.6, G-14): DXIL 6.9 with opacity micromaps (-D NEBULA_SM69), DXIL 6.6 without, and SPIR-V for Vulkan
(validated by spirv-val where it is given; Metal translates that SPIR-V). Each must compile with no message; the 6.9
DXIL must allocate its queries with the micromap flag (allocateRayQuery2) and the others must not; and no source may
force micromaps to two states (RAY_FLAG_FORCE_OMM_2_STATE), which would let a micromap decide what the material alone
decides elsewhere."""
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SOURCES = os.path.join(ROOT, "runtime", "shaders", "rt")
HOST_BINDINGS = os.path.join(ROOT, "runtime", "src", "render", "rt", "rt_bindings.hlsli")
PROFILE = "cs_6_6"
RASTER_PROFILE = "ps_6_6"
USES = ("table", "extra", "raster")
QUERY_HEADER = os.path.join(SOURCES, "rt_query.hlsli")

# The query check's kernel: a nearest and an any query through rt_query.hlsli, a candidate tested by an alpha read.
QUERY_KERNEL = r"""
RaytracingAccelerationStructure g_scene : register(t0);
ByteAddressBuffer g_alpha : register(t1);
RWByteAddressBuffer g_out : register(u0);
#include "rt_query.hlsli"
bool rt_query_candidate(RtQueryCandidate c) {
    const uint at = (c.instance_id * 4096u + c.primitive) * 4u;
    const float alpha = asfloat(g_alpha.Load(at)) * (1.0f - c.barycentrics.x - c.barycentrics.y) +
                        asfloat(g_alpha.Load(at + 4u)) * c.barycentrics.x + asfloat(g_alpha.Load(at + 8u)) * c.barycentrics.y;
    return alpha >= 0.5f;
}
[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    RayDesc ray;
    ray.Origin = float3(float(id.x), 0.0f, 0.0f);
    ray.Direction = float3(0.0f, 0.0f, 1.0f);
    ray.TMin = 0.0f;
    ray.TMax = 1000.0f;
    const RtQueryHit near_hit = rt_query_nearest(g_scene, ray, 0xFFu, (id.x & 1u) != 0u);
    const bool blocked = rt_query_any(g_scene, ray, 0x0Fu);
    g_out.Store4(id.x * 16u, uint4(near_hit.hit ? near_hit.primitive : 0xFFFFFFFFu, asuint(near_hit.t), blocked ? 1u : 0u,
                                   kRtQueryMicromaps ? 1u : 0u));
}
"""


def source_text(path):
    """A shader source without its comments (a comment may name what the code must not use)."""
    with open(path, encoding="utf-8") as f:
        text = f.read()
    out, at = [], 0
    while at < len(text):
        if text.startswith("//", at):
            end = text.find("\n", at)
            at = len(text) if end < 0 else end
        elif text.startswith("/*", at):
            end = text.find("*/", at + 2)
            at = len(text) if end < 0 else end + 2
        else:
            out.append(text[at])
            at += 1
    return "".join(out)


def check_query(dxc, spirv_val):
    """compile_rt_shaders.py query: the ray-query form for DXIL 6.9 (micromaps), DXIL 6.6 and SPIR-V, from one source."""
    import tempfile
    failures = []
    for path in [os.path.join(SOURCES, n) for n in sorted(os.listdir(SOURCES)) if n.endswith((".hlsl", ".hlsli"))]:
        if "RAY_FLAG_FORCE_OMM_2_STATE" in source_text(path):
            failures.append("%s forces micromaps to two states (RAY_FLAG_FORCE_OMM_2_STATE)" % os.path.basename(path))
    if not os.path.exists(QUERY_HEADER):
        failures.append("rt_query.hlsli is missing")
    work = tempfile.mkdtemp(prefix="rt_query_")
    kernel = os.path.join(work, "rt_query_check.hlsl")
    with open(kernel, "w", encoding="utf-8", newline="\n") as f:
        f.write(QUERY_KERNEL)
    outputs = [
        ("dxil-6.9", ["-T", "cs_6_9", "-D", "NEBULA_SM69=1"], ".dxil", True),
        ("dxil-6.6", ["-T", "cs_6_6"], ".dxil", False),
        # NEBULA_SM69 set on purpose: the SPIR-V form must be 6.6's whatever the build asks.
        ("spirv-vulkan1.2", ["-T", "cs_6_6", "-D", "NEBULA_SM69=1", "-spirv", "-fspv-target-env=vulkan1.2", "-fspv-entrypoint-name=main"],
         ".spv", False),
    ]
    for label, flags, suffix, micromaps in outputs:
        target = os.path.join(work, "check" + suffix)
        listing = os.path.join(work, "check-" + label + ".txt")
        command = [dxc, "-nologo", "-E", "main", "-O3", "-WX", "-HV", "2021", "-I", SOURCES] + flags + [kernel, "-Fo", target, "-Fc", listing]
        done = subprocess.run(command, capture_output=True, text=True)
        said = (done.stdout + done.stderr).strip()
        if done.returncode != 0 or not os.path.exists(target) or said:
            failures.append("%s: %s" % (label, said or "no output"))
            continue
        with open(listing, encoding="utf-8", errors="replace") as f:
            text = f.read()
        if suffix == ".dxil":
            flagged = "allocateRayQuery2" in text
            if flagged != micromaps:
                failures.append("%s: queries %s the micromap flag" % (label, "lack" if micromaps else "carry"))
            if "allocateRayQuery" not in text:
                failures.append("%s: no ray query allocated" % label)
        else:
            if "OpRayQueryProceedKHR" not in text or "OpRayQueryInitializeKHR" not in text:
                failures.append("%s: no ray query in the module" % label)
            if spirv_val:
                checked = subprocess.run([spirv_val, "--target-env", "vulkan1.2", target], capture_output=True, text=True)
                if checked.returncode != 0:
                    failures.append("%s: spirv-val: %s" % (label, (checked.stdout + checked.stderr).strip()))
        print("%s: compiled, %d bytes%s" % (label, os.path.getsize(target), ", micromaps allowed" if micromaps else ""))
    if failures:
        for line in failures:
            sys.stderr.write(line + "\n")
        return 1
    print("query: 3 outputs from one source, 0 messages")
    return 0


def rows_of(path):
    rows = []
    with open(path, encoding="utf-8") as f:
        lines = f.read().splitlines()
    if not lines or lines[0].split("\t") != ["name", "file", "entry", "use"]:
        raise SystemExit("%s: the header is name, file, entry, use" % path)
    for n, line in enumerate(lines[1:], 2):
        if not line or line.startswith("#"):
            continue
        parts = line.split("\t")
        if len(parts) != 4 or parts[3] not in USES:
            raise SystemExit("%s:%d: four columns, use table, extra or raster" % (path, n))
        rows.append(parts)
    names = [r[0] for r in rows]
    if len(set(names)) != len(names):
        raise SystemExit("%s: a name given twice" % path)
    seen_other = False
    for r in rows:
        if r[3] != "table":
            seen_other = True
        elif seen_other:
            raise SystemExit("%s: the table's rows come first (%s after an extra or raster row)" % (path, r[0]))
    return rows


def same_bindings():
    own = os.path.join(SOURCES, "rt_bindings.hlsli")
    if not os.path.exists(HOST_BINDINGS):
        return None
    with open(own, "rb") as a, open(HOST_BINDINGS, "rb") as b:
        if a.read().replace(b"\r\n", b"\n") != b.read().replace(b"\r\n", b"\n"):
            return "rt_bindings.hlsli: runtime/shaders/rt's and runtime/src/render/rt's differ; the shaders and the host must bind one table"
    return None


def main():
    if len(sys.argv) >= 3 and sys.argv[1] == "query":
        return check_query(sys.argv[2], sys.argv[3] if len(sys.argv) > 3 else None)
    backend, dxc, out = sys.argv[1], sys.argv[2], sys.argv[3]
    if backend not in ("dxil", "spirv"):
        sys.stderr.write("compile_rt_shaders.py dxil|spirv DXC OUT.h\n")
        return 2
    problem = same_bindings()
    if problem:
        sys.stderr.write(problem + "\n")
        return 1
    work = os.path.splitext(out)[0] + "_objects"
    os.makedirs(work, exist_ok=True)
    rows = rows_of(os.path.join(SOURCES, "shaders.tsv"))
    lines = ["// Generated by tools/dev/compile_rt_shaders.py (" + backend + "); do not edit.", "#include <cstddef>", ""]
    failed = 0
    # A cold start's timing (RTQA-051): RT_SHADER_NONCE set (letters and digits) compiles each entry under a name that
    # carries it, so every module's bytes are new and no driver's cache of an earlier build's pipelines can match them;
    # what each shader does is unchanged. Test builds alone: a release build leaves it unset.
    nonce = os.environ.get("RT_SHADER_NONCE", "")
    if nonce and not nonce.isalnum():
        sys.stderr.write("RT_SHADER_NONCE: letters and digits only\n")
        return 2
    for name, file, entry, use in rows:
        target = os.path.join(work, name + (".dxil" if backend == "dxil" else ".spv"))
        if os.path.exists(target):
            os.remove(target)
        named = entry + "_cold" + nonce if nonce else entry
        command = [dxc, "-nologo", "-T", RASTER_PROFILE if use == "raster" else PROFILE, "-E", named, "-O3", "-WX", "-HV", "2021", "-I", SOURCES,
                   os.path.join(SOURCES, file), "-Fo", target]
        if nonce:
            command += ["-D", "%s=%s" % (entry, named)]
        if backend == "spirv":
            # Every module's entry point is `main` in SPIR-V, whatever its HLSL name (rt_vk_backend.cpp makes each pipeline
            # with pName "main"; the SHaRC passes' entries are named sharc_clear, sharc_update, sharc_resolve).
            command += ["-spirv", "-fspv-entrypoint-name=main", "-fspv-target-env=vulkan1.2", "-fvk-t-shift", "0", "all", "-fvk-s-shift", "100", "all",
                        "-fvk-u-shift", "200", "all", "-fvk-b-shift", "300", "all", "-DNEBULA_VULKAN=1"]
        done = subprocess.run(command, capture_output=True, text=True)
        said = (done.stdout + done.stderr).strip()
        if done.returncode != 0 or not os.path.exists(target) or said:
            sys.stderr.write("%s %s (%s): %s\n" % (file, entry, backend, said or "no output"))
            failed += 1
            continue
        with open(target, "rb") as f:
            data = f.read()
        lines.append("alignas(4) static const unsigned char g_rt_%s[] = {" % name)
        for at in range(0, len(data), 24):
            lines.append("    " + ",".join(str(b) for b in data[at:at + 24]) + ",")
        lines.append("};")
    if failed:
        sys.stderr.write("%d of %d shaders failed (%s)\n" % (failed, len(rows), backend))
        return 1
    lines.append("")
    lines.append("// The shader table, in RtShader's order.")
    lines.append("static const struct { const unsigned char* data; std::size_t size; } kRtShaders[] = {")
    for name, _, _, use in rows:
        if use == "table":
            lines.append("    {g_rt_%s, sizeof(g_rt_%s)}," % (name, name))
    lines.append("};")
    lines.append("")
    lines.append("// The guide packers a denoiser tier binds on its own, by name.")
    lines.append("[[maybe_unused]] static const struct { const char* name; const unsigned char* data; std::size_t size; } kRtExtraShaders[] = {")
    for name, _, _, use in rows:
        if use == "extra":
            lines.append("    {\"%s\", g_rt_%s, sizeof(g_rt_%s)}," % (name, name, name))
    lines.append("};")
    lines.append("")
    lines.append("// The renderer's pixel stages for the visibility buffer (vis_buffer.hlsl), by name.")
    lines.append("[[maybe_unused]] static const struct { const char* name; const unsigned char* data; std::size_t size; } kRtRasterShaders[] = {")
    raster = [r for r in rows if r[3] == "raster"]
    for name, _, _, use in raster:
        lines.append("    {\"%s\", g_rt_%s, sizeof(g_rt_%s)}," % (name, name, name))
    if not raster:
        lines.append("    {nullptr, nullptr, 0u},")
    lines.append("};")
    text = "\n".join(lines) + "\n"
    old = None
    if os.path.exists(out):
        with open(out, encoding="utf-8") as f:
            old = f.read()
    if old != text:
        with open(out, "w", encoding="utf-8", newline="\n") as f:
            f.write(text)
    print("%s: %d shaders (%d in the table), 0 warnings" % (backend, len(rows), sum(1 for r in rows if r[3] == "table")))
    return 0


sys.exit(main())
