# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""check_vertex_stages.py's own checks, run by ctest (galaxy_vertex_stages_check_tests): the tree passes, and the faults of 2.0.0
put back into its own files are refused, as are the forms such a fault could take elsewhere."""
import pathlib
import sys
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import check_vertex_stages as checker  # noqa: E402

ROOT = pathlib.Path(__file__).resolve().parents[1]
BLUR = "native/petari/src/Game/Screen/FullScreenBlur.cpp"
PLACE = "native/petari/src/Game/Test/Place.cpp"
# tex_const_alpha.hlsl as 2.0.0 had it: the alpha by way of its own vertex stage.
OLD_CONST_ALPHA = """struct MaterialConstants {
    float4 color;  // a: the alpha (0-1)
};
#define NATIVE_COORDS 1
#include "native_material.hlsli"
void material_vertex(NativeVertex v, inout NativeVaryings o) {
    o.color = float4(1.0, 1.0, 1.0, material.color.a);
    o.uv[0] = float4(v.uv[0], 1.0, 0.0);
}
float4 material_color(NativeVaryings i) {
    return float4(TEX(0).Sample(SAMP(0), i.uv[0].xy).rgb, i.color.a);
}
"""
LIBRARY = [f"native/petari/src/{name}" for name in checker.Game.LIBRARY]


def read(name):
    return (ROOT / name).read_text(encoding="utf-8")


def changed(name, before, after):
    text = read(name)
    if text.count(before) != 1:
        raise AssertionError(f"{name} no longer has {before!r} once: this test plants its fault there")
    return text.replace(before, after)


def shader(text, name="planted.hlsl"):
    return checker.Shader(ROOT / checker.MATERIALS, name[:-5], {name: text})


def written(vertex, colour):
    return ("struct MaterialConstants { float4 color; float4 params; };\n#define NATIVE_COORDS 2\n#include \"native_material.hlsli\"\n"
            f"void material_vertex(NativeVertex v, inout NativeVaryings o) {{ {vertex} }}\nfloat4 material_color(NativeVaryings i) {{ {colour} }}\n")


class VertexStages(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.faults, cls.shaders, cls.places = checker.check(ROOT)

    def place(self, body, before=""):
        """The faults of one source that draws, beside the two that hold the draws themselves."""
        texts = {name: read(name) for name in LIBRARY}
        texts.update({"*": None, PLACE: before + "\nvoid Place::draw() const {\n" + body + "\n}\n"})
        return [f for f in checker.check(ROOT, game_texts=texts)[0] if PLACE in f]

    def test_the_tree_passes(self):
        self.assertEqual(self.faults, [])

    def test_every_shape_of_the_game_is_read(self):
        drawn = {(shader, pathlib.PurePosixPath(file).name) for shader, file, _, _ in self.places}
        for shader_name, file in (("tex_const_alpha", "FullScreenBlur.cpp"), ("dd_texture", "FullScreenBlur.cpp"), ("flat_color", "MarioShadow.cpp"),
                                  ("tex_modulate", "LumaDraw.cpp"), ("tex_alpha_lerp", "MarioFoo.cpp"), ("tex_vertex_alpha", "MarioActorSpecialDraw.cpp"),
                                  ("dd_texture_color", "FootPrint.cpp"), ("vertex_color", "WarpCube.cpp")):
            self.assertIn((shader_name, file), drawn)

    def test_the_shader_of_2_0_0_is_refused(self):
        faults, _, _ = checker.check(ROOT, shader_texts={"tex_const_alpha.hlsl": OLD_CONST_ALPHA})
        self.assertEqual(len(faults), 2)
        for fault in faults:
            self.assertIn("FullScreenBlur.cpp", fault)
            self.assertIn("color.a (its own vertex stage puts material.color.a there)", fault)

    def test_the_second_layer_of_2_0_0_is_refused(self):
        text = changed(BLUR, "        rSite.setMaterial(rMaterial);  // the site draws with the constants and textures it took, not with the material's own\n", "")
        faults, _, _ = checker.check(ROOT, game_texts={BLUR: text})
        self.assertTrue(any("FullScreenBlur.cpp" in f and "layer was changed after the site took it" in f for f in faults), faults)

    def test_what_a_colour_stage_needs(self):
        plain = "o.color = v.color0; o.uv[0] = float4(v.uv[0], 1.0, 0.0); o.uv[1] = float4(v.uv[1], 1.0, 0.0);"
        for vertex, colour, needed in ((plain, "return i.color * material.params.x;", []),
                                       (plain, "return float4(i.uv[0].xyz, i.color.a);", []),
                                       (plain, "return i.uv[1];", ["uv[1].x", "uv[1].y", "uv[1].z"]),
                                       (plain, "return i.color1;", []),  # nothing writes it, with either vertex stage
                                       ("o.color = material.color;", "return i.color;", ["color.a", "color.b", "color.g", "color.r"]),
                                       ("o.color = material.color;", "return float4(i.color.rgb, 1.0);", ["color.b", "color.g", "color.r"]),
                                       ("o.color = float4(v.color0.rgb, material.params.x);", "return i.color;", ["color.a"]),
                                       (plain + " o.uv[0].x += material.params.x;", "return i.uv[0];", ["uv[0].x"]),
                                       (plain, "return float4(i.fog_eye, 1.0);", [])):
            self.assertEqual(sorted(shader(written(vertex, colour)).needs()), needed, (vertex, colour))

    def test_a_helper_of_the_colour_stage_is_read(self):
        text = written("o.color = material.color;", "return shown(i);").replace("float4 material_color", "float4 shown(NativeVaryings i) { return i.color; }\nfloat4 material_color")
        self.assertEqual(sorted(shader(text).needs()), ["color.a", "color.b", "color.g", "color.r"])

    def test_each_way_to_draw_a_wrong_shader_is_refused(self):
        make = "SiteMaterial material;\nTDDraw::setupNative(&material, 1, 1, 2);\n"
        site = "TypedDraw site = TDDraw::site(material, 2);\n"
        draw = "TDDraw::drawTexture(site, a, pTexture, b);"
        self.assertEqual(self.place(make + site + draw), [])
        for body in (make + "material.setShader(NEBULA_SHADER_FLAT_COLOR);\n" + site + draw,
                     make + "if (mOn) {\nmaterial.setShader(NEBULA_SHADER_FLAT_COLOR);\n}\n" + site + draw,
                     make + "material.setShader(mOn ? NEBULA_SHADER_DD_TEXTURE : NEBULA_SHADER_SCREEN_BLUR);\n" + site + draw,
                     "SiteMaterial material;\nmaterial.init(NEBULA_SHADER_FLAT_COLOR, SiteMaterial::BLEND_ALPHA, 7, false, 0);\n"
                     "TypedDraw site = TypedDraw::eyeSpace(material, cIdentityMtx);\nsite.drawShape(shape, 6);",
                     "SiteMaterial material;\nmaterial.init(NEBULA_SHADER_FLAT_COLOR, SiteMaterial::BLEND_ALPHA, 7, false, 0);\n"
                     "material.mState.color_write = 0;\nTypedDraw site(material, nullptr);\nsite.drawShapes(pShapes, 3, 6);",
                     "SiteMaterial material;\nmaterial.init(NEBULA_SHADER_TEX_MODULATE, SiteMaterial::BLEND_ALPHA, 7, false, 0);\n"
                     "TypedDraw site(material, nullptr);\nsite.drawShape(shape, 6);"):
            faults = self.place(body)
            self.assertTrue(faults and all("is drawn as a shape" in f for f in faults), (body, faults))
        # The mark of a stencil: neither colour nor alpha.
        self.assertEqual(self.place("SiteMaterial material;\nmaterial.init(NEBULA_SHADER_FLAT_COLOR, SiteMaterial::BLEND_OPAQUE, 7, false, 0);\n"
                                    "material.mState.color_write = 0;\nmaterial.mState.alpha_write = 0;\nTypedDraw site(material, nullptr);\nsite.drawShape(shape, 6);"), [])

    def test_a_function_that_sets_or_draws_is_followed(self):
        helpers = ("void fill(SiteMaterial* pMaterial) {\npMaterial->init(NEBULA_SHADER_FLAT_COLOR, SiteMaterial::BLEND_ALPHA, 7, false, 0);\n}\n"
                   "void show(TypedDraw& rSite) {\nrSite.drawShape(shape, 6);\n}\n")
        faults = self.place("SiteMaterial material;\nfill(&material);\nTypedDraw site(material, nullptr);\nshow(site);", helpers)
        self.assertEqual(len(faults), 1)
        self.assertIn("flat_color.hlsl is drawn as a shape", faults[0])

    def test_a_shape_with_a_shader_nobody_can_tell_is_refused(self):
        faults = self.place("TypedDraw site(*mMaterial, nullptr);\nsite.drawShape(shape, 6);")
        self.assertEqual(len(faults), 1)
        self.assertIn("cannot tell with which shader", faults[0])

    def test_a_material_changed_after_the_site_took_it(self):
        make = "SiteMaterial material;\nTDDraw::setupNative(&material, 1, 1, 2);\nTypedDraw site = TDDraw::site(material, 2);\n"
        draw = "TDDraw::drawTexture(site, a, pTexture, b);\n"
        for change in ("material.setTexture(0, pOther);\n", "material.setColor(0, 0, 0, 0, alpha);\n", "material.constants[4] = 1.0f;\n", "material.mState.cull = 0;\n",
                       "material.setBlend(1, 2);\n"):
            self.assertTrue(any("changed after the site took it" in f for f in self.place(make + draw + change + draw)), change)
            self.assertEqual(self.place(make + draw + change + "site.setMaterial(material);\n" + draw), [], change)
            # Written through the site's vertices, and at the next turn of a loop.
            self.assertTrue(self.place(make + change + "VertexP* const v = site.vertices<VertexP>(NEBULA_PRIMITIVE_TRIANGLES, 3);\n"), change)
            self.assertTrue(self.place(make + "for (s32 i = 0; i < 3; i++) {\n" + draw + change + "}\n"), change)
        # Read, not changed.
        self.assertEqual(self.place(make + "const f32 was = material.constants[4];\nif (material.mState.cull == 0) {\nreturn;\n}\n" + draw), [])

    def test_the_other_vertex_stages_write_what_is_read(self):
        name = "runtime/src/render/materials/glyph_instances.hlsl"
        text = read(name)
        without = "\n".join(line for line in text.splitlines() if "o.uv[1] =" not in line)
        self.assertLess(without.count("o.uv[1]"), text.count("o.uv[1]"))
        faults, _, _ = checker.check(ROOT, shader_texts={"glyph_instances.hlsl": without})
        self.assertTrue(any("glyph_instances.hlsl does not write" in f for f in faults), faults)

    def test_a_particle_with_fog_is_refused(self):
        name = "native/petari/src/Game/Particle/ParticleResource.cpp"
        text = changed(name, "material.constants[84] = ", "material.constants[79] = 2.0f;\n        material.constants[84] = ")
        faults, _, _ = checker.check(ROOT, game_texts={name: text})
        self.assertTrue(any("particle_shapes.hlsl does not write fog_eye.x" in f for f in faults), faults)


if __name__ == "__main__":
    unittest.main()
