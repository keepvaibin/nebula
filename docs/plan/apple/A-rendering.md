# A — Metal rendering: audit and overhaul plan (phase 1, cut short by the user's time)

Base: origin/apple/track-b-100pct 743ef0fce. Nothing committed. Diagnostic build: ~/nebula-work/build-A (it holds the
diagnostic edits; rebuild before using it for anything else). Diagnostic patch kept at
/private/tmp/claude-294054/s/352689132164/scratchpad/plan/diag.patch (the worktree is reverted).
Run script for build-A: /private/tmp/claude-294054/s/352689132164/scratchpad/plan/runA.sh (the same as gfx/run.sh, but for build-A and gfxA-<name> dirs).

Labels: **[RUN]** checked by running the game, **[READ]** checked by reading code, **[INF]** inferred.

---------------------------------------------------------------------------------------------------------------------
## 1. PRIORITY 1: Beach Bowl shallow water has no blue tint

### 1.1 What is settled

1. **The OceanBowl is not the water at the spawn. The game itself clips it there, on every renderer. [RUN]**
   Diagnostic log in `OceanBowl::movement` (run gfxA-diag1, `--diagnostics scene-loads`):
   ```
   [bowl-diag] オーシャンボウル clipped=1 camInWater=0 dist=28254 radius=7200 pos=(0 -854 0) player=(-24577 9540 9286) validDraw=1
   ```
   - `mIsClipped` is set when the player is more than `sClippingDistance (1000) + mRadius (7200)` from the bowl
     (native/petari/src/Game/Map/OceanBowl.cpp, `movement()`). The bowl sits at the galaxy's centre (0,-854,0); the spawn
     island is 28,000 units away.
   - So the previous agent's result is correct: the bowl's solid-colour test drew nothing at the spawn. But the causes it
     suspected (depth test, mask discard, cGameCamera viewport, screen copy) are **not** the cause there. Rule them out
     for the spawn.
   - Even where the bowl draws, it cannot make sand blue. Its colour is `pattern + ring + screen * (200,230,210)/255`,
     which matches the original GX TEV exactly (checked against the original decomp in git `cec16c113`:
     OceanBowl.cpp `loadMaterial`, stages 0-3, `GX_TEV_COMP_R8_EQ`, `C1 * TEXC + CPREV`) **[READ]**. That tint is
     mint, not blue, and it is the khaki-green look in the user's screenshot.

2. **The water at the spawn is the planet's "Water" sub-model, a J3D model. [RUN]**
   - Log in `createSubModel` (native/petari/src/Game/Util/LiveActorUtil.cpp):
     `[submodel-diag] heavenlybeachplanetWater buffer 8`. Buffer 8 is `DrawBufferType_MapObj`, created by
     `MR::createWaterModel` from `PlanetMap::init`.
   - There is no Indirect sub-model for this planet, so the scene copy is not involved.
   - This model draws through the generated TEV programs (runtime/src/render/programs/p*.hlsl), not
     ocean_bowl.hlsl. The blue must come from its material: a TEV colour or konst register, the material or ambient
     colour, a register animation (BRK, started by `MR::tryStartAllAnim(parts, "heavenlybeachplanetWater")`), a
     texture, or vertex colour.

3. **Evidence that the Water model draws, but without its colour. [INF, from pictures]**
   - The ripple lines near Mario are present in today's Metal picture. They are absent in the user's earlier
     screenshot (17:18, "texture views not resident": black penguins, sea flat dark blue), where the spawn showed
     plain sand.
   - That points to the colour term, not the geometry.
   - The far sea, which is blue on Metal, is either another material of the same model or another model **[INF]**.

### 1.2 Leading hypotheses, in order (not yet proven)

- **H1. The Water material's colour register or konst values do not reach the pixel stage on Metal.** Candidates:
  - The BRK-animated register rows (the game's per-frame material rows) are written but not read by Metal's pixel
    program. Check the binding of `MaterialPixel : register(b2)`, the `m[]` rows, in Metal's buffer slots for the
    generated programs.
  - Or a row offset or alignment differs on Metal (Metal needs 256-byte offsets for `setFragmentBuffer:offset:` on
    some GPUs; Apple GPUs need 4 bytes for constant buffers, but argument-buffer layouts differ).
  - This is the most likely class, because only the colour is missing.
- **H2. The vertex colour, or a COLOR0 alpha that carries the blue, is decoded or bound differently on Metal.**
  Check the vertex descriptor in `Pipelines::build` (runtime/src/render/mtl/pipelines_mtl.mm, around lines 405-460,
  the `add(...)` lambda and the "stream of zeros" fallback). An input that is not in the list falls back to zeros, which
  would remove a vertex-colour tint.
- **H3. A texture format that carries the tint (e.g. an IA4, IA8 or RGB5A3 tint map) reads wrongly on Metal.**
  Swizzles are set only for R8 and Rg8 (texture_backend_mtl.mm:336-344).
- **H4. The material's blend or alpha state is wrong for this one draw** (destination-alpha factors:
  `no_destination_alpha` makes destination alpha read as one in the scene). This is shared with Vulkan, so it is less
  likely **[READ: the mapping is line-for-line equal]**.

### 1.3 Next steps to close it (WP-A1a, about 1 hour, one run each, no loops)

1. **Name the Water model's programs.** In `MaterialDraw::pipelineOf` (native/petari/src/Game/Render/Material.cpp:826),
   add a temporary log of `pMaterial->mData->getMaterialName(pMaterial->mIndex)`, `desc.vertex`, `desc.pixel` and
   `desc.state`.
   - Filter it to the Water model: log when `mData` is the model whose resource name is "heavenlybeachplanetWater".
     ModelData has `setResourceName`; add a getter, or compare the pointer to
     `MR::getJ3DModelData(partsModel)` captured in `createSubModel`.
   - One run gives the pixel program hash. Open `runtime/src/render/programs/p<hash>.hlsl` and read which inputs make
     the colour: `m[n]` rows, `i.color`, textures.
2. **Compare the rows.** Run with `--diagnostics material-rows`, which compares the cooked rows with the game's rows
   for each loaded model (docs/using-nebula/diagnostics.md). That shows whether the Water material's register rows
   differ.
3. **Prove H1 or H2 in one shader run.** Patch only that program's HLSL (keep every varying read; return the suspect
   term). For example, return `float4(m[k].rgb, 1)` for the register row, or `float4(i.color.rgb, 1)` for the vertex
   colour.
   - Rebuild with `platform/apple/build_macos.sh -w ~/nebula-work/build-A` (incremental, about 40 s for game files;
     programs rebuild about 6 min).
   - One run, picture at frame ≥1500. Use `NEB_PIC_FROM=1500 NEB_QUIT_AT=1560`: frame 1300 was still black in
     gfxA-diag1.
   - If the term shows blue, the bug is downstream (blend). If it shows white or black, the bug is the binding.
4. **Fix at the root:**
   - If H1, fix Metal's binding of the program's material rows (renderer_mtl_draw.mm and encoder_mtl.mm: the buffer
     slot and offset for b2 in pixel programs, and the SPIRV-Cross resource binding in
     runtime/src/render/mtl/shader_msl.cpp, `add_discrete_descriptor_set` and the device address space for sets 1-2).
   - If H2, fix the vertex descriptor.
   - Rewrite the binding so pixel and vertex material rows use one shared, checked table. No special case for the
     material.
5. **Acceptance.** The Beach Bowl spawn picture at frame 1500 (Metal, 1280x720) shows the shallow water tinted blue to
   turquoise over the sand, as on Vulkan. A Windows or Android Vulkan picture of `HeavenlyBeachGalaxy 1` at the same
   step is the reference; ask the user for one, because none is in the repo or on this Mac. `[loss]
   draws-no-material=0`.

Don't spend more time on the OceanBowl (depth, mask, screen copy) for this symptom.

---------------------------------------------------------------------------------------------------------------------
## 2. PRIORITY 2: Metal graphics features against Vulkan

Sources: two read-only code audits (sub-agents) plus my own checks. Metal's programs are the same SPIR-V as
Vulkan's, converted at build time (platform/apple/tools/programs_msl.cpp:97-102), so the shader maths is shared.
Only pipeline, sampler, encoder and present state can differ **[READ]**.

| Feature | Status on Metal | Evidence |
|---|---|---|
| Per-pixel lighting | complete | `NEBULA_OPTION_PIXEL_LIT` (native/host/host_main.cpp:3828), core pipelines (render_core.cpp:2098,2358,2375); same `program_variant` (mtl/pipelines_mtl.mm:389 vs core/pipelines_vk.cpp:376) [READ] |
| Enhanced lighting | complete | `view_flags` bit 1 (core/draw_walker.cpp:2394, program_lit.hlsli:24); wide variant (render_core.cpp:2366, mtl/pipelines_mtl.mm:497) [READ]. No fast-link on Metal (`build_fast` returns null, pipelines_mtl.mm:383), so a lighting toggle has longer pop-in [INF] |
| Anisotropic filtering | complete | mtl/renderer_mtl_draw.mm:58-111 vs vk/renderer_vk_frame.cpp:2727-2781 [READ] |
| **Texture LOD bias** | **partial** | renderer_mtl_draw.mm:97-102 sets `lodBias` by key-value coding when the descriptor responds. The SDK says `lodBias API_AVAILABLE(macos(26.0), ios(26.0))` (MTLSampler.h:204) [READ]. On macOS < 26 / iOS < 26 the settings bias and per-texture bias may be dropped silently [INF]. This Mac runs 26.6.2, so it works here |
| Curved surfaces | complete | refined at cook, shared walker (core/draw_walker.cpp:2105-2143) [READ] |
| Shadows (stencil volumes) | complete | shared `core::stencil_state`; Metal pipelines_mtl.mm:330-357 equals pipelines_vk.cpp:489-512; D32S8 [READ]. No shadow maps on any renderer |
| Fog | complete | shared SPIR-V; `pos.w` via `setDxPositionW` [READ]. Range adjust exists on no renderer |
| Depth / reversed Z / clip | complete | compare table pipelines_mtl.mm:312 equals vk; clear 0 = far; D3D clip space, no flip. Metal `MTLDepthClipModeClip` vs Vulkan clamp+clip: no game program writes depth, so no difference [READ/INF] |
| Blend | complete | pipelines_mtl.mm:460-489 equals pipelines_vk.cpp:514-538 [READ] |
| MetalFX spatial | complete | post_process_mtl.mm:561-577, 627 [READ]; earlier captures: no corruption [RUN, earlier agents] |
| **MetalFX temporal** | **partial** | the reactive mask is written (`reactive_scene_`, renderer_mtl_draw.mm:718) but `MetalFxTemporal::evaluate` (metalfx_mtl.mm:170-222) never sets `reactiveMaskTexture` (SDK 14.4+/17.4+) [READ]. Result: more ghosting on particles, and a wasted render target |
| FSR 1 (EASU+RCAS), sharpening | complete | post_process_mtl.mm:528-625 [READ] |
| SGSR 2 | complete | sgsr2_mtl.mm mirrors vk [READ]. settings_table.tsv:32 says "Metal 0,1,6", but 5 also runs (fix the doc) |
| Render scale / dynamic resolution | complete | renderer_mtl_scene.mm:383-430, 969-1034; MetalFX `inputContentWidth` follows the rectangle (metalfx_mtl.mm:203) [READ] |
| FXAA / SMAA | complete | renderer_mtl_fx.mm:23-46, post_process_mtl.mm:400-526, lookup textures 677-706 [READ] |
| MSAA | complete | renderer_mtl_scene.mm:324-363, 454 [READ] |
| Temporal AA (standalone) | missing on every renderer | `caps.taa` off on Metal and Vulkan (renderer_mtl.mm:284). Only through temporal upscalers |
| Frame interpolation (Nebula's own) | complete | renderer_mtl_draw.mm:911-918 equals vk [READ]. FSR3/DLSS FG are not on Metal by design; `MTLFXFrameInterpolator` (macOS 26) is unused (optional) |
| Game bloom | complete | renderer_mtl_fx.mm:70-140 [READ] |
| Depth of field | complete (game material dof_final, shared) | [INF] |
| **Mod post programs (draw.post)** | **missing** | `record_mod_post` is empty (runtime/include/galaxy/render/mtl/renderer_mtl.h:217-219); no compiler installed [READ] |
| Post off | complete | renderer_mtl.mm:157-177, 1230-1240 [READ] |
| Ambient occlusion / SSAO | complete | renderer_mtl_fx.mm:50-66, ambient_occlusion_mtl.mm [READ]. No GPU stage markers (timing only) |
| **HDR output** | **missing** | `wants_hdr()` returns false (renderer_mtl.mm:298-300, I checked); `caps.hdr_output` off (renderer_mtl.mm:282); no EDR or PQ layer; empty `PostOutput{}` (post_process_mtl.mm:664-675) [READ] |
| 10-bit output | macOS: BGR10A2 always; iOS: BGRA8 | caps reason "Metal's layer is 10 bits always" (renderer_mtl.mm:283) is wrong on iOS [READ] |
| HUD resolution | complete | renderer_mtl_draw.mm:865 equals vk [READ] |
| SPIRV-Cross options | OK, but fragile | `without_fused_projection` text patch (shader_msl.cpp:30-63) and a SPIR-V word patch would fail silently after a SPIRV-Cross update [READ] |

The earlier "no corruption" sweeps (~/nebula-work/gfx-s-*) only prove stability. They do not prove that the LOD bias
(below 26) or the MetalFX reactive mask apply, and they cannot show HDR or draw.post, which do not exist on Metal.

---------------------------------------------------------------------------------------------------------------------
## 3. Work packages (independent files where possible)

**WP-A1: Beach Bowl Water material colour (P1).**
- Files: native/petari/src/Game/Render/Material.cpp (temporary diagnostic only), then the real fix in
  runtime/src/render/mtl/{renderer_mtl_draw.mm, encoder_mtl.mm, shader_msl.cpp, pipelines_mtl.mm} depending on
  H1 or H2.
- Steps: §1.3. Acceptance: §1.3 (5).
- Dependencies: none.
- Owner: one agent. It must not touch the files of WP-A3 to WP-A6 except shader_msl.cpp; coordinate with WP-A7 if both
  need it.

**WP-A2: Metal frame capture switch (diagnosis tool).**
- Files: new runtime/src/render/mtl/gpu_capture_mtl.mm, plus a hook in renderer_mtl.mm (frame begin/end) and
  platform/apple/metal.cmake.
- Change: env `NEBULA_MTL_CAPTURE_FRAME=N` (and `NEBULA_MTL_CAPTURE_PATH`). Use
  `MTLCaptureManager.sharedCaptureManager`, `MTLCaptureDescriptor` with `destination = MTLCaptureDestinationGPUTraceDocument`
  and `captureObject = queue`, start at frame N and stop after one present. The run needs `MTL_CAPTURE_ENABLED=1`.
- Acceptance: a `.gputrace` is written and opens in Xcode. Log line `[metal] capture written <path>`.
- Dependencies: none. Lets WP-A1 inspect the Water draw's bound buffers directly.

**WP-A3: LOD bias on every OS.**
- Files: runtime/src/render/mtl/renderer_mtl_draw.mm (`sampler_for`), core/draw_walker.cpp:825 (an optional hook,
  shared but backend-neutral).
- Change: `if (@available(macOS 26, iOS 26, *)) descriptor.lodBias = bias;`. Otherwise fold the settings bias into
  `rows.map_bias[0]` through `extra_scene_mip_bias()`, a hook only Metal returns non-zero from. Log once
  `[samplers] lod bias: sampler|program`. Clamp to [-16, 15.99].
- Acceptance: the log line appears. On macOS ≤15 or iOS ≤18, `texture_lod_bias=8` is visibly blurrier than 0.

**WP-A4: MetalFX temporal reads the reactive mask.**
- Files: runtime/src/render/mtl/metalfx_mtl.mm, runtime/include/galaxy/render/mtl/temporal_upscaler_mtl.h,
  renderer_mtl_draw.mm:718 (`motion_pass_only`).
- Change: under `@available(macOS 14.4, iOS 17.4, *)`, set `reactiveMaskTextureEnabled=YES` and the format R8Unorm,
  then set `scaler.reactiveMaskTexture` in `evaluate`. Add `reads_reactive()`, and stop writing the mask when it is
  false.
- Acceptance: `[Renderer] MetalFX temporal … reactive=1`. A before/after capture of particles in a pan shows less
  ghosting.

**WP-A5: HDR/EDR output on Metal (phase 1: HDR10 PQ container).**
- Files: runtime/src/render/mtl/renderer_mtl.mm (`wants_hdr`, `read_display_hdr`, `configure_layer`, caps),
  platform/apple/host_window_apple.mm (EDR headroom), post_process_mtl.mm (pass `hdr_output_` to the final write).
- Change: as in Vulkan's renderer_vk.cpp:1390-1453. Use `kCGColorSpaceITUR_2100_PQ`,
  `wantsExtendedDynamicRangeContent`, `CAEDRMetadata HDR10MetadataWithMinLuminance:maxLuminance:opticalOutputScale:`,
  and BGR10A2 on iOS too.
- Acceptance: `[metal] layer … PQ edr=1`; the HDR row appears on an XDR display; the capture's present writes PQ white
  ≈0.508 at paper_white=100.
- Phase 2 (separate WP later): float scene and 2D layer.

**WP-A6: draw.post (mod post programs) on Metal.**
- Files: new runtime/src/render/mtl/mod_post_mtl.mm; renderer_mtl.h:217 (declaration only); a
  `set_mod_post_compiler` call in renderer_mtl.mm init using mod_shader_compile_mtl.cpp.
- Port: vk/mod_post_vk.cpp.
- Acceptance: a test mod that inverts the scene inverts it on Metal. tests/mods/world/2481-post gets a metal reference.

**WP-A7: SPIRV-Cross patch guard.**
- Files: platform/apple/tools/programs_msl.cpp, runtime/include/galaxy/render/mtl/shader_msl.h (`kMslRevision`).
- Change: fail the build if any converted program still holds the unpatched fused-projection text, or if a
  `with_runtime_arrays` patch did not apply.
- Acceptance: the build prints the check. An MSAA 4x run logs no `[pipelines] create failed`.

**WP-A8: Small truth fixes.**
- Files: renderer_mtl.mm:283 (10-bit caps reason per platform), runtime/src/ui/settings_table.tsv:32 and :54
  (upscalers 0,1,5,6; LOD bias is read by every renderer), and AO GPU stage markers in ambient_occlusion_mtl.mm.
- Acceptance: the settings page text matches what is supported; `gpu-passes` lists the AoDistance through AoUpsample
  times.

Parallelism: WP-A2 to WP-A8 touch separate files. WP-A1 may touch shader_msl.cpp or pipelines_mtl.mm, so run it first or
alone on those files.

---------------------------------------------------------------------------------------------------------------------
## 4. Not done (time ran out)
- No Vulkan reference picture of the spawn: none in the repo, and no Windows machine here.
- The Water model's material program is not yet identified (§1.3 step 1 is ready to run).
- The diagnostic picture at frame 1300 was still black (stage not shown yet). Use frame ≥1500.
