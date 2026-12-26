"""check_win7_imports.py PROGRAM [PROGRAM...] [--beside NAME.dll ...] [--list]

Whether Windows programs (PE32+ .exe and .dll) load on Windows 7 SP1 x64 as it ships, without VxKex or another
compatibility layer: every DLL a program imports at load time must be one Windows 7 SP1 x64 has in its system folder
(WINDOWS7_DLLS) or one that ships beside the program (--beside, and the game's own modules), and no function it
imports may be one Windows 7 lacks (LATER_FUNCTIONS: Windows 8, 8.1, 10 and 11 additions, and those Windows 7 has only
after an optional update). A program reaches those through GetProcAddress, where it can do without them. Nor may it import
at load time a DLL that only the N and KN editions of any Windows lack (FEATURE_PACK_DLLS).

Delay-loaded imports are checked by the same rules: a delay-loaded function Windows 7 lacks fails at its first call.
GUARDED names the few delay-loaded ones the programs call only after a check that Windows has them, or that stand-ins
answer on Windows 7; they pass, said as such. A load-time import of one of them still fails.

The Visual C++ 2015-2022 runtime (RUNTIME: vcruntime140, msvcp140 and the Universal C Runtime's api-ms-win-crt-*) is
the hosts' prerequisite on every Windows, installed by Microsoft's redistributable (on Windows 7 SP1 it brings the
Universal C Runtime, KB2999226). It passes, said as a prerequisite.

--list prints each program's imports. The exit code is 0 when every program passes, 1 when one does not, 2 on a file
that is not a PE32+ image. tools/check_win7_imports_test.py plants the faults this must refuse."""
import struct
import sys

# The DLLs of Windows 7 SP1 x64's system folder a program of this kind imports (lower case). The DirectX SDK's
# redistributable DLLs (d3dx*, xinput1_3, d3dcompiler_43) and d3dcompiler_47 (an optional update) are not here.
WINDOWS7_DLLS = frozenset("""
advapi32.dll avrt.dll bcrypt.dll cfgmgr32.dll comctl32.dll comdlg32.dll credui.dll crypt32.dll cryptbase.dll d2d1.dll
d3d10.dll d3d10_1.dll d3d11.dll d3d9.dll dbghelp.dll dinput8.dll dnsapi.dll dsound.dll dwmapi.dll dwrite.dll dxgi.dll
gdi32.dll glu32.dll hid.dll imagehlp.dll imm32.dll iphlpapi.dll kernel32.dll ksuser.dll mf.dll mfplat.dll
mfreadwrite.dll mpr.dll msimg32.dll mswsock.dll ncrypt.dll netapi32.dll normaliz.dll ntdll.dll ole32.dll oleacc.dll
oleaut32.dll opengl32.dll pdh.dll powrprof.dll propsys.dll psapi.dll rpcrt4.dll secur32.dll setupapi.dll shell32.dll
shlwapi.dll sspicli.dll urlmon.dll user32.dll userenv.dll usp10.dll uxtheme.dll version.dll wevtapi.dll winhttp.dll
wininet.dll winmm.dll winspool.drv wintrust.dll wldap32.dll ws2_32.dll wtsapi32.dll xinput9_1_0.dll winusb.dll
windowscodecs.dll mfuuid.dll
""".split())

# The DLLs Windows 7 to 11 have but their N and KN editions do not (Media Foundation and the older media parts come with
# the Media Feature Pack only): imported at load time, the program does not start there ("MF.dll was not found", 2.0.0). A
# program delay-loads them and asks galaxy::win::media_foundation_present() (windows_later.h) before the first call.
FEATURE_PACK_DLLS = frozenset("""
mf.dll mfplat.dll mfreadwrite.dll mfplay.dll mfcore.dll evr.dll dxva2.dll wmvcore.dll wmasf.dll wmp.dll msmpeg2vdec.dll
""".split())

# The Visual C++ 2015-2022 runtime's DLLs (lower case; the api-ms-win-crt- API sets are matched by their prefix).
RUNTIME = frozenset("""
vcruntime140.dll vcruntime140_1.dll msvcp140.dll msvcp140_1.dll msvcp140_2.dll msvcp140_atomic_wait.dll
msvcp140_codecvt_ids.dll concrt140.dll ucrtbase.dll
""".split())
RUNTIME_PREFIX = "api-ms-win-crt-"

# Delay-loaded imports Windows 7 lacks that the programs never call there: (dll, function or "*") -> where that is
# made sure of.
GUARDED = {
    ("d3d12.dll", "*"): "renderer_d3d12.cpp finds no Direct3D 12 first and the start takes the next renderer",
    ("dxgi.dll", "CreateDXGIFactory2"): "only a running Direct3D 12 renderer calls it (windows7_imports_win32.cpp)",
    ("api-ms-win-core-winrt-l1-1-0.dll", "*"): "switch2_ble_win.cpp starts only where combase has the Windows Runtime",
    ("api-ms-win-core-winrt-error-l1-1-1.dll", "*"): "switch2_ble_win.cpp starts only where combase has the Windows Runtime",
    ("api-ms-win-core-synch-l1-2-0.dll", "*"): "crates/nebula-import/src/windows7.rs stands in on Windows 7",
    ("bcryptprimitives.dll", "*"): "crates/nebula-import/src/windows7.rs stands in on Windows 7",
}

# What ships beside the programs (the game's modules and the importer), always allowed.
OWN_DLLS = frozenset("""
smg_game.dll smg_game_plain.dll nebula_import.dll
""".split())

# Functions of Windows 7's DLLs that Windows 7 SP1 x64 does not export as it ships: added in Windows 8 or later, or in
# Windows 7 only by an optional update (SetDefaultDllDirectories and its kin: KB2533623). By DLL, lower case.
LATER_FUNCTIONS = {
    "kernel32.dll": """
        AddDllDirectory RemoveDllDirectory SetDefaultDllDirectories
        GetSystemTimePreciseAsFileTime CreateFile2 CopyFile2 GetOverlappedResultEx PrefetchVirtualMemory
        DiscardVirtualMemory OfferVirtualMemory ReclaimVirtualMemory GetCurrentThreadStackLimits SetThreadInformation
        GetThreadInformation GetProcessInformation SetProcessInformation GetFirmwareType InitializeSynchronizationBarrier
        EnterSynchronizationBarrier DeleteSynchronizationBarrier CreateFileMappingFromApp MapViewOfFileFromApp
        VirtualProtectFromApp GetPackageFullName GetCurrentPackageFullName GetCurrentPackageId GetCurrentPackagePath
        GetPackagePath GetPackageFamilyName SetProcessMitigationPolicy GetProcessMitigationPolicy ResolveDelayLoadedAPI
        ResolveDelayLoadsFromDll SetThreadDescription GetThreadDescription VirtualAlloc2 VirtualAlloc2FromApp
        MapViewOfFile3 MapViewOfFile3FromApp MapViewOfFileNuma2 UnmapViewOfFile2 CreateFileMapping2
        GetSystemCpuSetInformation SetThreadSelectedCpuSets GetThreadSelectedCpuSets SetProcessDefaultCpuSets
        GetProcessDefaultCpuSets IsWow64Process2 GetMachineTypeAttributes QueryInterruptTime QueryInterruptTimePrecise
        QueryUnbiasedInterruptTimePrecise GetTempPath2W GetTempPath2A GetIntegratedDisplaySize WaitOnAddress
        WakeByAddressSingle WakeByAddressAll AppPolicyGetProcessTerminationMethod AppPolicyGetThreadInitializationType
        GetDynamicTimeZoneInformationEffectiveYears SetThreadSelectedCpuSetMasks GetCurrentApplicationUserModelId
        PssCaptureSnapshot PssFreeSnapshot PssQuerySnapshot GetOsSafeBootMode SetProcessDynamicEHContinuationTargets
        SetProcessDynamicEnforcedCetCompatibleRanges GetUserDefaultGeoName CreatePseudoConsole
    """,
    "user32.dll": """
        GetDpiForWindow GetDpiForSystem GetDpiFromDpiAwarenessContext GetSystemDpiForProcess GetSystemMetricsForDpi
        SystemParametersInfoForDpi AdjustWindowRectExForDpi SetProcessDpiAwarenessContext SetThreadDpiAwarenessContext
        GetThreadDpiAwarenessContext GetWindowDpiAwarenessContext GetAwarenessFromDpiAwarenessContext
        AreDpiAwarenessContextsEqual IsValidDpiAwarenessContext EnableNonClientDpiScaling GetDpiAwarenessContextForProcess
        SetThreadDpiHostingBehavior LogicalToPhysicalPointForPerMonitorDPI PhysicalToLogicalPointForPerMonitorDPI
        GetPointerType GetPointerInfo GetPointerFrameInfo GetPointerTouchInfo GetPointerPenInfo GetPointerDevices
        GetPointerDevice GetPointerDeviceProperties GetPointerInfoHistory EnableMouseInPointer IsMouseInPointerEnabled
        RegisterPointerInputTarget InitializeTouchInjection InjectTouchInput GetCurrentInputMessageSource
        GetCIMSSM SetDisplayAutoRotationPreferences GetDisplayAutoRotationPreferences GetAutoRotationState
        IsImmersiveProcess RegisterSuspendResumeNotification UnregisterSuspendResumeNotification SetCoalescableTimer
        SetWindowFeedbackSetting GetWindowFeedbackSetting GetPointerFrameTouchInfo SkipPointerFrameMessages
        RegisterTouchHitTestingWindow EvaluateProximityToRect EvaluateProximityToPolygon GetDialogDpiChangeBehavior
        SetDialogDpiChangeBehavior InheritWindowMonitor
    """,
    "gdi32.dll": """
        D3DKMTOpenAdapterFromLuid D3DKMTEnumAdapters D3DKMTEnumAdapters2 D3DKMTQueryVideoMemoryInfo
        D3DKMTOpenAdapterFromDeviceName D3DKMTGetMultiPlaneOverlayCaps D3DKMTOutputDuplPresent
    """,
    "advapi32.dll": "EventSetInformation",
    "ole32.dll": "CoIncrementMTAUsage CoDecrementMTAUsage CoWaitForMultipleObjects",
    "dwmapi.dll": "DwmTetherContact DwmShowContact DwmRenderGesture",
    "mfplat.dll": """
        MFCreateDXGIDeviceManager MFCreateDXGISurfaceBuffer MFLockDXGIDeviceManager MFUnlockDXGIDeviceManager
        MFCreateMediaBufferFromMediaType MFCreate2DMediaBuffer MFCreateMFByteStreamOnStreamEx MFPutWorkItemEx2
        MFRegisterPlatformWithMMCSS MFUnregisterPlatformFromMMCSS MFCreateVideoSampleAllocatorEx MFCreateTrackedSample
        MFCreateMuxStreamAttributes MFCreateMuxStreamMediaType MFCreateMuxStreamSample MFMapDXGIFormatToDX9Format
        MFMapDX9FormatToDXGIFormat MFCreateD3D12SynchronizationObject
    """,
    "dxgi.dll": "CreateDXGIFactory2 DXGIGetDebugInterface1 DXGIDeclareAdapterRemovalSupport DXGIDisableVBlankVirtualization",
    "d3d11.dll": "D3D11On12CreateDevice",
    "ntdll.dll": "RtlWaitOnAddress RtlWakeAddressAll RtlWakeAddressSingle RtlGetDeviceFamilyInfoEnum RtlIsEcCode",
    "bcrypt.dll": "BCryptHash BCryptKeyDerivation BCryptCreateMultiHash BCryptProcessMultiOperations",
    "ws2_32.dll": "GetAddrInfoExCancel GetAddrInfoExOverlappedResult",
    "powrprof.dll": """
        PowerRegisterSuspendResumeNotification PowerUnregisterSuspendResumeNotification PowerSettingRegisterNotification
        PowerSettingUnregisterNotification PowerDeterminePlatformRoleEx PowerRegisterForEffectivePowerModeNotifications
        PowerUnregisterFromEffectivePowerModeNotifications
    """,
    "cfgmgr32.dll": "CM_Register_Notification CM_Unregister_Notification",
    "dbghelp.dll": """
        SymFromInlineContext SymFromInlineContextW SymGetLineFromInlineContext SymGetLineFromInlineContextW
        SymAddrIncludeInlineTrace SymQueryInlineTrace StackWalkEx SymGetSymbolFile SymGetSymbolFileW
    """,
    "shell32.dll": "SHGetPropertyStoreForWindow_Win10 GetCurrentProcessExplicitAppUserModelIDEx",
}
LATER_FUNCTIONS = {dll: frozenset(names.split()) for dll, names in LATER_FUNCTIONS.items()}


class NotAnImage(Exception):
    pass


def _u16(data, at):
    return struct.unpack_from("<H", data, at)[0]


def _u32(data, at):
    return struct.unpack_from("<I", data, at)[0]


def _u64(data, at):
    return struct.unpack_from("<Q", data, at)[0]


def _string(data, at):
    end = data.index(b"\0", at)
    return data[at:end].decode("ascii", "replace")


def read_imports(data):
    """The image's imports: [(dll, [function or '#ordinal', ...], delayed)], in table order."""
    if len(data) < 0x40 or data[:2] != b"MZ":
        raise NotAnImage("no MZ header")
    pe = _u32(data, 0x3C)
    if pe + 24 > len(data) or data[pe:pe + 4] != b"PE\0\0":
        raise NotAnImage("no PE header")
    sections_count = _u16(data, pe + 6)
    optional_size = _u16(data, pe + 20)
    optional = pe + 24
    if _u16(data, optional) != 0x20B:
        raise NotAnImage("not PE32+ (64-bit)")
    directories = _u32(data, optional + 108)
    sections = []
    table = optional + optional_size
    for i in range(sections_count):
        at = table + 40 * i
        vsize, vaddr, rsize, rptr = struct.unpack_from("<IIII", data, at + 8)
        sections.append((vaddr, max(vsize, rsize), rptr))

    def offset(rva):
        for vaddr, size, rptr in sections:
            if vaddr <= rva < vaddr + size:
                return rva - vaddr + rptr
        raise NotAnImage(f"address {rva:#x} in no section")

    def directory(index):
        if index >= directories:
            return 0, 0
        at = optional + 112 + 8 * index
        return _u32(data, at), _u32(data, at + 4)

    def names(thunks_rva):
        out = []
        at = offset(thunks_rva)
        while True:
            thunk = _u64(data, at)
            if thunk == 0:
                return out
            if thunk & (1 << 63):
                out.append(f"#{thunk & 0xFFFF}")
            else:
                out.append(_string(data, offset(thunk & 0x7FFFFFFF) + 2))
            at += 8

    imports = []
    rva, size = directory(1)
    if rva and size:
        at = offset(rva)
        while True:
            original, _, _, name, first = struct.unpack_from("<IIIII", data, at)
            if name == 0:
                break
            imports.append((_string(data, offset(name)), names(original or first), False))
            at += 20
    rva, size = directory(13)
    if rva and size:
        at = offset(rva)
        while True:
            attributes, name, _, address_table, name_table = struct.unpack_from("<IIIII", data, at)
            if name == 0:
                break
            imports.append((_string(data, offset(name)), names(name_table), True))
            at += 32
    return imports


def is_runtime(dll):
    key = dll.lower()
    return key in RUNTIME or key.startswith(RUNTIME_PREFIX)


def guarded(dll, function, delayed):
    """Why a delay-loaded import Windows 7 lacks is never called there, or None."""
    if not delayed:
        return None
    key = dll.lower()
    return GUARDED.get((key, function)) or GUARDED.get((key, "*"))


def problems(imports, beside=()):
    """What keeps an image with these imports off Windows 7 SP1 x64: one line each."""
    allowed = WINDOWS7_DLLS | OWN_DLLS | {name.lower() for name in beside}
    out = []
    for dll, functions, delayed in imports:
        key = dll.lower()
        how = "delay-loaded " if delayed else ""
        if is_runtime(dll):
            continue
        if key in FEATURE_PACK_DLLS and not delayed:
            out.append(f"{dll}: Windows N and KN do not have it (delay-load it, and ask before the first call)")
            continue
        if key not in allowed:
            if not guarded(dll, "*", delayed):
                out.append(f"{how}{dll}: not a DLL Windows 7 SP1 x64 has (nor one shipped beside the program)")
            continue
        later = LATER_FUNCTIONS.get(key, frozenset())
        for function in functions:
            if function in later and not guarded(dll, function, delayed):
                out.append(f"{how}{dll}!{function}: Windows 7 SP1 x64 does not export it (look it up with GetProcAddress)")
    return out


def notes(imports):
    """The prerequisite and the guarded delay-loads an image passes with: one line each."""
    out = []
    runtime = sorted({dll for dll, _, _ in imports if is_runtime(dll)}, key=str.lower)
    if runtime:
        out.append(f"needs the Visual C++ 2015-2022 runtime ({len(runtime)} of its DLLs)")
    allowed = WINDOWS7_DLLS | OWN_DLLS
    for dll, functions, delayed in imports:
        key = dll.lower()
        if is_runtime(dll):
            continue
        if key not in allowed:
            why = guarded(dll, "*", delayed)
            if why:
                out.append(f"guarded: delay-loaded {dll}: {why}")
            continue
        for function in functions:
            if function in LATER_FUNCTIONS.get(key, frozenset()):
                why = guarded(dll, function, delayed)
                if why:
                    out.append(f"guarded: delay-loaded {dll}!{function}: {why}")
    return out


def check(paths, beside=(), listing=False, out=None):
    out = out or sys.stdout
    failed = False
    for path in paths:
        with open(path, "rb") as f:
            data = f.read()
        try:
            imports = read_imports(data)
        except (NotAnImage, struct.error, ValueError) as error:
            print(f"{path}: not a PE32+ image ({error})", file=out)
            return 2
        found = problems(imports, beside)
        if listing:
            for dll, functions, delayed in imports:
                print(f"{path}: {'delay ' if delayed else ''}{dll}: {' '.join(functions)}", file=out)
        hard = sum(1 for _, functions, delayed in imports if not delayed for _ in functions)
        if found:
            failed = True
            print(f"{path}: {len(found)} import(s) Windows 7 SP1 x64 lacks:", file=out)
            for line in found:
                print(f"  {line}", file=out)
        else:
            print(f"{path}: loads on Windows 7 SP1 x64 ({len(imports)} DLLs, {hard} load-time functions)", file=out)
        for line in notes(imports):
            print(f"  {line}", file=out)
    return 1 if failed else 0


def main(argv):
    paths, beside, listing = [], [], False
    it = iter(argv)
    for arg in it:
        if arg == "--beside":
            beside.append(next(it, ""))
        elif arg == "--list":
            listing = True
        else:
            paths.append(arg)
    if not paths:
        print(__doc__)
        return 2
    return check(paths, beside, listing)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
