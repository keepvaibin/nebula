# Apple track, phase 2: what was done, what CI proved, what the lab must still check

Branch `apple/track-b-100pct`. All of this was written on Windows without a Mac. GitHub's macOS runners compiled it, linked it and ran its tests; a person at a Mac has not run it. **Built** means it compiled and linked on CI. **CI** means a CI step checked it as it ran. **Lab** means only `LAB-VERIFY.sh` on a real Mac can show it works.

## CI runs (workflow "Apple", macos-15)

| Run | Commit | Result |
|---|---|---|
| 47780260306 | d4044e4f1f (A3–A6, A8) | Unit job: 102/102 tests passed; it failed only at the old AppleClang game-tests step, which has since moved. Mac build failed: the A1/A7 MSL check saw no MaterialPixel block (the SPIR-V has no names). Fixed in 3978ad61c0. |
| 47787948681 | 3978ad61c0 (B, C2, C4, D, the MSL check fix) | Unit job: 102/102 passed, tree checks passed. Mac build: the MSL check passed (17,571 stages, 16,188 MaterialPixel blocks at buffer 2). The link failed because the Wii Remote protocol sources were not in the Mac program. Fixed in the next commit. |
| 47792991546 | 30f8f3b837 (the Wii Remote sources in the Mac program) | Unit job passed. Mac build: every source compiled; the link failed on `galaxy::host::wii_remote_state()` defined twice (a stub in host_window_apple.mm and wiimote_hid.cpp). Fixed in 7664c8b1db. |
| 47797558524 | 7664c8b1db | Mac build passed (x86_64 and arm64). Failed at the game's unit tests: the Mac tree had no `native_tests` target (the Apple toolchain makes CMake call it a cross build). Unit job: `galaxy_work_cpu_tests` got 77 of 100 ms of processor time on the runner's virtual machine. Fixed in a8987ad78e. |
| 47808631774 | a8987ad78e | **Both jobs green.** 61/61 game unit tests on arm64; starts under the validation layer, as an Intel GPU and as x86_64 under Rosetta drew 300 frames each; module check; iOS Simulator and device builds; packaging (icon catalog, privacy manifest, plist keys). The Simulator start (`continue-on-error`) failed: a black screen, no touch step ran, frame 835 never let go of. The start check never ran the main run loop on iOS. Fixed in be72069563. |
| 47829715928 | be72069563 (the iOS start check's run loop; Intel and Rosetta steps strict) | **Both jobs green, every step passed.** The Simulator start: 900 frames drawn and shown, the shaders from the metallib, no GPU error; arranging on and off; UIKit's hit test at A, the stick and the D-pad gave NebulaTouchView; the press of A and the tap on the picture. The screenshot shows the triangle under the controls. The Simulator's display link sometimes gave no drawable in 50 ms; the renderer then used the layer's own drawables. |
| 47854685261 | dc27a097b6 (the Simulator step strict) | Unit job green; every step of the Mac and iOS job passed but the Rosetta start: after a stall the display link was placed on the layer again, and frame 291 was never let go of. `metal_link_layer` handed the placing to the link's thread and returned, so the render thread could take the layer's own drawable first and wait in `nextDrawable` for good. A race of the real renderer, not of the test: fixed in 0b3cc326f5 (the placing waited for, as the letting go was). |
| 47869606363 | 570175e810 (the display link fix 0b3cc326f5) | Both jobs green, every step strict. All three Mac starts (arm64, Intel GPU features, Intel program under Rosetta) placed the link on the layer again after a stall and drew 300 frames, 300 pictures shown; the Simulator start passed its checks (touch tap included). |
| 47952403205 | 8107a84bd6 (the lab tip before P-391 and P-302) | Both jobs green, every step strict. |
| 47971466827 | 034ccfd9a2 (P-391, P-302, rebased onto main 0ee9a9e552 with Linux-Land) | Every Mac and iOS step passed: the MSL check over all stages, arm64 game unit tests, the three Mac starts, the module check, iOS builds and the Simulator start. Unit job: two tests failed. galaxy_asset_store_tests: the planted 96 MB leak rose 0 MB, because macOS's allocator reused a freed large block it still counted. The test now writes the store a piece at a time (278cd9a475). galaxy_vsync_grid_tests: libc++'s random draws showed a real P-363 fault. After a load, the gap from the load's last stamp was judged, and 1436 of 2000 sequences then took the wrong grid. Fixed in 52d955ed5a. |
| 47979628016 | 26de0cecb8 (the two fixes) | **Both jobs green, every step strict.** Unit job 109/109. MSL check: 17,206 stages, 15,844 MaterialPixel blocks at buffer 2, 7,894 bound-table stages add their maps' own biases (P-391). |

## Workstream A: Metal rendering

| WP | What changed | Where | Proof |
|---|---|---|---|
| A1 | Beach Bowl water. A loose channel view (aaaa/rrrr screen copies) now makes its parent resident too, because Apple does not say a view's residency covers its parent. The build also refuses MSL that puts the material's pixel rows (b2) at any buffer but 2. | renderer_mtl draw path; platform/apple/tools/programs_msl.cpp:59 | Built. The tint itself: **Lab** (LAB-VERIFY `beach-bowl-*`). It is not proven that the root cause is fixed. |
| A2 | `NEBULA_MTL_CAPTURE_FRAME=N` writes a .gputrace (needs `MTL_CAPTURE_ENABLED=1`) | runtime/src/render/mtl/gpu_capture_mtl.mm:16 | Built; **Lab** |
| A3 | `lodBias` under macOS 26 / iOS 26. Before those versions, the settings' bias goes to the programs. | renderer_mtl_draw.mm:35, :139 | Built; **Lab** (`lod-bias` line) |
| A4 | MetalFX reactive mask on macOS 14.4 / iOS 17.4 | metalfx_mtl.mm:139 | Built; **Lab** (`metalfx-temporal`) |
| A5 | HDR10: BGR10A2 in BT.2100 PQ with EDR, HDR10 metadata, offered only where the display has headroom | renderer_mtl.mm:396 | Built; **Lab** (`hdr-edr`, which needs an XDR or HDR display) |
| A6 | draw.post on Metal, multisampled with its resolve | mod_post_mtl.mm | Built |
| A7 | SPIRV-Cross patch guard: a projective divide left in, or a one-slot texture/sampler array, stops the build | programs_msl.cpp | **CI** (the build runs the check on all 17,571 stages) |
| A8 | Settings parity (see below); AO stage times on Metal | settings_table.tsv | **CI** (`settings_table.py --check`) |
| P-391 | Beach Bowl's shallows: each map's own level bias added in the bound-table programs (`BIAS(n)`, t18, `draw_flags` bit 11) where the sampler ignores `lodBias` | program.hlsli TABLE_BIAS; renderer_mtl_draw.mm sampler_table_for; encoder_mtl.mm bind_tables | **CI** (programs_msl checks every stage); the picture: **Lab** |
| P-302 | Memory judged as own memory (`phys_footprint`), not resident size, which counts the mapped game.pak | own_memory.h; benchmark.cpp `process_mb`; asset_store_tests; LAB-VERIFY `memory-stages` | **CI** (unit test with a planted leak); the 15 stages: **Lab** |

**A8 settings parity.** runtime/src/ui/settings_table.tsv has 77 rows:
- 59 are offered on macOS.
- 17 are not, each for a stated reason:
  - Android only: opacity, haptics.
  - The Windows host only: co_star.
  - A Direct3D 12/Vulkan choice: ten_bit_output (Metal's output is always 10 bit).
  - Applied at the next start on Windows/Linux: gpu, renderer.
  - Set elsewhere: hdr_peak and hdr_black (the HDR calibration).
  - Not in any menu: texture_lod_bias, dynamic_resolution, hud_internal_resolution, texture_pack_budget_mb, wide_scene, post_process, audio_sound_output, controls_version, tune.*.pointer_hide_radius.

The Metal upscalers are 0, 1, 5 and 6.

## Workstream B: Apple platform

| WP | What changed | Where | Proof |
|---|---|---|---|
| B1 | iOS touch overlay rewritten with Core Animation layers. It attaches as SDL makes the Metal view, and the Simulator's own "Gamepad" is closed. | platform/ios/ios_touch.mm:1120 | **CI** in the Simulator (run 47829715928, `sim_start_check.sh`: arrange, the hit test at A/stick/D-pad, press, tap); a real finger on a device: **Lab** |
| B2 | A finger owns the pointer when no controller is connected (Android and iOS) | platform/sdl/native_game_host_sdl.cpp:652 | Built |
| B3 | iOS sound and files: covered in full in the B3 detail below | platform/ios/ios_host.mm:58, :163, :401; runtime/src/luma_capture_apple.mm:247 | Built; **Lab** |
| B4 | Mac sound device, read through HAL: rate, latency, channels, speaker layout. The unit is reconfigured only when the speakers change. Logs `[sound] device …`. | platform/apple/audio_device_apple.mm:214 | Built; **Lab** |
| B5 | Mac host: covered in full in the B5 detail below | platform/apple/host_window_apple.mm:906, :1141 | Built; **Lab** |
| B6 | Game data excluded from backups; the disc import asks for background time | platform/apple/apple_host.mm:33; platform/ios/ios_setup.mm:285 | Built |
| B7 | iOS packaging: covered in full in the B7 detail below | platform/ios/build_ios.sh:168 | **CI** (both iOS builds: Assets.car, icon name, privacy manifest lint, plist keys) |
| B8 | iOS mods: a mod's code is not run on a device; covered in full in the B8 detail below | runtime/src/mods.cpp:2212; mod_consent.cpp:17; mod_load_sentence.h | **CI** (mods_tests `load_sentences`) |
| B9 | `NEBULA_METAL_AS_INTEL=1` makes the GPU answer as an Intel Mac would | mtl_context.mm:161 | CI step (run 47808631774: the Intel answer line, 300 frames); **Lab** |
| B10 | A real Wii Remote through IOHIDManager: a DolphinBar, or one paired over Bluetooth where macOS passes output reports. The Wii U Pro is skipped. | platform/apple/wiimote_link_apple.mm:105 | Built; **Lab** (needs the hardware) |

**B3 detail: iOS sound and files.**
- The audio session:
  - runs at 48 kHz with a 10 ms IO buffer;
  - counts the output latency in the queue;
  - is taken back after an interruption ends, at once or on becoming active;
  - reopens the stream on a media services reset;
  - is released while the app is away.
- The microphone holds play-and-record only while it records.
- Picked and opened files are copied inside an NSFileCoordinator, off the main thread.
- The Files folder is scanned on each return to the foreground.

**B5 detail: the Mac host.**
- Text input through NSTextInputClient, including IME composition.
- An Edit menu and File ▸ Close Window.
- On log out, restart or shut down, progress is saved (bounded at 1.5 s) and the app quits. Command-Q asks the game.
- A hidden app is treated as minimised.
- Controllers keep working in the background, and system gestures are off for the game's buttons.
- Launch imports are taken, and the drag check reads only file URLs.

**B7 detail: iOS packaging.**
- An asset catalog compiled by actool, with AppIcon from installer/assets/nebula-ios-1024.png.
- PrivacyInfo.xcprivacy with reasons 35F9.1, CA92.1, E174.1 and C617.1, and no tracking.
- A scene manifest and `CADisableMinimumFrameDurationOnPhone`.

**B8 detail: mods on iOS and the command line.**
- A mod's code is not run on an iOS device (iOS runs only code signed with the app), and the iOS mods page offers only what works there.
- The mods command line works on every non-Windows host.
- Load failures name the cause: a missing signature, or the wrong architecture.

## Workstream C: performance

| WP | What changed | Where | Proof |
|---|---|---|---|
| C1 | Each frame keeps its command buffers and reads `GPUStartTime`/`GPUEndTime` after the fence, so they are never read before completion | renderer_mtl.mm:688 | Built; **Lab** (`benchmark-gpu-times`, `gpu-samples=` in the pacing runs) |
| C2 | MSAA: where the list writes the colour whole first, the scene's last pass resolves without storing its samples (`MTLStoreActionMultisampleResolve`, chosen at the encoder's end with `setColorStoreAction:atIndex:`, as Vulkan does). A pass that loads them turns the store back on for the rest of the run. | renderer_mtl_scene.mm:616; renderer_mtl_draw.mm:945 | Built; **Lab** (`msaa-4x` with the validation layer) |
| C3 | Not changed: see decisions | — | **Lab** measures it (`pacing-vsync-off`) |
| C4 | The thermal state (NSProcessInfo) feeds the frame arbiter as headroom: nominal 0.5, fair 0.8, serious 0.95, critical 1.0. When iOS asks for memory, the app logs how much it may still take (`os_proc_available_memory`). | apple_host.mm:88; perf_hint.cpp; host_main.cpp:7496 | Built; **Lab** |

## Workstream D: the lab kit

- `docs/plan/apple/LAB-VERIFY.sh`:
  - needs no sudo;
  - builds the universal Mac app and the Simulator app (making the tools first if they are missing);
  - runs the unit tests and the game's tests;
  - runs a start under the validation layer, an Intel-caps start and a Rosetta start;
  - runs the benchmark with Beach Bowl screenshots and a blue hint for the water;
  - checks MSAA 4x, MetalFX, HDR, the LOD bias, and VSync on/off pacing (≥ 0.95 within 1 ms);
  - runs the Simulator touch check;
  - writes `summary.txt` with PASS/FAIL/SKIP/LOOK.
- `docs/plan/apple/sim_start_check.sh`: the Simulator start that the Apple workflow runs.

## Decisions taken without the owner (Rule 4)

1. **C3 (VSync-off pacing) is not rewritten blind.**
   - Two earlier rewrites stalled at 10 and 18 fps, and the design in C-performance.md has to be measured on a real display.
   - A CI runner has no display that tears or paces.
   - The present path is unchanged. LAB-VERIFY reports the within-1-ms share (today about 80%) so the next lab visit can decide.
2. **No memoryless MSAA targets.**
   - The scene pass reopens within a frame: native calls, AA, aux passes and draw.post all end it and load it again. A memoryless attachment would lose its contents there.
   - C2's resolve-only store gives the bandwidth gain on the scene's last pass instead.
3. **ITSAppUsesNonExemptEncryption** is added only with `NEBULA_IOS_EXEMPT_ENCRYPTION=1`. It is a legal statement, so it is the owner's to make.
4. **BGContinuedProcessingTask is not used.** The disc import uses `beginBackgroundTaskWithName`. I could not confirm the newer API's exact contract.
5. **Quitting on a system log out, restart or shut down uses NSTerminateNow after a bounded save.** NSTerminateLater would block the host loop, which runs on the main thread.
6. **The gyro is still read once per pump (B5's C4).** `GCMotion.valueChangedHandler` was not added.
7. **Every step of the Apple workflow is strict.** The Intel and Rosetta steps since be72069563 (both passed in run 47808631774); the Simulator step since the commit after run 47829715928, where it passed.
8. **P-302: no Metal object was found held across stage unloads, so nothing in the renderer was changed for it.**
   - The lab's 4.0 to 9.3 GB was resident size, which counts every page of the 4 GB game.pak mapping the game has
     touched, and the validation layer was on.
   - The meter now judges own memory, as the Windows soak does, and the lab's next run decides.
9. **P-391's bias buffer is declared only in Metal's programs.** Vulkan's bound tables have no binding at t18, so a
   shared declaration would fail their pipelines; Direct3D and Vulkan keep their programs unchanged.

## For the lab visit

1. Run:
   ```
   sh docs/plan/apple/LAB-VERIFY.sh -p <game.pak>
   ```
2. Look at:
   - the `beach-bowl-*.png` pictures (shallow water blue to turquoise);
   - `hdr-edr` on an XDR display;
   - the VSync-off share.
3. A real iPhone or iPad is still needed for these:
   - the touch overlay under a finger;
   - audio interruptions;
   - the 120 Hz ProMotion rate;
   - the memory entitlements.
