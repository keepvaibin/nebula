"""Tests of tools/rt_aaa_invariants.py: a clean tree passes, each planted fault is refused by its own check (and by no
other), and the look-alikes that are no fault (a name in a comment or a string, a narrower skip, a skip after the glow,
a note that says raster) pass.

    python -X utf8 -I tools/rt_aaa_invariants_test.py
"""
from __future__ import annotations

import contextlib
import io
import pathlib
import sys
import tempfile

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import rt_aaa_invariants as gate  # noqa: E402

FAILED: list[str] = []


def check(ok: bool, what: str) -> None:
    if not ok:
        FAILED.append(what)
        print(f"FAIL {what}")


HEADER = "model\tmaterial\tclass\troughness\tmetal\tior\tthickness\ttint keep\tbody\tshine\temission\tnote\ttraced\tkind\n"
MATERIALS = ("# a comment: traced raster here is no row\n" + HEADER +
             "crystalcages\tCrystalMat\tglass\t0.015\t0\t1.78\t40\t\t\t\t\tnote: was raster once\thidden\n"
             "coin\tCoinMat\tmetal\t0.14\t1\t\t\t\t\t\t\tgold\t\tgold\n")

SHADER = """// rt_clear.hlsl: framed_through, framed_shell and framed_mirror were deleted (RT-AAA 1.3).
/* kRtFramedCopy kRtFramedMirror kRtDropSunCos */
float clear_main(float3 t) {
    const bool film = t.x > 0.5f;  // not framed_shell
    return film ? 1.0f : 0.0f;
}
"""

GLUE = """// rt_glue.cpp (a sketch of the tracer's item loop)
#include "rt_walk.h"
// kRtDropSunCos and frame_drop_kept were deleted (RT-AAA 1.1).
std::vector<RtGlowLink> rt_glow_chain(const std::byte* vertices, std::uint32_t count);
std::vector<RtGlowLink> rt_glow_chain(const std::byte* vertices, std::uint32_t count) {
    return {};
}
void RenderCore::rt_scene(const List& list) {
    const char* told = "NEBULA_SHADER_BIG_BUBBLE kRtFramedCopy";  // a string is no code
    for (std::uint32_t i = 0; i < list.count; ++i) {
        const Item& item = list.items[i];
        const Mesh& mesh = meshes[item.mesh];
        if (item.glow) {
            chain = rt_glow_chain(mesh.vertices, mesh.count);
        }
        if (mesh.site_stride != 0u || mesh.positions == 0u) {
            tell_left(item, "no structure");
            continue;
        }
        if (item.shader == NEBULA_SHADER_BIG_BUBBLE || item.shader == NEBULA_SHADER_OCEAN_SPHERE_ENV ||
            item.shader == NEBULA_SHADER_WATER_CAMERA) {
            clear.push_back(i);
        }
    }
    const unsigned mode = get_render_config().ray_tracing_landing_shadow;
}
"""


def make_tree(root: pathlib.Path, materials: str = MATERIALS, shader: str = SHADER, glue: str = GLUE,
              extra_core: dict[str, str] | None = None) -> pathlib.Path:
    (root / gate.MATERIALS).parent.mkdir(parents=True, exist_ok=True)
    (root / gate.MATERIALS).write_text(materials, encoding="utf-8")
    (root / gate.SHADERS).mkdir(parents=True, exist_ok=True)
    (root / gate.SHADERS / "rt_clear.hlsl").write_text(shader, encoding="utf-8")
    (root / gate.CORE).mkdir(parents=True, exist_ok=True)
    (root / gate.CORE / "rt_glue.cpp").write_text(glue, encoding="utf-8")
    for name, text in (extra_core or {}).items():
        (root / gate.CORE / name).write_text(text, encoding="utf-8")
    return root


def source_report(tree: pathlib.Path) -> gate.Report:
    report = gate.Report()
    gate.run_source_checks(tree, set(), report)
    return report


def refused_by(report: gate.Report) -> set[str]:
    return {f.split(":", 1)[0] for f in report.faults}


def planted(what: str, expect: str, **tree_args) -> None:
    """A tree with one fault: refused by `expect` alone."""
    with tempfile.TemporaryDirectory() as d:
        report = source_report(make_tree(pathlib.Path(d), **tree_args))
    check(refused_by(report) == {expect}, f"{what}: refused by {sorted(refused_by(report))}, wanted {expect} alone")


def passes(what: str, **tree_args) -> None:
    with tempfile.TemporaryDirectory() as d:
        report = source_report(make_tree(pathlib.Path(d), **tree_args))
    check(not report.faults, f"{what}: refused {report.faults}")


def test_code_only() -> None:
    text = 'int a; // framed_shell\nconst char* s = "framed_mirror"; /* kRtDropSunCos\n */ int b = \'x\';\nint c = 1\'000;\n'
    code = gate.code_only(text)
    check(len(code) == len(text) and code.count("\n") == text.count("\n"), "comments and strings blanked keep offsets and lines")
    check("framed" not in code and "kRtDropSunCos" not in code, "comment and string text is no code")
    check("int a;" in code and "int b =" in code and "int c = 1" in code, "code stays")
    raw = 'auto r = R"x(framed_through)x"; int d;'
    check("framed" not in gate.code_only(raw) and "int d;" in gate.code_only(raw), "a raw string is no code")


def test_raster_rows() -> None:
    rows = gate.raster_rows(HEADER + "a\tM\t\t\t\t\t\t\t\t\t\tnote\t Raster \nb\tN\t\t\t\t\t\t\t\t\t\traster in a note\thidden\n")
    check(rows == [(2, "a", "M")], f"a traced cell of raster, any case and space, is a row; a note's word is not: {rows}")
    check(gate.raster_rows(HEADER + "short\trow\n") == [], "a row shorter than the header has an empty traced cell")
    try:
        gate.raster_rows("a\tb\n")
        check(False, "a table with no header is refused")
    except ValueError:
        pass


def test_clean_tree() -> None:
    with tempfile.TemporaryDirectory() as d:
        tree = make_tree(pathlib.Path(d))
        report = source_report(tree)
        check(not report.faults and len(report.passed) == 9, f"a clean tree passes every check: {report.faults} {len(report.passed)}")
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            code = gate.main(["--tree", str(tree)])
        check(code == 0 and "0 refused" in out.getvalue(), f"a clean tree exits 0: {code}")
        with contextlib.redirect_stdout(io.StringIO()):
            nothing = gate.main(["--tree", str(tree), "--no-source"])
        check(nothing == 2, f"nothing judged (no log, no source check) exits 2, never 0: {nothing}")
        (tree / gate.CORE / "rt_glue_tests.cpp").write_text("int x = kRtDropSunCos + frame_drop_kept;\n", encoding="utf-8")
        check(not source_report(tree).faults, "a test file is not the tracer's code")


def skip_first_glue() -> str:
    """GLUE with the code-drawn skip before the glow chain (the m10 fault)."""
    return GLUE.replace("""        if (item.glow) {
            chain = rt_glow_chain(mesh.vertices, mesh.count);
        }
        if (mesh.site_stride != 0u || mesh.positions == 0u) {
            tell_left(item, "no structure");
            continue;
        }
""", """        if (mesh.site_stride != 0u || mesh.positions == 0u) {
            tell_left(item, "no structure");
            continue;
        }
        if (item.glow) {
            chain = rt_glow_chain(mesh.vertices, mesh.count);
        }
""")


def test_planted_faults() -> None:
    planted("a traced raster row", "raster-rows",
            materials=MATERIALS + "crystalcagel\tHiLightMat*\t\t\t\t\t\t\t\t\t\tthe sheen\traster\n")
    planted("framed_through in a shader", "framed",
            shader=SHADER + "float f(float4 framed) { const bool framed_through = framed.a > 0.75f; return framed_through; }\n")
    planted("framed_shell in a shader", "framed", shader=SHADER.replace("// not framed_shell", "bool framed_shell = film;"))
    planted("framed_mirror in a shader", "framed", shader=SHADER + "static const bool framed_mirror = false;\n")
    planted("the frame's copy marker written by the glue", "framed",
            glue=GLUE.replace('const char* told', "words[20] = kRtFramedCopy;\n    const char* told"))
    planted("the drop shadow's sun cone back", "drop-shadow",
            glue=GLUE.replace("const unsigned mode", "constexpr float kRtDropSunCos = 0.75f;\n    const unsigned mode"))
    planted("frame_drop_kept back in a header", "drop-shadow", extra_core={"rt_walk.h": "struct S { bool frame_drop_kept = false; };\n"})
    skip_first = GLUE.replace("""        if (item.glow) {
            chain = rt_glow_chain(mesh.vertices, mesh.count);
        }
        if (mesh.site_stride != 0u || mesh.positions == 0u) {
            tell_left(item, "no structure");
            continue;
        }
""", """        if (mesh.site_stride != 0u || mesh.positions == 0u) {
            tell_left(item, "no structure");
            continue;
        }
        if (item.glow) {
            chain = rt_glow_chain(mesh.vertices, mesh.count);
        }
""")
    check(skip_first != GLUE, "the skip moved before the glow")
    planted("every code-drawn draw skipped before the glow chain (m10's rt_glue.cpp:3584 before 3979)", "rail-glow", glue=skip_first)
    planted("the skip as one statement, braces left out", "rail-glow",
            glue=skip_first.replace("""        if (mesh.site_stride != 0u || mesh.positions == 0u) {
            tell_left(item, "no structure");
            continue;
        }""", "        if ((mesh.positions == 0u) || (mesh.site_stride != 0)) continue;"))
    planted("a chain inside the skip but after its continue (never reached)", "rail-glow",
            glue=skip_first_glue().replace('            tell_left(item, "no structure");\n            continue;',
                                           '            tell_left(item, "no structure");\n            continue;\n'
                                           '            site = rt_glow_chain(mesh.vertices, mesh.count);'))
    planted("the glow chain never called (its definition alone)", "rail-glow",
            glue=GLUE.replace("chain = rt_glow_chain(mesh.vertices, mesh.count);", "chain = {};"))
    for symbol, name in (("NEBULA_SHADER_BIG_BUBBLE", "big-bubble"), ("NEBULA_SHADER_OCEAN_SPHERE_ENV", "ocean-sphere-env"),
                         ("NEBULA_SHADER_WATER_CAMERA", "water-camera")):
        planted(f"{symbol} no longer handled (named in a comment and a string only)", name,
                glue=GLUE.replace(f"item.shader == {symbol}", "false  /* " + symbol + " */"))
    planted("the landing shadow setting read nowhere", "landing-setting",
            glue=GLUE.replace("get_render_config().ray_tracing_landing_shadow", "1u  // ray_tracing_landing_shadow"))


def test_look_alikes_pass() -> None:
    passes("a skip narrower than every code-drawn draw (site_stride and more)",
           glue=GLUE.replace("mesh.site_stride != 0u || mesh.positions", "(mesh.site_stride != 0u && !item.glow) || mesh.positions")
           .replace("        if (item.glow) {\n            chain = rt_glow_chain(mesh.vertices, mesh.count);\n        }\n", "")
           .replace("tell_left(item, \"no structure\");\n            continue;\n        }",
                    "tell_left(item, \"no structure\");\n            continue;\n        }\n        chain = rt_glow_chain(mesh.vertices, mesh.count);"))
    passes("the code-drawn draws' chain made inside the skip before its continue (m11's rt_glue.cpp shape)",
           glue=skip_first_glue().replace('            tell_left(item, "no structure");\n            continue;',
                                          '            if (item.glow) {\n                site = rt_glow_chain(mesh.vertices, mesh.count);\n'
                                          '            }\n            tell_left(item, "no structure");\n            continue;'))
    passes("a skip that does not continue (a tell only)",
           glue=GLUE.replace("        if (item.glow) {\n            chain = rt_glow_chain(mesh.vertices, mesh.count);\n        }\n", "")
           .replace("tell_left(item, \"no structure\");\n            continue;\n        }",
                    "tell_left(item, \"no structure\");\n        }\n        chain = rt_glow_chain(mesh.vertices, mesh.count);"))
    passes("a skip in another loop, before the glow loop",
           glue=GLUE.replace("    for (std::uint32_t i = 0; i < list.count; ++i) {",
                             "    for (const Mesh& mesh : meshes) {\n        if (mesh.site_stride != 0u) continue;\n        count(mesh);\n    }\n"
                             "    for (std::uint32_t i = 0; i < list.count; ++i) {", 1))
    passes("a skip in a lambda before the loop",
           glue=GLUE.replace("    for (std::uint32_t i = 0; i < list.count; ++i) {",
                             "    const auto drawn = [&](const Mesh& mesh) {\n        for (int k = 0; k < 2; ++k) {\n"
                             "            if (mesh.site_stride != 0u) continue;\n        }\n    };\n"
                             "    for (std::uint32_t i = 0; i < list.count; ++i) {", 1))


GROUNDED = """[rt] caps d3d12: ray-queries=1 enabled=1 setting=1: ray tracing can run
[rt] frame 21: 0 instances (0 skinned posed, 9 wait for structures), scene none, 0 passes (0 refused), factor none; pixels named 0, not named 0, darkened by the sun 0, shaded on the record's colour alone 0; the player: 0 of 0 draws placed; 0 cutouts; 0 lamps traced; 0 drop shadows traced, under the landing cue 0; not finite 0
[rt] frame 321: 371 instances (87 skinned posed, 0 wait for structures), scene built, 36 passes (0 refused), factor applied; pixels named 1, not named 0, darkened by the sun 2, shaded on the record's colour alone 0; the player: 3 of 3 draws placed; 4 cutouts; 1 lamps traced; 5 drop shadows traced{cue}, under the landing cue 0; not finite 0
[rt] frame 621: 371 instances (87 skinned posed, 0 wait for structures), scene built, 36 passes (0 refused), factor applied; pixels named 1, not named 0, darkened by the sun 2, shaded on the record's colour alone 0; the player: 3 of 3 draws placed; 4 cutouts; 1 lamps traced; 5 drop shadows traced{cue}, under the landing cue {k}; not finite 0
"""

OFF = """[boot] start
[rt] the pak's stage table: 48 stage rows
[rt] the pak's effect table: 1209 effects give light
[rt] caps d3d12: ray-queries=1 acceleration-structures=1 enabled=1 setting=0: capable; the setting is off
[present-stats] fps=200 gpu-ms(avg)=4.0 x
[present-stats] fps=200 gpu-ms(avg)=4.0 x
[present-stats] fps=200 gpu-ms(avg)=4.0 x
[present-stats] fps=200 gpu-ms(avg)={a} x
[present-stats] fps=200 gpu-ms(avg)={b} x
[present-stats] fps=200 gpu-ms(avg)={c} x
"""


def log_report(text: str, kind: str, mode: str = "airborne", from_frame: int = 300) -> gate.Report:
    report = gate.Report()
    with tempfile.TemporaryDirectory() as d:
        path = pathlib.Path(d) / "run.log"
        path.write_text(text, encoding="utf-8")
        if kind == "grounded":
            gate.check_grounded(path, mode, from_frame, report)
        elif kind == "finite":
            gate.check_finite(path, report)
        elif kind == "paths":
            gate.check_paths(path, report)
        else:
            gate.check_off(path, report)
    return report


def test_grounded() -> None:
    cue = " (the player's as the landing cue)"
    r = log_report(GROUNDED.replace("{cue}", cue).replace("{k}", "0"), "grounded")
    check(not r.faults and not r.unproven and r.passed, f"airborne, grounded, the cue placed and 0 pixels: passes {r.faults} {r.unproven}")
    r = log_report(GROUNDED.replace("{cue}", cue).replace("{k}", "4964"), "grounded")
    check(len(r.faults) == 1 and "frame 621: 4964 pixels" in r.faults[0], f"airborne, a grounded frame darkened: refused {r.faults}")
    r = log_report(GROUNDED.replace("{cue}", "").replace("{k}", "0"), "grounded")
    check(not r.faults and r.unproven, "airborne with the cue placed in no frame: unproven, never a pass")
    r = log_report(GROUNDED.replace("{cue}", "").replace("{k}", "0"), "grounded", from_frame=5000)
    check(not r.faults and r.unproven, "no frame line in the window: unproven")
    r = log_report(GROUNDED.replace("{cue}", "").replace("{k}", "0"), "grounded", mode="off")
    check(not r.faults and not r.unproven, "off: no cue, 0 pixels: passes")
    r = log_report(GROUNDED.replace("{cue}", cue).replace("{k}", "0"), "grounded", mode="off")
    check(len(r.faults) == 1 and "placed at frame 321" in r.faults[0], f"off: the cue placed: refused {r.faults}")
    r = log_report(GROUNDED.replace("{cue}", cue).replace("{k}", "120"), "grounded", mode="classic")
    check(not r.faults and not r.unproven and r.passed, "classic, the control: pixels under the cue pass")
    r = log_report(GROUNDED.replace("{cue}", cue).replace("{k}", "0"), "grounded", mode="classic")
    check(not r.faults and r.unproven, "classic with no pixel under the cue: the counter unproven")
    check(gate.grounded_arg("a=b/run.log=classic") == (pathlib.Path("a=b/run.log"), "classic") and
          gate.grounded_arg("run.log") == (pathlib.Path("run.log"), "airborne"), "LOG=MODE, airborne by default")


def test_off() -> None:
    clean = OFF.format(a=4.0, b=4.0, c=4.0)
    r = log_report(clean, "off")
    check(not r.faults and not r.unproven and r.passed, f"an off run with the tables and caps alone passes {r.faults}")
    r = log_report(clean + "[rt] ray tracing started: d3d12 1920x1080\n[rt-memory] 400 MB\n", "off")
    check(len(r.faults) == 2, f"the tracer started with the setting off: refused {r.faults}")
    r = log_report(clean.replace("setting=0: capable; the setting is off", "setting=1: ray tracing can run"), "off")
    check(not r.faults and r.unproven, "a run with ray tracing on is no off run: unproven")
    r = log_report("[boot] start\n", "off")
    check(not r.faults and r.unproven, "no caps line: unproven")


def test_off_gpu() -> None:
    with tempfile.TemporaryDirectory() as d:
        def run(name: str, a: float, b: float, c: float, setting: str = "0") -> pathlib.Path:
            path = pathlib.Path(d) / name
            path.write_text(OFF.format(a=a, b=b, c=c).replace("setting=0", f"setting={setting}"), encoding="utf-8")
            return path

        old = [run("o1", 5.0, 5.0, 5.0), run("o2", 5.1, 5.1, 5.2)]
        r = gate.Report()
        gate.check_off_gpu([run("n1", 5.15, 5.2, 5.2), run("n2", 5.3, 5.2, 5.2)], old, r)
        check(not r.faults and r.passed, f"within the bar over the old runs' highest: passes {r.faults}")
        r = gate.Report()
        gate.check_off_gpu([run("n3", 5.4, 5.4, 5.4), run("n4", 5.5, 5.5, 5.6)], old, r)
        check(len(r.faults) == 1 and "0.300 ms over" in r.faults[0], f"0.3 ms over every old run: refused {r.faults}")
        r = gate.Report()
        gate.check_off_gpu([run("n5", 5.0, 5.0, 5.0, setting="1")], old, r)
        check(not r.faults and r.unproven, "a new run with ray tracing on: unproven")
        r = gate.Report()
        gate.check_off_gpu([run("n6", 5.0, 5.0, 5.0)], [], r)
        check(not r.faults and r.unproven, "no old runs: unproven")


def test_finite() -> None:
    clean = GROUNDED.replace("{cue}", "").replace("{k}", "0")
    r = log_report(clean, "finite")
    check(not r.faults and not r.unproven and r.passed, f"every frame line at not finite 0: passes {r.faults} {r.unproven}")
    r = log_report(clean.replace("under the landing cue 0; not finite 0\n[rt] frame 621", "under the landing cue 0; not finite 3\n[rt] frame 621"), "finite")
    check(len(r.faults) == 1 and "frame 321: 3 pixels" in r.faults[0], f"3 pixels not finite at frame 321: refused {r.faults}")
    r = log_report(clean.replace("not finite 0", "not finite 1"), "finite")
    check(len(r.faults) == 3, f"each frame line with a pixel not finite: refused {r.faults}")
    r = log_report(OFF.format(a=4.0, b=4.0, c=4.0), "finite")
    check(not r.faults and r.unproven, "no frame line: unproven")
    holed = clean.replace("not finite 0", "not finite 0; uncovered 0")
    r = log_report(holed, "finite")
    check(not r.faults and not r.unproven and r.passed and "0 uncovered" in r.passed[0], f"uncovered 0 on every line: passes {r.faults} {r.passed}")
    r = log_report(holed.replace("not finite 0; uncovered 0\n[rt] frame 621", "not finite 0; uncovered 20\n[rt] frame 621"), "finite")
    check(len(r.faults) == 1 and "frame 321: 20 clear-layer pixels uncovered" in r.faults[0], f"20 uncovered at frame 321: refused {r.faults}")


PATHS = """[rt] caps d3d12: ray-queries=1 enabled=1 setting=1: ray tracing can run
[rt] frame 30: paths a pixel: 0 pixels traced, the fewest 0, the median none; 0 at 1024 or more, 0 at the most kept (4096)
[rt] frame 60: paths a pixel: 1000000 pixels traced, the fewest 16, the median 1024 or more; {a} at 1024 or more, 0 at the most kept (4096); the view's move 1.2e-07 turned, 0.00098 units, the eye's farthest coordinate 9614
{snap}[rt] frame 90: paths a pixel: 1000000 pixels traced, the fewest {b}, the median the most kept; 1000000 at 1024 or more, 1000000 at the most kept (4096); the view's move 0 turned, 0 units, the eye's farthest coordinate 9614
"""


def test_paths() -> None:
    snap = "[snapshot] C:/runs/x/pictures/later.ppm \n"
    r = log_report(PATHS.format(a=999980, b=4096, snap=""), "paths")
    check(not r.faults and not r.unproven and "frame 90" in r.passed[0], f"the log's last line, every pixel at the most: passes {r.faults} {r.unproven}")
    r = log_report(PATHS.format(a=999980, b=4096, snap=snap), "paths")
    check(not r.faults and "frame 60" in r.passed[0] and "99.998 %" in r.passed[0],
          f"the last line before the picture is judged; 20 edge pixels started again pass: {r.passed}")
    r = log_report(PATHS.format(a=995000, b=4096, snap=snap), "paths")
    check(not r.faults and r.passed, f"99.5 % at 1024 or more: passes {r.faults}")
    r = log_report(PATHS.format(a=994999, b=4096, snap=snap), "paths")
    check(len(r.faults) == 1 and "99.4999" not in r.faults[0] and "under 99.5 %" in r.faults[0], f"one pixel under 99.5 %: refused {r.faults}")
    r = log_report(PATHS.format(a=0, b=4096, snap=snap), "paths")
    check(len(r.faults) == 1, f"every pixel started again (the m10 hold at 16 paths): refused {r.faults}")
    r = log_report(PATHS.format(a=999980, b=4096, snap="").split("[rt] frame 60")[0], "paths")
    check(not r.faults and r.unproven, "no pixel traced: unproven")
    r = log_report(GROUNDED.replace("{cue}", "").replace("{k}", "0"), "paths")
    check(not r.faults and r.unproven, "not an rt-paths run: unproven")


def main() -> int:
    for test in (test_code_only, test_raster_rows, test_clean_tree, test_planted_faults, test_look_alikes_pass, test_grounded,
                 test_off, test_off_gpu, test_finite, test_paths):
        test()
    if FAILED:
        print(f"rt_aaa_invariants_test: {len(FAILED)} failed")
        return 1
    print("rt_aaa_invariants_test: all passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
