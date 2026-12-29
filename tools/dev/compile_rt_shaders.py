# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""The tracer's shaders, compiled at build into one header: compile_rt_shaders.py dxil|spirv DXC OUT.h

Each shader is kept by content in OUT's folder (shader_cache.py): a build compiles the ones whose own sources changed.
compile_rt_shaders.py dev dxil|spirv DXC OUT.bin writes the table as dev/rt_shaders.bin instead, which a program started
with --diagnostics reads in place of its linked shaders (no link for a shader edit; the `extra` rows stay the linked ones).
Beside OUT.h it writes OUT.h.stamp: what the header was made from (every file a shader reads, the list, these two
scripts) and the header's own hash. compile_rt_shaders.py stamp dxil|spirv FOLDER holds a ready header in FOLDER against
this tree by it (cmake/rt_ready_headers.cmake: a build given headers made elsewhere takes them only when they fit);
compile_rt_shaders.py stamp --write dxil|spirv FOLDER writes the stamp of a header that is there.
compile_rt_shaders.py includes dxil|spirv DXC OUT.h checks that no shader reads a file its key leaves out (dxc -M).

runtime/shaders/rt/shaders.tsv lists them (name, file, entry, use). The rows whose use is `table` are the shader table, in
RtShader's order (galaxy/render/rt/rt_shaders.h): the header's kRtShaders holds exactly those, and rt_shaders.cpp refuses
a table of another length. The rows whose use is `extra` (the denoisers' and MetalFX's guide packers, which the tier
that runs them binds on its own) go into kRtExtraShaders, by name. The rows whose use is `raster` are pixel stages the
renderer draws with (shader model 6.6 pixel shaders), in kRtRasterShaders by name; none now: the visibility buffer is
drawn by each draw's own programs in their vis form (program.hlsli NATIVE_VIS). One HLSL source serves every back end: dxc writes DXIL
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
decides elsewhere.

compile_rt_shaders.py gate DXC [SPIRV_VAL]: the visibility, pose, offset and height shaders' gate (w2): rt_pose,
vis_buffer (both pixel stages), vis_resolve, rt_primary_vis, rt_omm, rt_query, rt_offset and height_pom (the last three
through kernels that call every function they give) each compiled for DXIL 6.9 (-D NEBULA_SM69), DXIL 6.6 and SPIR-V
(the build's own Vulkan flags, validated by spirv-val where it is given), each with no message under -WX. And the rules
the compiler cannot see: rt_primary_vis traces nothing and reads no depth (no ray, no slack, no planet allowance: the
visibility buffer is looked up, audit 02 2.5), but for the clear layer's water where the stage's traced rings take a
body (rt_water_vis.hlsli: the whole sea's displaced surface in place of the game's grid about the player): that one ray
meets the blended mask alone, names only items marked kItemRinged, reads no depth, and is asked only under the clear
layer's pass (g_pass.x 1) with rings placed (g_pass.y 1); rt_same_surface's facing cut never splits one flat face by the guide
normal's own packing (the largest step between neighbouring cells of rt_pack_normal's octahedral grid, recomputed here) and is never
under 0.95; and the shaders'
constants are the CPU's that the tests hold them to (rt_offset.h, height_displace.h, vis_buffer.h)."""
import hashlib
import os
import re
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import shader_cache  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SOURCES = os.path.join(ROOT, "runtime", "shaders", "rt")
HOST_BINDINGS = os.path.join(ROOT, "runtime", "src", "render", "rt", "rt_bindings.hlsli")
PROFILE = "cs_6_6"
RASTER_PROFILE = "ps_6_6"
# DXC inlines a whole shader before it packs the ids again, and the reference picture's passes the 4,194,303 ids it allows
# by default ("ID overflow"). This raises that limit for the compile alone; the module written is compact (129,225 ids).
SPIRV_ROOM = ["-fspv-max-id", "16000000"]
# The most ids every driver takes in the module it is given: a written module past it fails here, not on a device.
ID_BOUND = 0x3FFFFF
USES = ("table", "extra", "raster")
QUERY_HEADER = os.path.join(SOURCES, "rt_query.hlsli")

# The query check's kernel: a nearest and an any query of rt_query.hlsli's form, a candidate tested by an alpha read.
QUERY_KERNEL = r"""
RaytracingAccelerationStructure g_scene : register(t0);
ByteAddressBuffer g_alpha : register(t1);
RWByteAddressBuffer g_out : register(u0);
#include "rt_query.hlsli"
bool there(uint instance_id, uint primitive, float2 where_) {
    const uint at = (instance_id * 4096u + primitive) * 4u;
    const float alpha = asfloat(g_alpha.Load(at)) * (1.0f - where_.x - where_.y) + asfloat(g_alpha.Load(at + 4u)) * where_.x +
                        asfloat(g_alpha.Load(at + 8u)) * where_.y;
    return alpha >= 0.5f;
}
[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    RayDesc ray;
    ray.Origin = float3(float(id.x), 0.0f, 0.0f);
    ray.Direction = float3(0.0f, 0.0f, 1.0f);
    ray.TMin = 0.0f;
    ray.TMax = 1000.0f;
    NEBULA_RAY_QUERY(RAY_FLAG_NONE) near_;
    near_.TraceRayInline(g_scene, (id.x & 1u) != 0u ? RAY_FLAG_CULL_BACK_FACING_TRIANGLES : RAY_FLAG_NONE, 0xFFu, ray);
    while (near_.Proceed()) {
        if (near_.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE &&
            there(near_.CandidateInstanceID(), near_.CandidatePrimitiveIndex(), near_.CandidateTriangleBarycentrics())) {
            near_.CommitNonOpaqueTriangleHit();
        }
    }
    NEBULA_RAY_QUERY(RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH) any_;
    any_.TraceRayInline(g_scene, RAY_FLAG_NONE, 0x0Fu, ray);
    while (any_.Proceed()) {
        if (any_.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE &&
            there(any_.CandidateInstanceID(), any_.CandidatePrimitiveIndex(), any_.CandidateTriangleBarycentrics())) {
            any_.CommitNonOpaqueTriangleHit();
        }
    }
    const bool hit = near_.CommittedStatus() == COMMITTED_TRIANGLE_HIT;
    g_out.Store4(id.x * 16u, uint4(hit ? near_.CommittedPrimitiveIndex() : 0xFFFFFFFFu, hit ? asuint(near_.CommittedRayT()) : 0u,
                                   any_.CommittedStatus() == COMMITTED_TRIANGLE_HIT ? 1u : 0u, 0u));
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
        code = source_text(path)
        if "RAY_FLAG_FORCE_OMM_2_STATE" in code:
            failures.append("%s forces micromaps to two states (RAY_FLAG_FORCE_OMM_2_STATE)" % os.path.basename(path))
        # A query of another form than rt_query.hlsli's meets no micromap (the device check, which has none, is its own).
        if "RayQuery<" in code and os.path.basename(path) not in ("rt_query.hlsli", "rt_probe.hlsl"):
            failures.append("%s: a ray query not of rt_query.hlsli's form (NEBULA_RAY_QUERY)" % os.path.basename(path))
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


# The gate's kernels for the two headers that have no entry of their own: every function each gives, called.
OFFSET_KERNEL = r"""
ByteAddressBuffer g_in : register(t0);
RWByteAddressBuffer g_out : register(u0);
#include "rt_offset.hlsli"
[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    const uint at = id.x * 48u;
    const float3 p = asfloat(g_in.Load3(at)), ng = normalize(asfloat(g_in.Load3(at + 12u)));
    const float3 ns = normalize(asfloat(g_in.Load3(at + 24u))), wi = normalize(asfloat(g_in.Load3(at + 36u)));
    float3 a[3] = {p, p + float3(1.0f, 0.0f, 0.0f), p + float3(0.0f, 1.0f, 0.0f)};
    float3 n[3] = {ns, ng, normalize(ns + ng)};
    const float3 start = shadow_ray_start(p, ng, ns, wi, a, n, float3(0.2f, 0.3f, 0.5f));
    const float3 through = offset_ray_toward(p, ng, -wi);
    g_out.Store4(id.x * 32u, uint4(asuint(start), asuint(chiang_factor(ng, ns, wi))));
    g_out.Store4(id.x * 32u + 16u, uint4(asuint(through), rt_record_thin(g_in.Load(at)) ? 1u : 0u));
}
"""

HEIGHT_KERNEL = r"""
Texture2D<float> g_field : register(t0);
ByteAddressBuffer g_in : register(t1);
SamplerState g_linear : register(s0);
RWByteAddressBuffer g_out : register(u0);
#include "height_pom.hlsli"
[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    const uint at = id.x * 48u;
    const uint slot = g_in.Load(at);
    const float2 uv = asfloat(g_in.Load2(at + 4u));
    const float3 view = normalize(asfloat(g_in.Load3(at + 12u))), light = normalize(asfloat(g_in.Load3(at + 24u)));
    const float4 more = asfloat(g_in.Load4(at + 32u));
    const PomHit hit = pom_trace(g_field, g_linear, slot, uv, view, more.x, more.y, more.z, 0.0f, more.w);
    const float lit = pom_shadow(g_field, g_linear, slot, hit, light, more.x, more.y);
    g_out.Store4(id.x * 32u, uint4(asuint(hit.uv), asuint(hit.depth), hit.steps));
    g_out.Store4(id.x * 32u + 16u, uint4(asuint(hit.strength), asuint(lit), 0u, 0u));
}
"""

# The clear layer's water rings (rt_water_vis.hlsli), the one ray primary visibility may trace: what its source must hold
# and may not use, and how rt_primary_vis.hlsl asks it.
WATER_VIS_HOLDS = ("kMaskBlended", "kItemRinged", "RAY_FLAG_FORCE_NON_OPAQUE")
WATER_VIS_FORBIDDEN = ("g_depth_map", "rt_eye_z", "kPlanetBulge", "slack", "kMaskOpaque", "kMaskSolid", "kMaskDraws", "kMaskCutout", "TraceRay(")
WATER_VIS_ASKED = "g_pass.x == 1u && g_pass.y == 1u"
# The one slack the rings may name: the clear layer's (rt_common.hlsli kClearSlack), and only where their ray ends past the
# drawn surface (water_vis_reach: a length, from the visibility buffer's place, no depth read or compared). Caught by "slack",
# it refused the gate with every rule held; any other slack, or this one elsewhere in the rings, is still refused.
WATER_VIS_SLACK, WATER_VIS_SLACK_IN = "kClearSlack", "float water_vis_reach("
# What rt_primary_vis may not use: a ray, the drawn depth, or anything of the depth-slack test it replaced.
PRIMARY_VIS_FORBIDDEN = ("RayQuery", "TraceRay", "RayDesc", "rt_query_", "rt_eye_ray", "nearest_on_ray", "rt_eye_z", "kPlanetBulge", "slack",
                         "second_on_depth", "planet_behind", "clear_on_ray", "g_depth_map", "rt_far", "g_scene")
# The constants a shader shares with its CPU form: (C++ header, its name, HLSL file, its name).
SHARED_CONSTANTS = [
    ("rt_offset.h", "kOffsetOrigin", "rt_offset.hlsli", "kOffsetOrigin"),
    ("rt_offset.h", "kOffsetFloatScale", "rt_offset.hlsli", "kOffsetFloatScale"),
    ("rt_offset.h", "kOffsetIntScale", "rt_offset.hlsli", "kOffsetIntScale"),
    ("height_displace.h", "kHeightNone", "height_pom.hlsli", "kPomNoHeight"),
    ("height_displace.h", "kPomMinSteps", "height_pom.hlsli", "kPomMinSteps"),
    ("height_displace.h", "kPomMaxSteps", "height_pom.hlsli", "kPomMaxSteps"),
    ("height_displace.h", "kPomMinCos", "height_pom.hlsli", "kPomMinCos"),
    ("vis_buffer.h", "kVisNoPrimitive", "vis_buffer.hlsl", "kVisNoPrimitive"),
]
RT_INCLUDE = os.path.join(ROOT, "runtime", "include", "galaxy", "render", "rt")


def constants_of(path):
    """Every `kName = expression` in a source (C++ constexpr or HLSL static const), evaluated."""
    import re
    text = source_text(path)
    found = {}
    for m in re.finditer(r"\b(k[A-Za-z0-9_]+)\s*=\s*([^;{}]+?)\s*(?=[;,]\s*(?:k[A-Za-z0-9_]+\s*=|$|\n|\s))", text):
        expr = m.group(2)
        if "(" in expr and not re.fullmatch(r"[\s0-9a-fA-FxXuUfF.eE+\-*/<>()k_A-Za-z]*", expr):
            continue
        expr = re.sub(r"\b(0x[0-9A-Fa-f]+)[uU]\b", r"\1", expr)
        expr = re.sub(r"\b(\d+\.?\d*(?:[eE][-+]?\d+)?)[fFuU]\b", r"\1", expr)
        expr = re.sub(r"\b(k[A-Za-z0-9_]+)\b", lambda r: "(%r)" % found[r.group(1)] if r.group(1) in found else r.group(1), expr)
        try:
            found[m.group(1)] = eval(expr, {"__builtins__": {}}, {})
        except Exception:
            continue
    return found


def packing_step_degrees():
    """The largest angle between neighbouring cells (edge or diagonal) of rt_pack_normal's octahedral grid, its cells
    by axis read from the packing itself (kRtPackAcross, kRtPackDown)."""
    import math
    import re
    text = source_text(os.path.join(SOURCES, "rt_bindings.hlsli"))
    across, down = (re.search(r"\bkRtPack%s\s*=\s*(\d+)\.0f" % name, text) for name in ("Across", "Down"))
    if not across or not down:
        return None
    most, tall = int(across.group(1)), int(down.group(1))

    def unoct(x, y):
        z = 1.0 - abs(x) - abs(y)
        if z < 0.0:
            x, y = (1.0 - abs(y)) * (1.0 if x >= 0.0 else -1.0), (1.0 - abs(x)) * (1.0 if y >= 0.0 else -1.0)
        length = math.sqrt(x * x + y * y + z * z)
        return (x / length, y / length, z / length)

    cells = [[unoct(i / most * 2.0 - 1.0, j / tall * 2.0 - 1.0) for j in range(tall + 1)] for i in range(most + 1)]
    worst = 0.0
    for i in range(most + 1):
        for j in range(tall + 1):
            for di, dj in ((1, 0), (0, 1), (1, 1), (1, -1)):
                if 0 <= i + di <= most and 0 <= j + dj <= tall:
                    d = sum(a * b for a, b in zip(cells[i][j], cells[i + di][j + dj]))
                    worst = max(worst, math.degrees(math.acos(max(-1.0, min(1.0, d)))))
    return worst


def check_gate_rules():
    import math
    failures = []
    text = source_text(os.path.join(SOURCES, "rt_primary_vis.hlsl"))
    for word in PRIMARY_VIS_FORBIDDEN:
        if word.lower() in text.lower():
            failures.append("rt_primary_vis.hlsl uses %s: primary visibility is the raster's visibility buffer looked up (no ray, no depth, no slack)" % word)
    rings = source_text(os.path.join(SOURCES, "rt_water_vis.hlsli"))
    for word in WATER_VIS_HOLDS:
        if word not in rings:
            failures.append("rt_water_vis.hlsli has no %s: the clear layer's ray meets the blended rings alone" % word)
    reach_at = rings.find(WATER_VIS_SLACK_IN)
    reach_end = rings.find("\n}", reach_at) if reach_at >= 0 else -1
    reach = rings[reach_at:reach_end] if reach_end >= 0 else ""
    if rings.count(WATER_VIS_SLACK) != reach.count(WATER_VIS_SLACK):
        failures.append("rt_water_vis.hlsli uses %s outside water_vis_reach: the rings' ray meets the blended rings alone and reads no depth"
                        % WATER_VIS_SLACK)
    unslacked = re.sub(r"\b%s\b" % WATER_VIS_SLACK, "", rings)
    for word in WATER_VIS_FORBIDDEN:
        if word.lower() in unslacked.lower():
            failures.append("rt_water_vis.hlsli uses %s: the rings' ray meets the blended rings alone and reads no depth" % word)
    if rings.count("TraceRayInline") != 1:
        failures.append("rt_water_vis.hlsli traces %d rays: one, the eye's against the rings" % rings.count("TraceRayInline"))
    asked = text.find("water_rings_seen(")
    if asked < 0 or WATER_VIS_ASKED not in text[:asked] or text.find("water_rings_seen(", asked + 1) >= 0:
        failures.append("rt_primary_vis.hlsl asks the rings (water_rings_seen) outside the clear layer's pass with rings placed (%s), or more than once" % WATER_VIS_ASKED)
    step = packing_step_degrees()
    facing = constants_of(os.path.join(SOURCES, "rt_same_surface.hlsli")).get("kRtSameFacing")
    if step is None or facing is None:
        failures.append("rt_same_surface: the facing cut or the normal's packing could not be read")
    else:
        loosest, tightest = 0.95, math.cos(math.radians(step))
        if not loosest <= facing <= tightest:
            failures.append("rt_same_surface.hlsli kRtSameFacing %.4f: the packed normal's largest step is %.2f degrees, so the cut is %.4f to %.4f"
                            % (facing, step, loosest, tightest))
    for header, name, shader, shader_name in SHARED_CONSTANTS:
        cpu = constants_of(os.path.join(RT_INCLUDE, header)).get(name)
        gpu = constants_of(os.path.join(SOURCES, shader)).get(shader_name)
        if cpu is None or gpu is None or not math.isclose(float(cpu), float(gpu), rel_tol=0.0, abs_tol=0.0):
            failures.append("%s %s (%r) and %s %s (%r) differ: the tests hold the shader to the CPU's form" % (header, name, cpu, shader, shader_name, gpu))
    pom = source_text(os.path.join(SOURCES, "height_pom.hlsli"))
    for function in ("PomHit pom_trace(", "float pom_shadow("):
        body = pom[pom.find(function):]
        body = body[:body.find("\n}\n")]
        if function not in pom or "kPomNoHeight" not in body or (body.find("pom_depth(") >= 0 and body.find("pom_depth(") < body.find("kPomNoHeight")):
            failures.append("height_pom.hlsli %s: a material with no height must return before any sample" % function.split("(")[0])
    return failures


def check_gate(dxc, spirv_val):
    """compile_rt_shaders.py gate: the w2 shaders for DXIL 6.9, DXIL 6.6 and SPIR-V, each with no message, and the rules."""
    import tempfile
    failures = check_gate_rules()
    rows = {r[0]: r for r in rows_of(os.path.join(SOURCES, "shaders.tsv"))}
    work = tempfile.mkdtemp(prefix="rt_gate_")
    units = []
    for name in ("pose", "vis_resolve", "primary_vis", "omm"):
        if name not in rows:
            failures.append("shaders.tsv has no row %s" % name)
            continue
        _, file, entry, use = rows[name]
        units.append((name, os.path.join(SOURCES, file), entry, "ps" if use == "raster" else "cs"))
    for name, kernel in (("rt_query", QUERY_KERNEL), ("rt_offset", OFFSET_KERNEL), ("height_pom", HEIGHT_KERNEL)):
        path = os.path.join(work, name + "_gate.hlsl")
        with open(path, "w", encoding="utf-8", newline="\n") as f:
            f.write(kernel)
        units.append((name, path, "main", "cs"))
    vulkan = ["-spirv", *SPIRV_ROOM, "-fspv-entrypoint-name=main", "-fspv-target-env=vulkan1.2", "-fvk-t-shift", "0", "all", "-fvk-s-shift", "100", "all",
              "-fvk-u-shift", "200", "all", "-fvk-b-shift", "300", "all", "-DNEBULA_VULKAN=1"]
    compiled = 0
    for name, path, entry, stage in units:
        for label, model, extra, suffix in (("dxil-6.9", "6_9", ["-D", "NEBULA_SM69=1"], ".dxil"), ("dxil-6.6", "6_6", [], ".dxil"),
                                            ("spirv", "6_6", vulkan, ".spv")):
            target = os.path.join(work, "%s-%s%s" % (name, label, suffix))
            command = [dxc, "-nologo", "-T", "%s_%s" % (stage, model), "-E", entry, "-O3", "-WX", "-HV", "2021", "-I", SOURCES] + extra + [path, "-Fo", target]
            done = subprocess.run(command, capture_output=True, text=True)
            said = (done.stdout + done.stderr).strip()
            if done.returncode != 0 or not os.path.exists(target) or said:
                failures.append("%s %s: %s" % (name, label, said or "no output"))
                continue
            if suffix == ".spv" and spirv_val:
                checked = subprocess.run([spirv_val, "--target-env", "vulkan1.2", target], capture_output=True, text=True)
                if checked.returncode != 0 or (checked.stdout + checked.stderr).strip():
                    failures.append("%s spirv-val: %s" % (name, (checked.stdout + checked.stderr).strip()))
                    continue
            compiled += 1
    if failures:
        for line in failures:
            sys.stderr.write(line + "\n")
        sys.stderr.write("gate: %d of %d compiled, %d refused\n" % (compiled, len(units) * 3, len(failures)))
        return 1
    print("gate: %d shaders x 3 outputs (DXIL 6.9, DXIL 6.6, SPIR-V%s), 0 messages; rules hold" % (len(units), " validated" if spirv_val else ""))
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


def units_of(backend, rows, work, nonce):
    """The compiles of one backend, as shader_cache.compile_all takes them, and the sources they read."""
    units = []
    for name, file, entry, use in rows:
        named = entry + "_cold" + nonce if nonce else entry
        options = ["-nologo", "-T", RASTER_PROFILE if use == "raster" else PROFILE, "-E", named, "-O3", "-WX", "-HV", "2021"]
        if nonce:
            options += ["-D", "%s=%s" % (entry, named)]
        if backend == "spirv":
            # Every module's entry point is `main` in SPIR-V, whatever its HLSL name (rt_vk_backend.cpp makes each pipeline
            # with pName "main"; the SHaRC passes' entries are named sharc_clear, sharc_update, sharc_resolve).
            options += ["-spirv", *SPIRV_ROOM, "-fspv-entrypoint-name=main", "-fspv-target-env=vulkan1.2", "-fvk-t-shift", "0", "all", "-fvk-s-shift", "100", "all",
                        "-fvk-u-shift", "200", "all", "-fvk-b-shift", "300", "all", "-DNEBULA_VULKAN=1"]
        units.append(("%s %s (%s)" % (file, entry, backend), os.path.join(SOURCES, file), options,
                      os.path.join(work, name + (".dxil" if backend == "dxil" else ".spv"))))
    folders = [SOURCES, os.path.join(SOURCES, "..", "water"), os.path.join(SOURCES, "..", "pbr")]
    return units, shader_cache.Sources([SOURCES], folders)


BYTE_TEXT = [str(b) for b in range(256)]


def byte_lines(data):
    return "\n".join("    " + ",".join([BYTE_TEXT[b] for b in data[at:at + 24]]) + "," for at in range(0, len(data), 24))


def dev_file(table):
    """dev/rt_shaders.bin, which a program started with --diagnostics takes in place of its linked table (rt_shaders.cpp
    dev_rt_load): the magic, the count, each shader's place and size in RtShader's order, then the shaders on 16 bytes."""
    import struct
    at = 12 + 8 * len(table)
    places, parts = [], []
    for data in table:
        pad = -at % 16
        parts.append(b"\0" * pad + data)
        places.append(struct.pack("<II", at + pad, len(data)))
        at += pad + len(data)
    return b"NBRTSH01" + struct.pack("<I", len(table)) + b"".join(places) + b"".join(parts)


def stamp_of(backend, header):
    """What OUT.h.stamp says of a header made from this tree. Line ends are not part of a source's text here: a header
    made on a checkout with one kind fits a checkout with the other."""
    units, sources = units_of(backend, rows_of(os.path.join(SOURCES, "shaders.tsv")), "", "")
    read = {os.path.join(SOURCES, "shaders.tsv"), os.path.abspath(__file__), os.path.abspath(shader_cache.__file__)}
    for unit in units:
        read.update(sources.closure(unit[1])[0])
    made = hashlib.sha256()
    for name, path in sorted((os.path.relpath(os.path.abspath(p), ROOT).replace("\\", "/"), p) for p in read):
        with open(path, "rb") as f:
            text = f.read().replace(b"\r\n", b"\n")
        made.update(("%s %d\n" % (name, len(text))).encode() + text)
    with open(header, "rb") as f:
        bytes_ = f.read()
    return "nebula-rt-header 1\nbackend %s\nnonce %s\nsources %s\nheader %s\n" % (
        backend, os.environ.get("RT_SHADER_NONCE", ""), made.hexdigest(), hashlib.sha256(bytes_).hexdigest())


def stamp(args):
    write = args[:1] == ["--write"]
    args = args[1:] if write else args
    if len(args) != 2 or args[0] not in ("dxil", "spirv"):
        sys.stderr.write("compile_rt_shaders.py stamp [--write] dxil|spirv FOLDER\n")
        return 2
    header = os.path.join(args[1], "rt_shaders_%s.h" % args[0])
    if not os.path.isfile(header):
        sys.stderr.write("%s is not there\n" % header)
        return 1
    wanted = stamp_of(args[0], header)
    if write:
        shader_cache.write_if_changed(header + ".stamp", wanted.encode())
        return 0
    try:
        with open(header + ".stamp", "rb") as f:
            said = f.read().decode("utf-8", "replace").replace("\r\n", "\n")
    except OSError:
        sys.stderr.write("%s has no stamp beside it: nothing says what it was made from\n" % header)
        return 1
    if said != wanted:
        lines = [a.split(" ")[0] for a, b in zip(wanted.split("\n"), said.split("\n")) if a != b] or ["form"]
        sys.stderr.write("%s does not fit this tree (%s differs): make it again from these sources\n" % (header, ", ".join(lines)))
        return 1
    return 0


def main():
    if len(sys.argv) >= 2 and sys.argv[1] == "stamp":
        return stamp(sys.argv[2:])
    if len(sys.argv) >= 3 and sys.argv[1] == "query":
        return check_query(sys.argv[2], sys.argv[3] if len(sys.argv) > 3 else None)
    if len(sys.argv) >= 3 and sys.argv[1] == "gate":
        return check_gate(sys.argv[2], sys.argv[3] if len(sys.argv) > 3 else None)
    form = sys.argv.pop(1) if len(sys.argv) == 5 and sys.argv[1] in ("dev", "includes") else "header"
    if len(sys.argv) != 4 or sys.argv[1] not in ("dxil", "spirv"):
        sys.stderr.write("compile_rt_shaders.py [dev|includes] dxil|spirv DXC OUT\n")
        return 2
    backend, dxc, out = sys.argv[1], sys.argv[2], sys.argv[3]
    problem = same_bindings()
    if problem:
        sys.stderr.write(problem + "\n")
        return 1
    work = os.path.splitext(out)[0] + "_objects"
    os.makedirs(work, exist_ok=True)
    rows = rows_of(os.path.join(SOURCES, "shaders.tsv"))
    # A cold start's timing (RTQA-051): RT_SHADER_NONCE set (letters and digits) compiles each entry under a name that
    # carries it, so every module's bytes are new and no driver's cache of an earlier build's pipelines can match them;
    # what each shader does is unchanged. Test builds alone: a release build leaves it unset.
    nonce = os.environ.get("RT_SHADER_NONCE", "")
    if nonce and not nonce.isalnum():
        sys.stderr.write("RT_SHADER_NONCE: letters and digits only\n")
        return 2
    units, sources = units_of(backend, rows, work, nonce)
    if form == "includes":
        missed = shader_cache.includes_check(dxc, units, sources)
        sys.stderr.write("".join(line + "\n" for line in missed))
        print("%s includes: %d shaders, %d file(s) a key leaves out" % (backend, len(units), len(missed)))
        return 1 if missed else 0
    store = shader_cache.Store(os.path.join(work, "kept"))
    made, counts = shader_cache.compile_all(units, dxc, store, sources, ROOT)
    failed = [fault for _, fault in made if fault]
    if backend == "spirv":
        failed += ["%s: its ids pass 0x%X, more than every driver takes" % (row[1], ID_BOUND)
                   for (data, fault), row in zip(made, rows) if not fault and int.from_bytes(data[12:16], "little") > ID_BOUND]
    if failed:
        sys.stderr.write("".join(fault + "\n" for fault in failed))
        sys.stderr.write("%d of %d shaders failed (%s)\n" % (len(failed), len(rows), backend))
        return 1
    said = "%d shaders (%d in the table), %d compiled, %d kept from before, 0 warnings" % (
        len(rows), sum(1 for r in rows if r[3] == "table"), counts["compiled"], counts["kept"])
    if form == "dev":
        table = [data for (data, _), row in zip(made, rows) if row[3] == "table"]
        shader_cache.write_if_changed(out, dev_file(table))
        print("%s dev: %s" % (backend, said))
        return 0
    lines = ["// Generated by tools/dev/compile_rt_shaders.py (" + backend + "); do not edit.", "#include <cstddef>", ""]
    for (name, _, _, _), (data, _) in zip(rows, made):
        lines.append("alignas(4) static const unsigned char g_rt_%s[] = {" % name)
        lines.append(byte_lines(data))
        lines.append("};")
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
    shader_cache.write_if_changed(out, ("\n".join(lines) + "\n").encode())
    shader_cache.write_if_changed(out + ".stamp", stamp_of(backend, out).encode())
    shader_cache.write_depfile(out + ".d", out, [path for unit in units for path in sources.closure(unit[1])[0]])
    print("%s: %s" % (backend, said))
    return 0


sys.exit(main())
