# Plan C: Metal performance, timing and pacing (lead's audit)

Base: origin/apple/track-b-100pct 743ef0fce. All findings are from reading code at that commit, plus runs today on a Mac Studio (M1 Max, 60 Hz).

## Measured state (runs today)
- VSync on, 60 Hz, title and stage: 100% of frames within 1 ms of their moment, 0 jumps, 0 missed, about 20.5 ms from game step to screen. The only doubled frames are 2–5 in the first seconds after the switch to full screen.
- 4x MSAA: 0 failed pipelines after 3de11c513. Run m5: 97% within 1 ms, 0 jumps.
- Benchmark (bench5, before the texture fix): 516–610 pictures/s at 60 steps/s, Beach Bowl to the end.
- Uncapped, VSync off, full screen: about 300 presents/s with 80% within 1 ms. Each picture goes straight to the display: the presented times spread over the whole refresh, one every 2.8 ms. About half the drawn pictures are held back (9537 in 25 s).
- Pacing unit tests pass on this Mac: frame_schedule_tests (320 simulated rates from 40 to 500 Hz, timed and tearing, three loads), frame_interpolation_tests, frame_phase_tests and touch_overlay_tests.

## WP-C1 (P0): Metal GPU frame timing is starved, so dynamic resolution and the GPU governor are blind
Evidence:
- `renderer_mtl.mm:803-810`: the frame's GPU start and end come only from `addCompletedHandler` blocks on the first and last command buffer.
- `renderer_mtl.mm:693-700`: the slot reads them right after `wait_for_fence_value(frame.fence)` and zeroes them. The shared-event fence is signalled by the GPU before Metal runs the completed handlers on its own thread, so the read nearly always finds 0. Measured: `[present-stats] gpu-samples=1` and `=13` per window of about 300 frames. The benchmark prints "GPU times for 0".
- Consumers starved by this:
  - `frame_gpu_`: the dynamic resolution governor at `renderer_mtl_scene.mm:1018` (`frame_gpu_.scene_ema_ms()`) and the interpolation's GPU EMA (`renderer_mtl.h:106-109, 273`);
  - `pass_times_.add_frame`, which feeds `galaxy::bench::note_gpu_frame` (the benchmark's GPU page);
  - `stats_.gpu_ms` and `gpu_window_`.
- Pass times have the same race: the handlers at `renderer_mtl.mm:643` and `:746` fetch_add, and the slot reads them at `:707`.

Design (a rewrite of the timing path, not a wait loop):
- Per frame slot, keep the command buffers themselves: retain `id<MTLCommandBuffer>` for every buffer committed in the frame, each with its GpuPass, in a small fixed array (at most kGpuPassCount + 4 entries) in the slot struct. Do this where `next_command_buffer(pass)` and `frame.uploads` are created and committed.
- At the slot's turn (after `wait_for_fence_value`), for each retained buffer:
  - if `status == MTLCommandBufferStatusCompleted`, read `GPUStartTime`/`GPUEndTime` directly; these properties are valid once completed;
  - if it is still `Committed` or `Scheduled` (the fence passed, but Metal hasn't marked it yet), call `[buffer waitUntilCompleted]`. This is bounded: the GPU work is already done because the fence passed.
- Frame time = max(GPUEndTime) − min(GPUStartTime). Pass time = the sum, per pass, of (end − start).
- Release the buffers.
- Delete the completed-handler timing blocks and the `gpu_time` / `pass_time` atomics.
- Apple doc: MTLCommandBuffer.GPUStartTime/GPUEndTime ("the host time in seconds when the GPU started/finished"), valid after completion.

Files: `runtime/src/render/mtl/renderer_mtl.mm` (the slot struct ~:100, end_frame ~:790-830, begin_frame ~:690-760, next_command_buffer), `runtime/include/galaxy/render/mtl/renderer_mtl.h` (the slot struct, if declared there).

Acceptance:
- `--diagnostics present-stats` in a 20 s stage run shows gpu-samples equal to about the frames per window, not 1–13.
- `--benchmark 1` prints "GPU times for N" with N equal to about the pictures.
- With `dynamic_resolution=1` and a forced heavy setting (internal_height 2160 plus SSAO), the log shows the resolution moving.

## WP-C2 (P1): MSAA and TBDR on Apple GPUs (P-031): the resolve without storing the samples, and memoryless targets
Evidence:
- `renderer_mtl_scene.mm:452-455`: the scene pass always uses `MTLStoreActionStoreAndMultisampleResolve`. The samples are written to memory every pass end.
- `renderer_mtl.h:267`: `set_scene_color_fresh` is a no-op. Vulkan already drops the store where the scene ends (`renderer_vk.h:367, 533`; `draw_walker.cpp:2674` calls it).
- `mtl_context.mm:148` detects `memoryless`, and nothing uses it. `ms_color`/`ms_depth` are Private textures (`renderer_mtl_scene.mm:276`, `renderer_mtl_fx.mm:159`).

Design:
- Implement `set_scene_color_fresh(bool)` on Metal as Vulkan does: keep the flag. In `scene_pass_descriptor` and at encoder end, set the colour store action to `MTLStoreActionMultisampleResolve` when the pass is the scene's last and nothing loads the samples again. Otherwise keep StoreAndMultisampleResolve.
- Use `setColorStoreAction:atIndex:` at the encoder's end, since the descriptor uses MTLStoreActionUnknown when `store_later` (the deferred store-action pattern the depth already uses, `:445-449`).
- Memoryless: only where the scene is one render pass, with no mid-scene copy or reload of ms_color/ms_depth. Audit `begin_scene_pass_with` callers for re-opened scene passes first (aux passes, screen copies mid-scene). If the scene re-opens, memoryless is impossible; document that and skip it. Apple doc: "Choosing a resource storage mode for Apple GPUs" (memoryless needs load/store DontCare/Clear and MultisampleResolve).

Files: `renderer_mtl_scene.mm`, `renderer_mtl.h`, `renderer_mtl_fx.mm`.

Acceptance:
- 4x MSAA in Beach Bowl gives the same picture (dump pictures before and after; they compare equal or differ only at sample-resolve noise).
- The benchmark's MSAA 4x pictures/s doesn't go down.
- No Metal validation error with MTL_DEBUG_LAYER=1 for 20 s.

## WP-C3 (P1, lead): uncapped/VSync-off pacing on a direct-to-display layer
Findings (measured today, timeline u1):
- With `displaySyncEnabled=NO`, the full-screen layer flips at once (it tears). So `SwapQueue::Tearing` (`renderer_mtl.h:316`) is correct and the content moment = the picture's draw time is the right model.
- The 20% error comes from the hold-back rule (`renderer_mtl.mm`, present: `line = 1` when VSync is off). A picture is drawn, then dropped if one is still out, and the moment of the next is taken before a wait of up to 2 ms.
- Two rewrites tried and measured, both reverted:
  - waiting for the presented handler before taking the moment: 10 fps. The handler of a direct picture comes only as the next replaces it;
  - taking the drawable early with maximumDrawableCount 2: 18 fps, which stalls the same way.
- Next design, to research before coding:
  - for VSync off, keep the CAMetalDisplayLink running only as a clock (its targetTimestamp gives the vblank grid);
  - leave pictures unheld (line = 3, as nextDrawable allows);
  - take each picture's moment as now + EMA(moment → presentedTime), measured per picture from the presented handler;
  - the same constant shift for every picture removes nothing by itself. The gain is from not holding: every drawn picture is shown at the moment it was drawn for.
- To measure: the within-1-ms share and the held-back count. The lead does this one; it is not for a Sonnet agent.

## WP-C4 (P2): an iOS Simulator benchmark run and iOS performance settings
- The iPad Simulator benchmark has never run (the services agent didn't get to it). Script: `/private/tmp/claude-294054/s/352689132164/scratchpad/mybench.sh`.
- Acceptance: 15 stages complete, no "UploadRing … exhausted", no "device lost".
- The Simulator GPU isn't a device GPU, so its numbers are only a functional check.

## Not in scope / proven only by tests
- 120/144 Hz and ProMotion: no high-refresh panel here. Proven by frame_schedule_tests (320 rates). The display link asks for the display's fastest rate when in-between pictures fill it (`set_display_fills`, P-034).
- Intel Macs: there is no Intel Mac here. The universal build and a Rosetta start were verified by the services agent.
