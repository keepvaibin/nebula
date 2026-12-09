"""check_apple_gpu_features.py's own checks, run by ctest (galaxy_apple_gpu_features_tests_py): the tree as it is
passes, and each planted fault an Intel Mac would take is refused (memoryless storage with no device answer above
it, a tile shader, MetalFX in another file, a MetalFX maker that skips its answer, caps_of taking MetalFX or an Apple
family past apple_gpu_features, a CPU-written texture shared on every GPU)."""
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
import check_apple_gpu_features as checker  # noqa: E402

CONTEXT = "runtime/src/render/mtl/mtl_context.mm"
METALFX = "runtime/src/render/mtl/metalfx_mtl.mm"
RENDERER = "runtime/src/render/mtl/renderer_mtl_draw.mm"


class Tree:
    """A copy of the files the checker reads, to plant faults in."""

    def __enter__(self):
        self.folder = tempfile.TemporaryDirectory()
        self.root = pathlib.Path(self.folder.name)
        for folder in checker.FOLDERS:
            if (ROOT / folder).is_dir():
                shutil.copytree(ROOT / folder, self.root / folder)
        return self

    def __exit__(self, *rest):
        self.folder.cleanup()

    def replace(self, name, old, new):
        path = self.root / name
        text = path.read_text(encoding="utf-8")
        self.assert_once(text, old, name)
        path.write_text(text.replace(old, new), encoding="utf-8")

    def append(self, name, text):
        path = self.root / name
        path.write_text(path.read_text(encoding="utf-8") + text, encoding="utf-8")

    @staticmethod
    def assert_once(text, old, name):
        if text.count(old) != 1:
            raise AssertionError(f"{name}: {old!r} found {text.count(old)} times (the plant must take effect)")

    def check(self):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            code = checker.main(["--root", str(self.root)])
        return code, out.getvalue()


class AppleGpuFeatures(unittest.TestCase):
    def test_the_tree_passes(self):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            code = checker.main(["--root", str(ROOT)])
        self.assertEqual(code, 0, out.getvalue())

    def test_unguarded_memoryless_target_fails(self):
        with Tree() as tree:
            tree.append(RENDERER, "\nstatic void plant(MTLTextureDescriptor* d) {\n    d.storageMode = MTLStorageModeMemoryless;\n}\n")
            code, out = tree.check()
            self.assertEqual(code, 1, out)
            self.assertIn("MTLStorageModeMemoryless", out)

    def test_guarded_memoryless_target_passes(self):
        with Tree() as tree:
            tree.append(RENDERER, "\nstatic void plant(MTLTextureDescriptor* d) {\n    if (mtl::Context::get().caps().memoryless) {\n"
                                  "        d.storageMode = MTLStorageModeMemoryless;\n    }\n}\n")
            code, out = tree.check()
            self.assertEqual(code, 0, out)

    def test_a_guard_only_in_a_comment_fails(self):
        with Tree() as tree:
            tree.append(RENDERER, "\n// memoryless on an apple_gpu\nstatic void plant(MTLTextureDescriptor* d) {\n"
                                  "    d.storageMode = MTLStorageModeMemoryless;\n}\n")
            code, out = tree.check()
            self.assertEqual(code, 1, out)

    def test_tile_shader_fails(self):
        with Tree() as tree:
            tree.append(RENDERER, "\nstatic void plant(id<MTLRenderCommandEncoder> e) {\n    [e dispatchThreadsPerTile:MTLSizeMake(16, 16, 1)];\n}\n")
            code, out = tree.check()
            self.assertEqual(code, 1, out)
            self.assertIn("dispatchThreadsPerTile", out)
        with Tree() as tree:
            tree.append("runtime/src/render/mtl/utility_msl.cpp", "\n/* MSL */ static const char* plant = \"struct P { float4 c [[raster_order_group(0)]]; };\";\n")
            code, out = tree.check()
            self.assertEqual(code, 1, out)

    def test_metalfx_in_another_file_fails(self):
        with Tree() as tree:
            tree.append(RENDERER, "\nstatic id<MTLFXSpatialScaler> plant = nil;\n")
            code, out = tree.check()
            self.assertEqual(code, 1, out)
            self.assertIn("MetalFX outside", out)

    def test_metalfx_maker_without_its_answer_fails(self):
        with Tree() as tree:
            tree.replace(METALFX, "if (!NEBULA_METALFX || !Context::get().caps().metalfx_temporal) {", "if (!NEBULA_METALFX) {")
            code, out = tree.check()
            self.assertEqual(code, 1, out)
            self.assertIn("caps().metalfx_temporal", out)

    def test_caps_past_the_policy_fail(self):
        # caps_of's answers (its MetalFX lines end before binary_archives).
        caps_of = "caps.metalfx_interpolation = features.metalfx_interpolation;\n    caps.binary_archives"
        with Tree() as tree:
            tree.replace(CONTEXT, "caps.metalfx_temporal = features.metalfx_temporal;\n" + "    " + caps_of,
                         'caps.metalfx_temporal = metalfx_supports("MTLFXTemporalScalerDescriptor", device);\n'
                         "    " + caps_of)
            code, out = tree.check()
            self.assertEqual(code, 1, out)
            self.assertIn("caps.metalfx_temporal", out)
        with Tree() as tree:
            tree.replace(CONTEXT, "caps.memoryless = features.memoryless;\n    caps.metalfx_spatial = features.metalfx_spatial;\n"
                         "    caps.metalfx_temporal = features.metalfx_temporal;\n    " + caps_of,
                         "caps.memoryless = true;\n    caps.metalfx_spatial = features.metalfx_spatial;\n"
                         "    caps.metalfx_temporal = features.metalfx_temporal;\n    " + caps_of)
            code, out = tree.check()
            self.assertEqual(code, 1, out)
        # answer_as_intel's (NEBULA_METAL_AS_INTEL): the test switch takes the same policy's answers.
        with Tree() as tree:
            tree.replace(CONTEXT, "caps.metalfx_interpolation = features.metalfx_interpolation;\n    caps.max_texture_size = 16384u;",
                         "caps.metalfx_interpolation = true;\n    caps.max_texture_size = 16384u;")
            code, out = tree.check()
            self.assertEqual(code, 1, out)
            self.assertIn("caps.metalfx_interpolation", out)

    def test_apple_family_outside_caps_of_fails(self):
        with Tree() as tree:
            tree.append(RENDERER, "\nstatic bool plant(id<MTLDevice> d) { return [d supportsFamily:MTLGPUFamilyApple7]; }\n")
            code, out = tree.check()
            self.assertEqual(code, 1, out)
            self.assertIn("Apple family", out)

    def test_shared_textures_everywhere_fail(self):
        with Tree() as tree:
            tree.replace(CONTEXT, "mode = caps_.apple_gpu ? MTLStorageModeShared : MTLStorageModeManaged;",
                         "mode = MTLStorageModeShared;\n            (void)0;")
            code, out = tree.check()
            self.assertEqual(code, 1, out)
            self.assertIn("managed on an Intel Mac", out)


if __name__ == "__main__":
    unittest.main()
