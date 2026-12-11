"""check_rt_character_light.py's own checks, run by ctest (galaxy_rt_character_light_check_tests): the tree as it is
passes, and each planted fault is refused (the camera key back as a floor in rt_apply, the lit colour multiplied for a
character, a character's own light set in rt_item_light, the camera rig's fill back (rt_fill_light), a character boost
in the hit shading, the key read from the set table, the fill back at 64 bytes, the set's lights read outside rt_set_light_alpha or as a
colour, an emission decoded twice, a character's emission at its light's strength, the lamps through a hit's sky
share)."""
import contextlib
import io
import pathlib
import shutil
import sys
import tempfile
import unittest

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parent
sys.path.insert(0, str(HERE))
import check_rt_character_light as checker  # noqa: E402

APPLY = "runtime/shaders/rt/rt_apply.hlsl"
COMMON = "runtime/shaders/rt/rt_common.hlsli"
AMBIENT = "runtime/shaders/rt/rt_ambient.hlsli"
SHADE = "runtime/shaders/rt/rt_shade.hlsli"
LIT = "    const float3 lit = colour * (light * cue + lamps);"


class Tree:
    """A copy of the shaders, to plant faults in."""

    def __enter__(self):
        self.folder = tempfile.TemporaryDirectory()
        self.root = pathlib.Path(self.folder.name)
        shutil.copytree(ROOT / checker.SHADERS, self.root / checker.SHADERS)
        return self

    def __exit__(self, *rest):
        self.folder.cleanup()

    def replace(self, name, old, new):
        path = self.root / name
        text = path.read_text(encoding="utf-8")
        if text.count(old) != 1:
            raise AssertionError(f"{name}: {old!r} found {text.count(old)} times (the plant must take effect)")
        path.write_text(text.replace(old, new), encoding="utf-8")

    def append(self, name, text):
        path = self.root / name
        path.write_text(path.read_text(encoding="utf-8") + "\n" + text + "\n", encoding="utf-8")

    def check(self):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            code = checker.main(["--root", str(self.root)])
        return code, out.getvalue()


class CharacterLight(unittest.TestCase):
    def refused(self, plant, words):
        with Tree() as tree:
            plant(tree)
            code, out = tree.check()
        self.assertEqual(code, 1, out)
        self.assertIn(words, out)

    def test_the_tree_passes(self):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            code = checker.main(["--root", str(ROOT)])
        self.assertEqual(code, 0, out.getvalue())

    def test_the_camera_key_as_a_floor(self):
        self.refused(lambda t: t.replace(APPLY, LIT,
                                         "    if ((g_items.Load(g_at.x + (own_item - 1u) * kItemBytes + 4u) & kItemSetCharacter) != 0u) {\n"
                                         "        light = max(light, rt_eye_key(g_at.x, smooth_, place_at(pixel.xy), own) * 0.2f);\n"
                                         "    }\n" + LIT),
                     "rt_eye_key")

    def test_a_character_boost_by_its_flag(self):
        self.refused(lambda t: t.replace(APPLY, LIT,
                                         LIT.replace("const float3", "float3") + "\n"
                                         "    if ((g_items.Load(g_at.x + (own_item - 1u) * kItemBytes + 4u) & kItemSetCharacter) != 0u) {\n"
                                         "        lit = min(lit * 4.59f, 1.0f);\n"
                                         "    }"),
                     "a character shaded apart from the ground")

    def test_an_emission_decoded_twice(self):
        self.refused(lambda t: t.replace(SHADE, "        return h.emission;  // linear already (rt_hit_read)",
                                         "        return rt_lin(h.emission);"), "decoded twice")

    def test_a_character_glowing_at_its_lights_strength(self):
        self.refused(lambda t: t.replace(SHADE, "* (h.being ? 1.0f : strength)", "* strength"), "no being clause")

    def test_the_lamps_through_a_hits_sky_share(self):
        self.refused(lambda t: t.replace(SHADE, "    float3 sky_o = rt_item_sky(own, o, rt_sky_mean(), rt_hit_open(o));  // the sky and bounce",
                                         "    float3 sky_o = rt_item_sky(own, d, rt_sky_mean(), 1.0f);"), "sky share")

    def test_the_rig_multiply_by_its_old_name(self):
        self.refused(lambda t: t.replace(APPLY, LIT, LIT + "\n    const float over = rt_base_over(base.a);"), "rt_base_over")

    def test_a_character_boost_in_the_hit_shading(self):
        def plant(t):
            path = t.root / SHADE
            path.write_text(path.read_text(encoding="utf-8") +
                            "\nfloat3 rt_boost(uint at, float3 c) { return (g_items.Load(at + 4u) & kItemSetCharacter) != 0u ? c * 2.0f : c; }\n",
                            encoding="utf-8")
        self.refused(plant, "rt_shade.hlsli")

    def test_its_own_light_set(self):
        self.refused(lambda t: t.replace(AMBIENT,
                                         "    const uint word = (g_items.Load(at + 4u) & kItemSetCharacter) != 0u && (stored >> 31u) != 0u ? 0u : stored;",
                                         "    const uint word = stored;"),
                     "rt_item_light has no character clause")

    def test_the_rig_fill_back(self):
        self.refused(lambda t: t.append(COMMON, "float3 rt_fill_light(uint at, float3 n) { return float3(0.1f, 0.1f, 0.1f); }"),
                     "rt_fill_light")

    def test_the_key_read_from_the_set_table(self):
        self.refused(lambda t: t.append(COMMON, "float4 rt_key_of(uint set) { return asfloat(g_sets.Load4((set - 1u) * kSetBytes + 48u)); }"),
                     "past its fill")

    def test_the_fill_back_at_64_bytes(self):
        self.refused(lambda t: t.replace(COMMON, "kSetFillBytes = 32u,", "kSetFillBytes = 64u,"), "kSetFillBytes 64")

    def test_the_lights_read_as_light(self):
        self.refused(lambda t: t.append(COMMON, "float4 rt_light_of(uint set) { return asfloat(g_sets.Load4((set - 1u) * kSetBytes + kSetFillBytes + 16u)); }"),
                     "outside rt_set_light_alpha")

    def test_the_lights_colour(self):
        self.refused(lambda t: t.replace(COMMON, "    return attn * facing * lcol.a;", "    return attn * facing * lcol.r;"),
                     "lcol.r")

    def test_the_ray_skip_of_its_own_body_stays_allowed(self):
        with Tree() as tree:
            code, out = tree.check()
        self.assertEqual(code, 0, out)


if __name__ == "__main__":
    unittest.main()
