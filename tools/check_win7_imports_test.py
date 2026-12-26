"""check_win7_imports.py's own checks, run by ctest (galaxy_win7_imports_tests): images built here, in memory and on
disk, with the imports each case names. A program Windows 7 SP1 x64 loads passes; each planted import it lacks (a
Windows 10 function, a Windows 8.1 DLL, the WaitOnAddress API set, delay-loaded or not) is refused; the guarded
delay-loads and the Visual C++ runtime pass with their notes; a file that is not a PE32+ image ends with code 2."""
import contextlib
import io
import os
import pathlib
import struct
import sys
import tempfile
import unittest

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import check_win7_imports as checker  # noqa: E402

SECTION_RVA = 0x1000
SECTION_FILE = 0x200


def image(imports=(), delayed=()):
    """A PE32+ image whose import table holds `imports` and whose delay-load table holds `delayed`: [(dll, [names])]."""
    body = bytearray()

    def put(data, align=8):
        while len(body) % align:
            body.append(0)
        at = len(body)
        body.extend(data)
        return SECTION_RVA + at

    def name_rva(text):
        return put(text.encode("ascii") + b"\0", 2)

    def thunks(functions):
        values = []
        for function in functions:
            if function.startswith("#"):
                values.append((1 << 63) | int(function[1:]))
            else:
                values.append(put(struct.pack("<H", 0) + function.encode("ascii") + b"\0", 2))
        return put(b"".join(struct.pack("<Q", v) for v in values) + struct.pack("<Q", 0))

    descriptors = []
    for dll, functions in imports:
        lookup = thunks(functions)
        address = thunks(functions)
        descriptors.append(struct.pack("<IIIII", lookup, 0, 0, name_rva(dll), address))
    import_rva = put(b"".join(descriptors) + bytes(20), 4) if imports else 0
    delay_descriptors = []
    for dll, functions in delayed:
        names = thunks(functions)
        address = thunks(functions)
        delay_descriptors.append(struct.pack("<IIIIIIII", 1, name_rva(dll), 0, address, names, 0, 0, 0))
    delay_rva = put(b"".join(delay_descriptors) + bytes(32), 4) if delayed else 0
    while len(body) % 0x200:
        body.append(0)

    pe = 0x80
    optional_size = 240
    headers = bytearray(SECTION_FILE)
    headers[0:2] = b"MZ"
    struct.pack_into("<I", headers, 0x3C, pe)
    headers[pe:pe + 4] = b"PE\0\0"
    struct.pack_into("<HHIIIHH", headers, pe + 4, 0x8664, 1, 0, 0, 0, optional_size, 0x22)
    optional = pe + 24
    struct.pack_into("<H", headers, optional, 0x20B)
    struct.pack_into("<I", headers, optional + 108, 16)
    struct.pack_into("<II", headers, optional + 112 + 8 * 1, import_rva, len(imports) * 20 + 20 if imports else 0)
    struct.pack_into("<II", headers, optional + 112 + 8 * 13, delay_rva, len(delayed) * 32 + 32 if delayed else 0)
    section = optional + optional_size
    headers[section:section + 8] = b".rdata\0\0"
    struct.pack_into("<IIII", headers, section + 8, len(body), SECTION_RVA, len(body), SECTION_FILE)
    return bytes(headers) + bytes(body)


CLEAN = [
    ("KERNEL32.dll", ["CreateFileW", "GetProcAddress", "GetSystemTimeAsFileTime"]),
    ("USER32.dll", ["CreateWindowExW", "SetProcessDPIAware"]),
    ("d3d11.dll", ["D3D11CreateDevice"]),
    ("dxgi.dll", ["CreateDXGIFactory1"]),
]


def run(data, *extra):
    with tempfile.TemporaryDirectory() as folder:
        path = os.path.join(folder, "program.exe")
        with open(path, "wb") as f:
            f.write(data)
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            code = checker.main([path, *extra])
        return code, out.getvalue()


class Win7Imports(unittest.TestCase):
    def test_reads_the_tables_back(self):
        imports = checker.read_imports(image(CLEAN, [("MFPlat.dll", ["MFStartup", "#7"])]))
        self.assertEqual(imports[0], ("KERNEL32.dll", ["CreateFileW", "GetProcAddress", "GetSystemTimeAsFileTime"], False))
        self.assertEqual(imports[-1], ("MFPlat.dll", ["MFStartup", "#7"], True))

    def test_a_windows7_program_passes(self):
        code, out = run(image(CLEAN))
        self.assertEqual(code, 0, out)
        self.assertIn("loads on Windows 7 SP1 x64", out)

    def test_planted_windows10_function_fails(self):
        for dll, function in (("USER32.dll", "GetDpiForWindow"), ("KERNEL32.dll", "SetThreadDescription"),
                              ("KERNEL32.dll", "GetSystemTimePreciseAsFileTime"), ("KERNEL32.dll", "CreateFile2"),
                              ("dxgi.dll", "CreateDXGIFactory2")):
            with self.subTest(function=function):
                code, out = run(image(CLEAN + [(dll, [function])]))
                self.assertEqual(code, 1, out)
                self.assertIn(f"{dll}!{function}", out)

    def test_planted_later_dll_fails(self):
        for dll, function in (("shcore.dll", "GetDpiForMonitor"), ("api-ms-win-core-synch-l1-2-0.dll", "WaitOnAddress"),
                              ("bcryptprimitives.dll", "ProcessPrng"), ("d3d12.dll", "D3D12CreateDevice"),
                              ("api-ms-win-core-winrt-l1-1-0.dll", "RoGetActivationFactory")):
            with self.subTest(dll=dll):
                code, out = run(image(CLEAN + [(dll, [function])]))
                self.assertEqual(code, 1, out)
                self.assertIn(f"{dll}: not a DLL", out)

    def test_a_load_time_import_the_n_editions_lack_fails(self):
        # 2.0.0's three programs: MF.dll at load time, its two companions delay-loaded.
        for dll in ("MF.dll", "MFPlat.DLL", "MFReadWrite.dll"):
            with self.subTest(dll=dll):
                code, out = run(image(CLEAN + [(dll, ["MFEnumDeviceSources"])]))
                self.assertEqual(code, 1, out)
                self.assertIn(f"{dll}: Windows N and KN do not have it", out)
                code, out = run(image(CLEAN, [(dll, ["MFEnumDeviceSources"])]))
                self.assertEqual(code, 0, out)

    def test_an_unguarded_delay_load_still_fails(self):
        code, out = run(image(CLEAN, [("USER32.dll", ["GetDpiForSystem"])]))
        self.assertEqual(code, 1, out)
        self.assertIn("delay-loaded USER32.dll!GetDpiForSystem", out)
        code, out = run(image(CLEAN, [("shcore.dll", ["GetDpiForMonitor"])]))
        self.assertEqual(code, 1, out)

    def test_guarded_delay_loads_pass_with_a_note(self):
        delayed = [("d3d12.dll", ["D3D12CreateDevice"]), ("dxgi.dll", ["CreateDXGIFactory2"]),
                   ("api-ms-win-core-synch-l1-2-0.dll", ["WaitOnAddress"]), ("bcryptprimitives.dll", ["ProcessPrng"])]
        code, out = run(image(CLEAN, delayed))
        self.assertEqual(code, 0, out)
        self.assertEqual(out.count("guarded: delay-loaded"), 4, out)

    def test_the_runtime_is_a_prerequisite(self):
        runtime = [("VCRUNTIME140.dll", ["memcpy"]), ("MSVCP140.dll", ["?_Xlength_error@std@@YAXPEBD@Z"]),
                   ("api-ms-win-crt-runtime-l1-1-0.dll", ["_initterm"])]
        code, out = run(image(CLEAN + runtime))
        self.assertEqual(code, 0, out)
        self.assertIn("needs the Visual C++ 2015-2022 runtime (3 of its DLLs)", out)

    def test_own_and_beside_dlls(self):
        code, out = run(image(CLEAN + [("smg_game.dll", ["nebula_game_entry"])]))
        self.assertEqual(code, 0, out)
        code, out = run(image(CLEAN + [("extra.dll", ["f"])]))
        self.assertEqual(code, 1, out)
        code, out = run(image(CLEAN + [("extra.dll", ["f"])]), "--beside", "extra.dll")
        self.assertEqual(code, 0, out)

    def test_not_an_image(self):
        code, out = run(b"not a program at all" * 8)
        self.assertEqual(code, 2, out)
        code, out = run(image(CLEAN)[:0x40] + bytes(0x40))
        self.assertEqual(code, 2, out)


if __name__ == "__main__":
    unittest.main()
