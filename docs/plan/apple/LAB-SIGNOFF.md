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
| **Textures after a GPU fault (new, P1)** | **FAIL, open** | See "The P1 found here". 3 of 6 identical starts drew the whole game with the wrong textures; two fixes tried and ruled out, not fixed |
| A1 Beach Bowl water | **FAIL** | The renderer's own pictures: the shallow water at the spawn is sand-coloured; the far sea is blue. `--diagnostics material-rows` across the benchmark: 613 models, 0 rows differ, so the cooked rows are right and the fault is on the Metal side |
| A3 lod bias | LOOK | `[samplers] lod bias: sampler` (Metal's own on macOS 26); textures looked sharp in the pictures |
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

## The P1 found here: the wrong texture everywhere after a GPU fault

- **What a player sees.** Some starts draw the whole game with each surface taking another's texture: Mario black and
  white, the HUD's letters as blocks, the Lumas' light as white squares, the grass tiled with unrelated pictures. It holds
  for the whole run (60 consecutive pictures alike), it does not flicker. The owner saw it on screen too.
- **How often.** 3 of 6 starts of the same app with the same command line (the benchmark, borderless), and again in the
  P-030 run (VSync on): 4 of 7 benchmark starts.
- **What the log shows in every bad start, and in no good one.**
  1. `[gpu-rings] grow matrix ... mb=2->8 (made by a worker)`, then `[ring] name=matrix ... kept-bytes=1048576`
  2. at once: `[metal] command buffer N failed: ... Caused GPU Address Fault Error (kIOGPUCommandBufferCallbackErrorPageFault)`
  3. `[render] the graphics card was reset: device lost ...`, `[render] a new device in 18 ms`
  4. from there on, every texture is wrong (`[texture-heap] ... placed=654` is printed by the reset's shutdown).
- **So there are two faults.** (a) A command buffer reads an address outside any buffer at the frame where the cutscene
  ends and the rings grow. (b) The device reset that follows restores the textures to the wrong slots of the texture array
  in some starts, not all: with the fault in all of 3 starts of one build, 1 of the 3 then drew the wrong textures.
- **What it is not (tried here, each on a patched copy of the app, then taken out again; no code change is in this commit).**
  1. *The old ring buffer released too early.* Holding every remade ring's old buffer until a frame that wrote the vertex or
     matrix ring had been submitted (present-only frames draw the last walk again from where it was written, the comment at
     renderer_mtl.mm:823): the fault came in the first start.
  2. *The rings made by workers, or only some of them.* Remaking all four rings together and at once whenever one was due,
     as `--diagnostics ring-stress` does (`(made now)` in the log): the fault came in 3 of 3 starts.
  3. *The address table.* `Context::register_address` and `release_address` (mtl_context.mm:584-616) take one mutex, and a
     released address id waits for the frame's fence before reuse.
  4. `--diagnostics ring-stress` alone (every ring remade together, 83,595 times) gave no fault, but its rings were already
     at their large sizes; under `MTL_SHADER_VALIDATION=1` the frames are slower, no ring grew, and there was no fault.
- **The lead left.** The frame where the cutscene ends asks the matrix ring for 710 KB against a 384 KB budget
  (`asked-kb=710 budget-kb=384`), before the grown ring exists. Command buffers report their failure only once they
  complete, after later log lines, so the faulting buffer can be that frame's or the one before. Next step: read what
  `UploadRing` hands out for a request past its frame's budget before the grow is taken (`must_grow_now`, the matrix
  ring's kept region at the end of the buffer), and run that frame with `MTL_SHADER_VALIDATION=1` forced to the same sizes.
- **To reproduce:** start the benchmark six times (`Nebula --benchmark 1`, borderless) and look for `PageFault` in the log;
  `docs/plan/apple/LAB-VERIFY.sh` now keeps the renderer's own pictures, which show the wrong textures.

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

## Left for a person at a Mac

- An iPhone or iPad: sideload `build_ios.sh -p iphoneos` with a development identity and profile (-c, -e), then check touch,
  120 Hz, audio interruptions, the memory line and resuming from the background.
- An XDR display for HDR; a ProMotion display for 120 Hz.
- The microphone and camera (M-012) and the desktop checks in the table, on a Mac whose owner can grant the prompts.
