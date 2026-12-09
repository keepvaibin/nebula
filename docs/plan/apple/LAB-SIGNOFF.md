# Apple track, lab visit: what a real Mac showed (2026-12-07)

Branch `apple/track-b-100pct`, based on `a207c55d4`. Everything below was run on the Mac in the table. A row is
**PASS** only where a run on this Mac showed it. **FAIL** means the run showed a defect. **Not testable here** means this
Mac lacks the hardware or the permission. Logs and pictures stayed on the Mac (`~/nebula-lab`).

## The Mac

| | |
|---|---|
| Computer | Apple M1 Max, 10 CPU cores, 24 GPU cores, 32 GB |
| System | macOS 26.6.2 (25G83), Xcode SDKs macOS / iOS / iOS Simulator 26.5 |
| Display | one 1920x1080 display at 60 Hz, SDR (no XDR, no ProMotion) |
| iPhone or iPad | none connected (`xcrun devicectl list devices`: no devices) |
| Permissions | managed Mac, no administrator: Screen Recording cannot be granted; camera and microphone prompts not available |
| Tools | LLVM 22.1.6 (apple.yml's), libc++ built here for macOS arm64/x86_64, iOS arm64, iOS Simulator arm64/x86_64; CMake 3.31.8, Ninja 1.13.1, Rust 1.100.1; all in the home folder |
| Game | RMGE01 revision 0, cooked once into game.pak (4.0 GB, 67 s) |

## LAB-VERIFY, final run (`LAB-VERIFY.sh -B -p game.pak`, with the lab kit's fixes below)

```
PASS  universal                    x86_64 arm64
PASS  unit-tests                   100% tests passed, 0 tests failed out of 102
PASS  game-unit-tests              100% tests passed, 0 tests failed out of 61
PASS  start-validation             [metal] renderer shaders: 59 from utility.metallib, 0 compiled from their text, 0 failed (59 texts, 0.6 ms)
PASS  intel-caps-switch            [metal] answering as an Intel Mac's GPU (Intel, one memory, tables of sixteen): Apple family, tile memory and MetalFX off
PASS  intel-program-rosetta        start check: 300 frames drawn, 300 pictures shown, the triangle drawn 300 times
PASS  benchmark-gpu-times          [benchmark] AstroGalaxy your settings: 6912 pictures (531.3 a second), 780 game steps (60.0 a second), GPU times for 781
PASS  benchmark-no-gpu-errors
LOOK  beach-bowl-pictures          5 pictures (the shallow water at the spawn: blue to turquoise)
LOOK  beach-bowl-water             bottom third, the bluest:
PASS  msaa-4x                      [msaa-store] the multisampled colour is left unstored where the scene ends
PASS  metalfx-temporal             [Renderer] MetalFX temporal 569x320 -> 853x480 reactive=1
LOOK  hdr-edr                      no PQ layer: an SDR display? [metal] layer 854x480 BGR10A2 sRGB edr=0 vsync=1
LOOK  lod-bias                     [samplers] lod bias: sampler
PASS  pacing-vsync-on              within 1 ms 1.000, gpu-samples=121
FAIL  pacing-vsync-off             within 1 ms 0.902 (0.95 wanted), gpu-samples=1595
PASS  ios-simulator-touch          Simulator start: PASS
Lab check: FAIL
```

The Beach Bowl pictures' bottom third averages red 222, green 229, blue 157 (sand), so `beach-bowl-water` is a FAIL by
eye (A1 below). The "bluest" field is empty because no picture is bluer than it is red.

## Verdicts

| Item | Verdict | Proof on this Mac |
|---|---|---|
| **Textures after a GPU fault (new, P1, P-390)** | **Fixed by a path change; root cause in the texture array open** | See "The P1 found here". Before: 4 of 7 shipped benchmark starts faulted. After (Metal on bound texture tables): 10 of 10 starts clean, tile memory, MetalFX and the water fix all on |
| A1 Beach Bowl water (P-391) | **Partly fixed** | The blue sea sheet (`CxSeaMat`) was drawn but fully clear: its opacity map is read with a texture lod bias of +3.2, and this Mac ignores `MTLSamplerDescriptor.lodBias` (a standalone Metal test: the level drawn stays 0). Now a start-up probe finds that, and the texture's bias moves its level range instead. The sea is blue again (`~/nebula-lab/water/r10/out/pictures/p3300.png` against `r2`). **Left:** the shallows are as saturated as the deep water; see "Left to do" |
| A3 lod bias | Fixed with A1 | `lodBias` is taken but ignored on this Mac (macOS 26.6.2, M1 Max), so the settings' lod bias did nothing; the start-up probe now sends it through the programs (`[samplers] lod bias: program`) |
| A4 MetalFX temporal | PASS | `reactive=1`, no GPU error |
| A5 HDR10 / EDR | Not testable here | SDR display; the PQ layer is not offered (`edr=0`), the gate holds |
| C1 GPU times | PASS | `GPU times for 781`; `gpu-samples` in every pacing run |
| C2 / P-031 MSAA resolve-only | PASS | `[msaa-store] the multisampled colour is left unstored where the scene ends`, validation layer on, no error |
| P-030 Metal GPU waits | PASS | Code: the renderer's only GPU waits are the frame slot's fence, `read_timed`'s `waitUntilCompleted` after that fence, and the history segment's fence, all in `begin_frame_in_pool` before the frame records (renderer_mtl.mm:698, :767, :827); none in a frame, none on an upscaler or size change. Run: 66 s at 60 Hz with VSync on, config.ini changed in play (MetalFX -> bilinear -> MSAA 4x -> MetalFX at 720 -> bilinear at 1080; each `[settings] config.ini reloaded`): slowest frame 19.1 ms, no frame over two refreshes. The same run hit the P1's fault at its start (the P1 below) |
| P-302 stability sweep | **FAIL (memory)** | The 15-stage benchmark under `MTL_DEBUG_LAYER=1`: 15 of 15 stages, 15 results, 0 validation errors, 0 GPU faults, 0 crashes. Memory not flat: resident size sampled every 10 s rose 4.0 -> 5.5 -> 6.6 -> 8.5 GB, 9.3 GB at the end, also across stages 7-14, which load the same galaxy (BattleShipGalaxy) again. Whether the validation layer's own records or the game hold it was not separated here |
| VSync on (CAMetalDisplayLink) | PASS | 1.000 within 1 ms, 0 missed, 0 jumps (60 Hz) |
| VSync off (WP-C3, P-363) | FAIL | 0.902 within 1 ms (0.95 wanted); full frame rate held (1595 GPU samples in 40 s). Not changed in this visit |
| 120 Hz / ProMotion (P-363) | Not testable here | 60 Hz display only |
| P-035 Universal2, Rosetta, Intel caps | PASS | `lipo`: Nebula, libsmg_game.dylib and libsmg_game_plain.dylib each x86_64 + arm64; Rosetta start check 300 frames; the x86_64 program under Rosetta ran the game 33 s to its time limit with no abort (the 4 s abort in P-035's note is gone); the Intel-caps start 300 frames, validation layer on |
| M-074 draw.native (Metal) | PASS | `luma_test.py run tests/mods/world/2494-native-metal --renderer metal`: pass (1 of 1), 0 stalls |
| M-090 clipboard (macOS) | PASS | `luma_test.py run tests/mods/system/suite.json --test 2225-text --test 2226-image`: pass (2 of 2), real pasteboard |
| M-012 microphone and camera (macOS) | Not testable here | No permission prompts on this managed Mac |
| Desktop UX (resize, full screen, Cmd+H/M/Q, text input, output device switch, controllers) | Not run | Needs hands at the Mac; none of it was exercised |
| App icon | PASS (file) | `Nebula.icns` in Contents/Resources; iPhone app has AppIcon60x60@2x, AppIcon76x76@2x~ipad and Assets.car. Not inspected in the Dock |
| iOS Simulator (B1) | PASS | `sim_start_check.sh`: arrange, hit tests at stick and D-pad, press, tap, 900 frames |
| iPhone / iPad build | Built | `build_ios.sh -p iphoneos` rc=0: Info.plist, PrivacyInfo.xcprivacy, app icons packed, ad hoc signed. 116 compiler warnings in its log (not 0). On a device: not testable here (none connected) |

## The P1 found here: the wrong texture everywhere after a GPU fault (P-390)

- **What a player saw.** In about half of starts, at the first picture of the 3D scene (as Mario comes on screen), a GPU
  address fault reset the device; after the reset every surface could take another's texture (Mario black and white, the
  HUD's letters as blocks) for the rest of the run. The text before the scene drew right.
- **Where it is.** Metal's error report per encoder (`MTLCommandBufferErrorOptionEncoderExecutionStatus`, a temporary
  diagnostic) named the scene's draws (`draw_frame_pass`, state Faulted) in every bad start. Each test below is 6 to 10
  benchmark starts of the same build:

  | Build | Starts with the fault |
  |---|---|
  | shipped | 4 of 7 |
  | the rings at 16 MB from the start (no ring grows at all) | 5 of 6 |
  | address ids never reused | 5 of 6 |
  | old ring buffers held until a walked frame | 1 of 1 |
  | every ring remade together and at once | 3 of 3 |
  | new texture heaps held out of the array until their frame completed | 9 of 10 |
  | `NEBULA_METAL_AS_INTEL=amd` (texture array on; tile memory, MetalFX, Apple family off) | 3 of 6 |
  | `NEBULA_METAL_AS_INTEL=1` (bound texture tables; the same off) | **0 of 6** |
  | **this commit: bound texture tables, everything else on** | **0 of 10** |

  No binding ever resolved to a missing buffer (a temporary log in the encoder: 0 in every run). Under
  `MTL_SHADER_VALIDATION=1` there was no fault and no report: the slower frames hide it.
- **So:** the ring growth and the 710 KB frame are not the cause (they happen at the same moment, the first full scene),
  and nor are buffer addresses. The fault follows the one array of every texture's resource id (argument buffers tier 2).
- **The change (mtl_context.mm):** Metal's caps report no texture arrays, so the textures go through bound tables of
  sixteen, the path an Intel Mac's GPU takes (already checked by LAB-VERIFY's intel runs). Which read of the array faults
  is not found; until it is, the array stays off.
- **Not measured before the push:** the frame rate of the tables against the array, and a normal start (title, menus,
  play with VSync on). Both were running when this was written (`~/nebula-lab/final`).
- **Also open:** after any device reset the texture array is restored to the wrong slots (seen in the bad starts above);
  with the fault gone it is not reached, but it is a separate defect in the reset path.

## Bugs found and fixed in this visit (the lab kit)

1. **LAB-VERIFY: a run's variables reached every later run.** `sh` (bash 3.2) keeps an assignment before a function's name
   set after the function returns: `NEBULA_METAL_AS_INTEL=1` and the validation layer of the Intel start reached the
   benchmark, MSAA, MetalFX, HDR and both pacing runs (the first run read MetalFX as FAIL and VSync on as 0.970). Each such
   run now has its own subshell.
2. **LAB-VERIFY: the game was never the active app.** Started from a shell, its window shows with the Terminal active
   (VSync on 0.82 within 1 ms, against 1.00 as the active app), or lies under the Terminal, where the renderer presents
   nothing (the first run: 120 GPU samples in 45 s). Every run now starts through LaunchServices (`open -n -W`, the run's
   variables with `--env`).
3. **LAB-VERIFY: the Beach Bowl pictures needed Screen Recording**, which a managed Mac cannot grant, and were taken at
   fixed times that need not fall in Beach Bowl. They are now the renderer's own pictures, kept by the test extension's
   harness every 5 s and chosen by the benchmark's stage lines. `tools/test_driver/apple/CMakeLists.txt` builds the test
   extension on a Mac.
4. **The mod tests ran on Windows and Linux only.** `tools/lumacore/luma_test.py` has a Darwin host: the app's files out of
   Nebula.app, the importer linked into the program, the Metal libraries beside the run's copy. M-074 and M-090 ran with it.

## Measured, not changed

- **Not the active app.** With Nebula's window shown and another app active, VSync-on pacing falls from 1.00 to 0.82 within
  1 ms at 60 frames a second. An `NSProcessInfo` activity (user-initiated, latency-critical) for the whole run did not
  change it (0.826); it was taken out again. The window server's handling of an inactive window is the likely cause; not
  proven.
- **A diagnostic build of the game module** (a log in `MaterialDraw::pipelineOf`) showed the same wrong textures; the six
  starts above show that was the P1, not the change.

## Left to do

1. **Beach Bowl's shallows (P-391).** The game picks the sea's opacity by mip level: the mask is magnified over the
   shallows (a low level, clear) and minified over deep water (a high level, opaque), plus its bias of +3.2. A sampler can
   only clamp the level, not add to it, so the clamp makes all of the sea opaque. The exact fix adds a texture's own bias
   in the programs: a bias per sampler slot read in `BIAS(n)` (`runtime/src/render/materials/program.hlsli`), for Metal,
   filled where `sampler_for` makes the sampler, and the shader libraries rebuilt.
   **Done in code (12-07, Agent 4W):** the bound-table programs read the sixteen biases at buffer 5 when the probe
   finds `lodBias` ignored. Look again at `beach-bowl-*` at step 3300: the shallows lighter than deep water.
4. **P-302's memory.** Run LAB-VERIFY again with the validation layer off: `memory-stages` judges own memory
   (`phys_footprint`, benchmark.json `process_mb`), not resident size, which counts the mapped game.pak's pages.
2. **The texture array's fault (P-390):** find the read that faults with the array, then turn the array back on and run
   the 10-start test again.
3. Measure the tables' frame rate against the array, and a normal start, on this Mac.

## Left for a person at a Mac

- An iPhone or iPad: sideload `build_ios.sh -p iphoneos` with a development identity and profile (-c, -e), then check touch,
  120 Hz, audio interruptions, the memory line and resuming from the background.
- An XDR display for HDR; a ProMotion display for 120 Hz.
- The microphone and camera (M-012) and the desktop checks in the table, on a Mac whose owner can grant the prompts.
