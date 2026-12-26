---
title: 'Nebula v2.0.0: Everything That Changed'
date: 2026-12-25
summary: The unabridged detailing of everything that was built, rewritten, and solved between Nebula v1.0.2 and v2.0.0.
author: keepvaibin
chapters: true
image: cover.jpg
---

Hey everyone! Nebula v2.0.0 is finally out!

Before I get into the massive wall of text below, a quick thank you to everyone who stuck around through me repetitively delaying the project's release date, tested the beta, reported bugs, starred the repo, or left a tip on [keepvaibin.com/donate](https://keepvaibin.com/donate). As always, Nebula is completely open to the public and free, and no features or extras will ever be blocked behind a paywall. Any tips you can afford to give are always optional, though they definitely help subsidize my Taco Bell addiction and the hardware/certs needed to test all of this. If you have questions, run into an issue, or just want to hang out with our community, come join the [official Nebula Discord](https://discord.gg/2fJEdhAw2f)!

If you read my earlier posts about [v2](../nebula-v2/) and the [v2 beta](../nebula-v2-beta/), you already know parts of this story. What I wanted to write here though is a catch-all blog post that covers pretty much everything that changed between **v1.0.2** and **v2.0.0** and why each system was built the way it was and the genuinely awful bugs I had to hunt down to make it all hold together. Idk why, but documenting the whole mess feels like a nice piece of history to keep after spending six straight months on this project.

*(Note: I'm keeping **LumaCore and LumaLink v1.0.1** in its own dedicated deep-dive post right next to this one, because the modding engine alone turned into a second project big enough to fill a small book. If you're here specifically for LumaScript, `.luma` mods, and LumaLink, head over to the [LumaLink post](../lumalink-v1/)!)*

Because this post is legitimately long, I split it into six chapters. Feel free to read straight through or jump to whatever part you care about most.

### Chapters

- [Chapter 1: Why v1 Wasn't Enough (and Killing Every Last Piece of the Wii)](#chapter-1-why-v1-wasnt-enough-and-killing-every-last-piece-of-the-wii)
- [Chapter 2: The Renderer Rewrite, Display, High Refresh Rates, and GPU Recovery](#chapter-2-the-renderer-rewrite-display-high-refresh-rates-and-gpu-recovery)
- [Chapter 3: Real-Time Ray Tracing, Physical Water, Material Cooking, and the Denoiser](#chapter-3-real-time-ray-tracing-physical-water-material-cooking-and-the-denoiser)
- [Chapter 4: Native Audio, Controllers, and Co-Star Mode](#chapter-4-native-audio-controllers-and-co-star-mode)
- [Chapter 5: Cross-Platform War Stories, the Built-in Benchmark, and Quality of Life](#chapter-5-cross-platform-war-stories-the-built-in-benchmark-and-quality-of-life)
- [Chapter 6: What's Next](#chapter-6-whats-next)

---

## Chapter 1: Why v1 Wasn't Enough (and Killing Every Last Piece of the Wii)

To understand how much changed in v2.0.0, it helps to look back at where v1.0.2 started.

Nebula v1, like most other recomp projects, was a **static recompilation**. It took Super Mario Galaxy's PowerPC machine code and translated it instruction by instruction into C++, which meant Setup had to download a full compiler and build the game locally on your Windows PC. It worked and I was genuinely proud of getting it out the door, especially as a Windows-only project (since supporting other platforms with a static recomp means either writing your own recompiler or maintaining one for every target). The catch was that under the hood, the game still thought it was running on a Wii. You were still trapped inside 88 MB of emulated/translated RAM, a fixed-function graphics chip, a spinning disc drive, a Wii DSP, and a single Wii Remote.

For v2, I decided to move Nebula over to SMGCommunity's [**Petari**](https://github.com/SMGCommunity/Petari) decompilation. When I started v1 in June, Petari was only about 43% done. By the time I realized v1's performance floor was way too high and I needed real room to optimize the engine, Petari hit 100% code decompilation! That changed everything. Instead of translating machine code on every player's computer, I could compile Super Mario Galaxy's actual C++ logic natively for Windows, Linux, macOS, Android, and iOS ahead of time, and Setup only has to read your disc image once to prepare the game data.

I KNOW a lot of people (not naming names, we all know who) joked early on that calling Nebula "a decompiled native port" sounded like buzzwords, and honestly if they had spent a minute reading why I called it that, most of those jokes would've fallen flat. Petari's goal is reverse-engineering accuracy—its code is intentionally faithful to what Nintendo wrote *for a Wii*. The moment I got Petari running and started profiling where CPU and GPU time were actually going, it became obvious that native C++ code alone doesn't make a native game. Every single subsystem wrapped around the game logic was still fighting 2007 console constraints.

So, being a completely normal person, I went through the entire engine subsystem by subsystem and replaced every last console-era layer with a native one. By the time I ran the whole-tree console-free audit for v2.0.0, there were literally **zero** remaining runtime references to Wii libraries: no `GX`, `GD`, `VI`, `DVD`, `NAND`, `PAD`, `WPAD`, `KPAD`, `AX`, `J3D`, `JKR`, `JUT`, `JAI`, `JAS`, `JPA`, `JGeometry`/`JMath`/`JSupport`/`JGadget`/`JStage`/`JDrama`/`JStudio`, `nw4r`, or Wii `MEM1`/`MEM2` heaps anywhere in the running game.

### Native Asset Cooking (`game.pak`, Store v67) and Arenas

Getting rid of Wii middleware started with how the game loads everything. On the Wii, Galaxy streamed compressed archives off a disc drive through a dedicated loader thread, request queues, and preload lists, unpacking big-endian structures into fixed heaps on the fly. In v2, Setup reads your legally obtained disc image once (`ISO`, `RVZ`, `WIA`, `WBFS`, `CISO`, `GCZ`, or an extracted folder) and cooks the entire game into a single little-endian, memory-mapped native archive (`game.pak`, Store Version 67). It has a compact 64-byte header, 64-bit offsets, and a sorted FNV-1a 64-bit hash table so asset lookups are instant.

Every asset class is cooked into a flat native layout ahead of time: models with GPU skinning and dual-quaternion envelopes, data tables (`NTBL`), localized messages (`NMSG`), signed-distance-field fonts (`NFNT`), UI layouts and animations (`NLYT`/`NLAN`/`NTPL`), movies (`NMOV`), particles, and sound banks. That means zero mid-play decompression stutters. I also kept tightening the cooker itself right up through release: retiring old baked sky/light-probe data cut the installed `game.pak` size from **5.26 GB down to ~4.27 GB**, and rewriting the water/lava fluid cooker dropped that step during Setup from **155 seconds down to 2 seconds**.

Underneath, the Wii's fixed `MEM1`/`MEM2` heaps were ripped out and replaced with per-scene arenas (`NebulaArena`) that free an entire stage in one shot when a scene ends. Fixed console caps on coins, Star Bits, collision hits, and actor arrays—limits that used to crash or clip bigger mods—were moved onto growable containers (`MR::Vector` / `InlineArray`). The Wii's particle engine (`JPA`), Mii face library (`RVLFaceLib`), and movie player were all rewritten natively too, so Mii faces render on the GPU directly from their parts and movies decode on a dedicated thread all the way up to 4K 120 FPS HDR10 replacement cutscenes.

### Keeping Gameplay Identical Across CPUs

The one rule I refused to compromise on was that Super Mario Galaxy still had to feel like Super Mario Galaxy. Mario's physics, gravity, enemies, RNG, and the fixed 60 Hz simulation step were left completely intact. To make sure a jump or planet orbit behaves identically on an x86-64 desktop PC, an Apple Silicon Mac, and an ARM64 Android phone, Nebula uses its own deterministic `native/math` library with fused multiply-add (FMA) contraction disabled—and the build literally refuses to compile if game code accidentally calls an OS `libm` trig function.

I definitely threw away weeks of earlier work doing this tear-down. Plenty of features I had already built on top of the old GX path got deleted because the new architecture didn't need them anymore. Looking back, though, ripping all of that out is the only reason anything in the rest of this post works at all.

---

## Chapter 2: The Renderer Rewrite, Display, High Refresh Rates, and GPU Recovery

The single biggest architectural shift in Nebula v2 is how frames actually get from the game to your GPU.

### Killing GX, the FIFO, and Two-Frame GPU Stalls

On the Wii, the game talked to the graphics chip through **GX** by stuffing a raw stream of register commands into a **FIFO** (first in, first out) buffer: load a matrix into slot 4, set a TEV combiner register, push packed vertex bytes, draw. When Nebula first booted on Petari, the game was still packing every frame into that Wii command stream, and then Nebula was immediately unpacking and decoding the entire stream on the PC side just to figure out what Direct3D or Vulkan was supposed to draw. Roughly **70% of the material data** sent every frame was just repeating state I already had, alongside hundreds of no-draw matrix slot loads and alpha-channel screen copies used to fake shadows because the Wii didn't have a stencil buffer.

In v2.0.0, GX and the FIFO are completely gone. Every 60 Hz simulation step, the game builds a **Frame List** (`NebulaFrameList`)—real structured objects describing every mesh, material, joint pose, transform, light setup, camera, and pass—and hands it to the render thread by swapping a single pointer. One shared draw-list walker (`draw_walker.cpp`) drives all four graphics backends (**Direct3D 12, Direct3D 11, Vulkan, and Metal**). That single decision paid off over and over: when I fix a draw bug or add an optimization in the walker, all four backends get it at the same time instead of maintaining four separate ports.

Once the new renderer was up and running, profiling caught one of the sneakiest console habits still buried in the game: the Wii constantly peeked back at its own rendered depth buffer to ask how far away the surface under the star pointer was, check depth behind talk balloons, and test whether the sun was blocked for lens flares. On a modern PC GPU, a mid-frame CPU readback stalls the pipeline by roughly two frames. Measurements showed the game thread was spending about **one-sixth of its entire frame time** just sitting around waiting for depth answers—and worse, the results varied depending on your resolution, aspect ratio, or GPU! In v2, all of those readbacks are gone: the star pointer raycasts directly against stage collision geometry, sun lens flare occlusion runs right on the GPU while it draws, and talk balloons don't touch the framebuffer at all.

Having real objects instead of a register stream let us clean up a pile of other 2007 compromises too. Real hardware stencil buffers replaced the Wii's alpha-channel shadow tricks. Everything blends at **10 bits per channel internally** instead of 8 bits, eliminating sky banding without fake deband hacks (plus optional 10-bit SDR output on D3D12/Vulkan, always on for Metal). And instead of emulating Wii TEV register combos on the fly, every material shader—**2,401 cooked GPU programs** (**1,965 pixel shaders and 436 vertex shaders**, plus **38 late-registered edge cases** like mission select, credits, swimming fish, RT light marks, and window flares)—is compiled ahead of time and cached on disk. Early in the beta, first-time play could still stutter if a draw beat background pipeline workers, so I removed synchronous mid-frame pipeline compilation from the render thread completely and gated stage loads so pipelines finish cleanly behind the loading screen.

![Space Junk Galaxy: Mario on a metal platform, with glass bubbles, blue Star Chips and a bright sun in a starry sky](space-junk.webp 'Space Junk Galaxy with ray tracing on.')

*(All of this optimization wasn't just cosmetic either: at native 4K with RT off on an RTX 5090, average performance more than doubled during v2 development—jumping from **1,150 FPS average / 468 1% low** earlier in December to **2,447 FPS average / 941 1% low**!)*

### Resolution, Upscaling, HDR, and High Refresh Rates

Once the renderer tracked every object's real identity and motion from frame to frame, modern display features stopped feeling bolted on.

Resolution is split into two independent settings: **Internal Resolution** (`Native`, or any fixed target from `480p` all the way up to `4320p` / 8K) and **Render Scale** (`33%` to `100%` with an upscaler, or up to `200%` supersampling without one). Menus, HUD elements, and distance-field fonts always render cleanly at your full output resolution no matter what internal scale you pick.

Depending on your hardware and OS, you get the full spread of upscalers: **DLSS** (Windows D3D12/Vulkan on NVIDIA RTX via a one-time opt-in Streamline download, plus **DLAA** at 100% scale), **FSR 1** (every platform and renderer), **FSR 3** (Windows D3D12/Vulkan, Linux Vulkan, Android Vulkan), **XeSS** (Windows D3D12/Vulkan), **SGSR 2** (Vulkan & Metal), and **MetalFX** (macOS/iOS Metal, temporal with reactive mask), all with configurable sharpening (`0–100%`).

You can switch between three Look presets—`Original` for the classic Wii look, `Enhanced` for per-pixel lighting, upgraded materials, and snow height fields, or `Ray Traced` on Direct3D 12, Vulkan, and macOS Metal—and pair them with **MSAA** (up to 8× on `Original` without temporal upscaling), **SMAA** (`Low` through `Ultra`), **FXAA**, **SSAO** or **GTAO** ambient occlusion, **Curved Surfaces** GPU outline smoothing/tessellation (on by default), anisotropic filtering up to `16×`, **Bloom** from `0–200%` (at `0%`, both bloom passes and bloom-only objects are skipped completely for free speed), **Dynamic Resolution**, a **Far Scenery Governor**, and a one-click **Performance preset** for low-end machines (plus automatic first-launch resolution fitting). Aspect ratios cover `Auto` plus `4:3`, `3:2`, `16:10`, `16:9`, `21:9`, `32:9`, and `48:9` super-ultrawide, with separate **HUD Shape** (`Match`, `16:9`, `21:9`), **HUD Size** (`70–160%`), and **HUD Margin** controls.

**HDR10** got real attention too: instead of guessing at static grey squares, Nebula's HDR calibration screen puts Mario inside a live stage so you can tune paper white (`80–500 nits`), peak brightness, and black floor by eye. And if you want custom assets, Dolphin-format texture packs (`On`, `Preload`, or `Dump textures` with a configurable VRAM budget) and hardware-decoded replacement cutscenes (`MP4`, `MKV`, `WebM`, audio-locked up to 4K 120 FPS HDR10) work right out of the box.

Because Super Mario Galaxy's simulation has to stay at 60 steps per second (speeding up the tick rate breaks jumps, timers, physics, and animations), the render thread keeps both the current Frame List and the previous one. **Native Frame Interpolation** smoothly blends object transforms, camera motion, and skeletal poses (using dual-quaternion / quaternion blending) in between simulation steps up to 120, 144, 240 Hz, or uncapped. On supported GPUs, you also get **DLSS Frame Generation**, **FSR Frame Generation** (on 119 Hz+ displays), and **NVIDIA Reflex** (`Off`, `On`, `Boost`).

### Surviving GPU Driver Resets

One piece of unglamorous engine engineering I'm weirdly proud of is **GPU device-loss recovery**. If your graphics driver crashes or resets mid-game, most ports just exit to desktop and you lose your progress. Early in testing, I hit two nasty bugs when simulating GPU resets:

First, whenever **DLSS Ray Reconstruction** was loaded and a GPU reset happened twice in one session, **100% of runs crashed** (`0xC0000005` on D3D12, `0xC0000409` on Vulkan). Tracing it down revealed a teardown race: the game thread sent a Reflex/PCL input marker right after `slShutdown` on the render thread had unloaded the Streamline plugin, while `nvngx_dlssg.dll` outlived shutdown still holding pointers into `sl.common.dll`. Fixing it required a strict ordered teardown (`streamline_teardown.h`), pinning `sl.common.dll` addresses, and locking out new queries the moment teardown begins—turning 0/12 into **12/12 clean dual-reset runs**.

Second, under 100% CPU load, device recovery was stalling for **1–5 seconds on Vulkan** and up to **40 seconds on Direct3D 12** because low-priority background pipeline workers were starving while holding driver/loader locks, and `vkCreateGraphicsPipelines` blocked shutdown. Adding a pre-spawned priority-booster thread (`restore_threads.h`), cleanly abandoning wedged pipeline workers (`pipeline_crew.h`), and deferring old Vulkan device destruction by 1.5 seconds on Windows cut worst-case recovery from those simulated resets all the way down to **185–295 ms on D3D12** and **514–594 ms on Vulkan**. A graphics card that genuinely hangs is slower, because Windows and the driver first need several seconds to give up on it: in the real hangs I caught during final testing on D3D12, the picture stood still for **10 to 18 seconds**, and then the game carried on without losing progress.

---

## Chapter 3: Real-Time Ray Tracing, Physical Water, Material Cooking, and the Denoiser

This is easily the part of v2.0.0 that took the most time, broke my brain the most times, and ended up being my favorite feature in the entire release. Since I was a kid, I really, REALLY liked Super Mario Galaxy. Whether I was playing on the original Wii or 3D All-Stars on Switch, I'd always wonder what the game would look like with modern physically based lighting, real reflections, and real ocean waves. When I started Nebula, I told myself that if I ever shipped it, I was putting real ray tracing in the game no matter what it took.

### What's Actually Being Traced

Nebula v2 ships an optional, real-time hardware ray tracing pipeline built on inline ray queries—**DXR 1.1** on Windows Direct3D 12, **`VK_KHR_ray_query`** on Windows and Linux Vulkan, and **Apple Metal ray tracing** on macOS 14+. It's off by default and costs zero overhead on non-RT GPUs, and its shaders warm in the background and cache on disk.

```compare
off: /compare/observatory-off.webp
on: /compare/observatory-on.webp
off-alt: The Engine Room of the Comet Observatory with ray tracing off: Mario stands between two star lamps in front of the pale engine dome.
on-alt: The same view with ray tracing on: the dome mirrors its surroundings and the two star lamps light the floor around them.
label: Compare ray tracing off and on in the Comet Observatory
caption: The Comet Observatory's Engine Room, ray tracing off and on.
```

When you switch Look to `Ray Traced`, Nebula replaces the lighting and surface pipeline across six independently tunable categories (`Low`, `Medium`, `High`, `Ultra`, or `Custom`, where tweaking any single setting switches to Custom while preserving your other levels):

![Nebula's Graphics settings: Visual style Ray traced, Ray tracing preset High, and below it Sun shadows, Local and emissive lights, Sky and indirect lighting and Reflections](ray-tracing-settings.webp 'The ray tracing settings, each part with its own level.')

1. **Sun Shadows:** Tiled ray-traced directional shadows with soft penumbras.
2. **Local & Emissive Lights:** Reservoir-sampled (ReSTIR) real-time lighting from lamps, Star Bits, fire, lava, and glowing objects, plus analytic lighting for glowing rings, rails, and fences.
3. **Sky & Indirect Lighting (GI):** A world-space jittered radiance cache (`SHaRC`) paired with deferred wavefront indirect bounce so colored planets, walls, and floors genuinely bounce light onto Mario and nearby geometry.
4. **Reflections:** Deferred wavefront mirror, glossy, rough, and clearcoat reflections (traced, sorted by material so rays shade coherently) across metal hulls, floors, and domes, including second-bounce metal-in-metal reflections.
5. **Water, Glass, and Crystals:** This went way past basic reflections. Ocean and pool water runs a real **3-cascade JONSWAP/Tessendorf FFT wave simulation** (256×256 Stockham radix-4 FFTs with Mitsuyasu directional wave spreading), actor-stirred ripples when Mario swims, underwater refraction and transmission, caustics, thin-film iridescent soap bubbles, and refracting crystals.
6. **Volumetrics:** Froxel volumetric lighting and fog, plus gravitational lensing around black holes (`rt_apply_lens.hlsl`).

```compare
off: /compare/beach-bowl-off.webp
on: /compare/beach-bowl-on.webp
off-alt: Beach Bowl Galaxy with ray tracing off: Mario and a penguin on a grassy island, with turquoise water, wooden rafts and a waterfall ahead.
on-alt: The same view with ray tracing on: the water has waves and reflections and shows the sand under it, and Mario and the penguin cast shadows.
label: Compare ray tracing off and on in Beach Bowl Galaxy
caption: Beach Bowl Galaxy, ray tracing off and on.
```

You also get a **Landing Shadow** option (`Off`, `Airborne` by default so you still have a clean drop-shadow judge while midair, or `Classic` like the original Wii). And to keep scaling clean across GPUs, the four presets scale every pass intentionally: `Ultra` runs full lamps/lines, full smooth + half wide reflections, 2-ray sun, 4-pane glass, and 2-ray volumetrics; `High` drops lamps/lines/reflections to half, bounce to quarter, 1-ray sun, and 2-pane glass; `Medium` trims reflections to smoother surfaces (`<=0.45`), removes metal-in-metal 2nd bounce and shiny-floor glowing streaks, and switches NRD to Performance Mode; and `Low` trims reflections to mirror-like surfaces (`<=0.25`), uses quarter sky AO and 1-pane glass, turns volumetrics off, and keeps `SHaRC` active so iconic scenes like the Observatory's gold ring stay brightly lit.

![A large clear glass globe with a gold band, with Mario and a treasure chest on top and an aurora behind it](snow-cap-globe.webp 'The glass globe in Snow Cap Galaxy, ray traced.')

### The Bugs That Almost Made Me Lose My Mind

Getting ray tracing working across all 42+ galaxies produced some of the wildest bugs of the entire project:

- **The Vanishing Buoy Base Ocean (Vulkan vs. D3D12):** For a while on Vulkan, the entire ocean in Buoy Base would either flicker out on alternating frames or vanish completely, while Direct3D 12 looked mostly fine. Turning the shaders inside out finally found two bugs stacked on top of each other: the FFT wave mip-downsampler expected dispatch dimensions `(x_blocks=4, y_blocks=4, z=3 cascades)`, but was being dispatched with blocks in X and cascades in Y—so every group wrote cascade 0 and left cascades 1 and 2's mipmaps uninitialized. At the exact same time, its atomic counter buffer was only **48 bytes** of uninitialized memory where the shader indexed **1,164 bytes**, dropping cascade 0's last two mips too! On Vulkan, distant ocean rings read `NaN`s from leftover VRAM and the ray tracer silently discarded the triangles; D3D12 just happened to hand back zeroed memory so the ocean stayed visible with wrong distant waves.
- **Gearmo's Missing Face & 173 Stripped Textures (`C-1` / `C-2`):** During our visual audits across every galaxy, I noticed Gearmo's face, the Caretaker atlas, backed windows, and crystal cracks had turned into flat untextured colors, and dark navy/brown painted hull plates had clipped to bright white. Two cooker bugs were to blame: review colors in `rt_materials.tsv` were overwriting base textures instead of tinting them, and reflection-blend materials (`lerp(a, ENV, c)`) were treating the reflection term as pure white instead of calibrating painted surfaces to the mean of their console reflection map. Across **7,777 material uses**, fixing that repaired **193 records** and restored real textures to **173 surfaces**. On top of that, draws outside the camera frustum or idle for more than 600 frames were losing their raster texture tables—turning off-screen reflections and bounce light flat untextured grey until I made RT read every draw's own maps independently.
- **Cutting 1.9 GB of Vulkan VRAM From One Struct:** Inlining a 384-byte ocean parameter struct 40+ times across Vulkan RT shaders tricked NVIDIA's Vulkan driver into reserving **2,368 MB** of per-thread stack memory. Reading table rows on demand slashed that stack allocation down to **452 MB**—saving **1.9 GB of VRAM** from a single refactor.
- **No-Visual-Cut Optimization Discipline:** While hunting for speed, I A/B-filmed **17 individual RT optimizations** in 4K motion and strictly reverted anything that quietly traded away image quality—like a 13-tap diamond filter that added grain compared to full 25 taps, or skipping outer shells in wide mirrors that robbed Beach Bowl's leaves of their blue tint.

![Rosalina's library: a fire in a brick fireplace, a green rocking chair with a book on it, and full bookshelves](rosalinas-library.webp "Rosalina's Library with ray tracing on.")

### The Denoiser (and Switching to NVIDIA NRD)

Building a ray tracer is only half the job. The other half—the significantly harder half—is making sure it doesn't look like a grainy, smearing mess in motion, especially for everyone who isn't on an NVIDIA RTX card with DLSS Ray Reconstruction.

For a long time, I genuinely tried to build and perfect our own in-house multi-channel denoiser from scratch. Early versions had ugly trailing grey rings behind moving shadows (like a walking Koopa Troopa in Good Egg leaving 37% of its old shadow behind after 8 frames), ball mirror reprojection drifting by up to **16.7 pixels**, light leaking through thin walls in the indirect cache (leaking `0.97` through solid walls before visibility checks cut it to `0`), and stubborn grain and temporal lag on metallic surfaces right after camera turns. I went through multiple full rewrites trying to make it both spotless and fast—cutting Koopa shadow trails down to 6%, dropping mirror reprojection error from 16.7 px to 0.6 px, adding jittered `SHaRC` cells with 16 normal bins, and adding visibility-checked GI sharing.

Eventually I had to be honest with myself: writing a production-grade real-time path-tracing denoiser from scratch is a multi-year research problem, and every time I tightened one heuristic for grain or trailing flames, another galaxy would pick up lag or specks. Even massive AAA path-traced games don't roll their own ReBLUR from scratch—they use **NVIDIA NRD**. So I archived our in-house denoiser safely onto its own branch (`archive/inhouse-denoiser`) and switched Nebula's default cross-vendor denoiser to **NVIDIA NRD (`ReBLUR` + `SIGMA`)**, built to run on AMD, Intel, NVIDIA, and Apple GPUs with Direct3D 12, Vulkan, and Metal. (I could only test ray tracing on NVIDIA and Apple hardware, so if you have an AMD card or an Intel Arc, please tell me how it runs!)

![Dreadnought Galaxy: Mario on a metal grating in front of a green ramp, fenced by glowing green and red beams that light the deck](dreadnought.webp 'Dreadnought Galaxy with ray tracing on.')

Because NRD is distributed under the NVIDIA RTX SDKs License (just like DLSS and Frame Generation), Nebula doesn't bundle it in the GPL-3.0 source repository. Instead, Nebula Setup offers to download the verified NRD plugin during install—it's a tiny **pure-math plugin under 1 MB** with both Quality and Performance builds inside (no giant AI weights) and skips cleanly if you're offline. If you enable Ray Tracing for the first time later, Settings prompts you with the license, downloads it, verifies the checksum, and restarts right into Ray Traced mode. On NVIDIA RTX GPUs with DLSS enabled, `Denoiser: Auto` uses **DLSS Ray Reconstruction (Preset F)**; on macOS 26 with MetalFX, it can use **MetalFX Denoised**; and everywhere else, it uses **NRD**.

```compare
off: /compare/battlerock-off.webp
on: /compare/battlerock-on.webp
off-alt: Battlerock Galaxy with ray tracing off: Mario on a round metal platform with bright bands of shine, and more platforms ahead.
on-alt: The same view with ray tracing on: the platforms are dark metal that reflects what is around it.
label: Compare ray tracing off and on in Battlerock Galaxy
caption: Battlerock Galaxy, ray tracing off and on.
```

### Verified Performance (RTX 5090, 4K Output, Built-in 8-Stage Benchmark)

Measured on an RTX 5090 + Ryzen 9 9950X3D (Windows D3D12, driver 621.47, 3840×2160 output, Frame Gen / Dynamic Res / HDR off):

| Preset | Render Res | Upscaling | Average FPS | 1% Low |
|---|---|---|---:|---:|
| Ray Tracing Off | 2160p | Off | 2,447 | 941 |
| Medium | 1080p | Off | 232 | 119 |
| High | 1440p | Off | 141 | 67 |
| High | 1440p | DLSS Quality | 116 | 63 |
| High | 1080p | DLSS Performance | 175 | 90 |
| Ultra | 1440p | DLSS Quality | 104 | 47 |

---

## Chapter 4: Native Audio, Controllers, and Co-Star Mode

Graphics get all the screenshots, but audio and controls are half of what makes Super Mario Galaxy feel special.

### 4,096-Voice Native Audio, Surround, and Binaural Headphones

On the Wii, audio ran on a separate DSP chip executing Nintendo's JAudio program at 32 kHz. In v2.0.0, both DSP emulation and JAudio are gone, replaced by Nebula's own 32-bit floating-point sound engine running natively at whatever sample rate your audio device uses (**8 to 192 kHz**, 400 subframes per second, with **32/64-tap Kaiser-windowed sinc resampling** for voices and **128-tap windowed sinc** for movies). The music still plays straight from your disc's sequence data, so every orchestral track and synth line sounds exactly like you remember it.

After the November beta, the audio engine got another huge overhaul. The mixer supports up to **4,096 simultaneous growable voices** so chaotic boss fights never clip or drop sound effects, backed by **7 separate volume sliders** from `0–200%` (Master, Music, Sound Effects, Voices, Ambience, Cutscenes, and Wii Remote Speaker). Surround sound works across WASAPI and SDL (`Auto`, `Mono`, `Stereo`, `Encoded`, `3.1`, `5.1`, and `7.1`) using a formal speaker-placement law (`speaker_law.h`), dedicated LFE subwoofer routing, and expanded **6 reverb/effect lines** (including 2 rear echo lines in placed surround) with proper ITU-R BS.775 fold-down.

In Settings you can pick between two Sound Profiles. `Original` reproduces the original console mix faithfully, while `Enhanced` (the default) adds band-limited oscillators, matched-z biquads, air and wall low-pass occlusion (`path_lowpass`), an **8-line Feedback Delay Network reverb** with `Auto` plus four space presets (`Observatory`, `Underwater`, `Cave`, `Open Space`), and a **KEMAR binaural Headphones mode** that renders 3D spatial voices and a virtual 5-speaker stage over normal stereo headphones.

### Controllers, Real Wii Remotes, and Co-Star Mode

Because Super Mario Galaxy was written around the Wii Remote and Nunchuk, actions like spinning were originally hardcoded to raw accelerometer math. In v2, everything flows through a clean action layer where a spin is a spin and a pointer is a pointer no matter what's in your hands. Every Wii action supports up to **4 simultaneous bindings**, with per-controller-family tuning for stick deadzones, pointer and outer deadzones, response curves, trigger thresholds, gyro/touch sensitivity, shake sensitivity, vibration strength, and even a controller battery indicator (`Off`, `Low`, or `Always`).

Out of the box, v2 supports keyboard and mouse, Xbox controllers (USB, Bluetooth, Wireless Adapter), PlayStation controllers (DualShock 4, DualSense, and DualSense Edge, including gyro and **touchpad pointing**), Switch Pro (gyro + HD Rumble), Switch 2 Pro (USB; WinUSB driver on Windows), paired Joy-Con acting as one controller, Steam Deck, both the 2015 and 2026 Steam Controllers (gyro + right trackpad pointing), 8BitDo, and generic USB/Bluetooth gamepads. Gyro pointing works on anything with motion sensors, and **real Wii Remotes** (with Nunchuk and MotionPlus, supporting both IR sensor bar and MotionPlus pointing) work via Bluetooth or Mayflash DolphinBar on Windows and via DolphinBar on Android.

**Co-Star mode** works on every platform too—plug in a second controller (or hand someone a mouse) and Player 2 gets an independent Star Bit pointer to collect and shoot Star Bits, freeze enemies, and boost Mario's jumps. For button prompts, you can switch between `Auto`, `Game (Wii)`, `Xbox`, `Nintendo`, `PlayStation`, and `Keyboard` anytime in Settings, and every non-Wii icon renders as an analytic SDF vector right inside the shader so prompts stay razor-sharp at 4K and 8K without needing an external texture pack.

---

## Chapter 5: Cross-Platform War Stories, the Built-in Benchmark, and Quality of Life

### Four Platforms, Four Regions, 14 Languages (and What Broke on Each OS)

Nebula v1 was Windows-only. Nebula v2.0.0 runs natively on **Windows**, **Linux** (including Steam Deck), **macOS**, and **Android** (with iPhone/iPad source builds for sideloading), and supports North American (`RMGE01`), European (`RMGP01`), and Japanese (`RMGJ01`) discs—plus experimental Korean (`RMGK01`) support (not yet tested on a real Korean disc). All **14 UI languages** (US/UK English, Canadian/European French, Latin American/European Spanish, German, Italian, Dutch, Portuguese, Japanese, Korean, Simplified/Traditional Chinese) work with any disc, alongside a separate Story Language picker for whatever languages live on your disc.

Getting every OS to actually behave—not just compile—was its own marathon:

- **Windows (7 SP1 through 11, 64-bit):** Direct3D 12, Direct3D 11 (for older GPUs or Windows 7/8.1), and Vulkan all ship in one install and switch right inside Settings, with normal or portable installs and cryptographically signed in-app updates (`.sig` + `.manifest` + `SHA256SUMS` checked against Nebula's release public key before anything installs).
- **Linux and Steam Deck (x86-64, glibc 2.39+, Vulkan 1.1):** Ships both as a single-file self-updating `AppImage` (sharing `~/.local/share/Nebula`) and a `.tar.gz` archive with `install.sh` for user or portable installs. Testing on a bare-metal CachyOS dual-GPU laptop (**Intel Arc iGPU + NVIDIA RTX 4070 PRIME offload** across Wayland and Xwayland at 240/60 Hz) caught **24 distinct Linux bugs**: FidelityFX FSR 3 crashed (`0x8000000d`) on Intel Arc and lavapipe because all device-local memory is host-visible; NVIDIA Linux `VK_KHR_present_wait` returned 3.27 ms early under X11 (running the game at 61.2 steps/s); and KWin's 60 Hz 31–33 ms present latency dragged PRIME play down to 30–45 steps/s until desktop Linux switched to presenting newest-only frames.
- **macOS (12 or later, Metal):** A single Universal2 `Nebula.app` runs natively on both Apple Silicon and Intel Macs (since Nebula isn't notarized by Apple yet, first launch goes through System Settings > Privacy & Security > Open Anyway, with a quick `How to open Nebula.txt` inside the ZIP). Hardware testing on Apple Silicon caught two wild Metal driver bugs: Tier-2 argument-buffer texture arrays threw a Metal GPU address fault on **4 out of 7 launches** (switching to bound tables of 16 dropped it to **0/10**), and M1 Max on macOS 26 silently ignored `MTLSamplerDescriptor.lodBias`, turning Beach Bowl's entire ocean transparent until I added a startup probe that routes LOD bias straight into shaders!
- **Android (8 or later, 64-bit ARM, Vulkan 1.1):** I lowered the minimum OS requirement from Android 12 in the beta all the way down to **Android 8**, added customizable touch controls (size, opacity, haptics, screen-reader accessibility, plus a quick **Reset to Touch Controls** button), USB-C and Bluetooth controller support, an **Add to Home screen** option with a custom shortcut name and icon, and custom Vulkan driver importing (like Turnip on Qualcomm Adreno devices). Testing on a 120 Hz Adreno 740 tablet also uncovered nasty frame pacing where full-res 2800×1752 opened the scene pass 2.4–8.9× per frame (giving choppy 72 FPS at 42% on-time) and DVFS downclocking during loads falsely tripped frame-pacing governors—fixed with Choreographer monotonic vsync grid prediction, frame-pass consolidation, and fractional lead pacing. One caveat: Android is thoroughly tested on Qualcomm Adreno GPUs, while Arm Mali GPUs (like Mali-G57 and Mali-G720) are still marked experimental because of driver-specific stops during the opening sequence.
- **iPhone and iPad:** Not on the App Store, but if you have a Mac, the setup guide walks through building (`build_ios.sh`) and sideloading it directly from the repo.

### The Built-in 8-Stage Benchmark

Instead of making you guess how well your machine handles your settings, Nebula v2 puts a full **Benchmark** right on the home screen. When you start it, the game fades screen and audio smoothly to black (300 ms), applies your settings under full black, drops Mario straight into **8 real stages** (Comet Observatory, Gusty Garden, Beach Bowl, Dusty Dune, Buoy Base, Freezeflame, Battlerock, and Honeyhive) without wasting time on fly-in intros, waits for shader and texture warmups to settle (60 consecutive quiet frames with zero pipeline or texture builds, input locked), and measures every stage at your actual settings. (Running from the menu measures `As Played`; CLI `--benchmark` measures uncapped `Throughput`.)

When it wraps up, you get a five-page results window:
1. **Summary:** Stacked live-drawn FPS and Frame Time graphs beside your verdict, average FPS, 10% and 1% lows, `Game Steps/s` (so Frame Generation can never hide simulation slowdowns), P99 frame time, stutters over 25 ms, and bottleneck limiter.
2. **Stages:** Per-stage breakdown across all 8 galaxies.
3. **Time:** CPU and GPU pass breakdown (including character poses and individual ray-tracing passes).
4. **Settings:** Two side-by-side columns showing `Your Settings` beside `In Use` (including all 6 RT subsystems and active denoiser).
5. **Earlier Runs:** Your saved run history, where you can compare any two compatible runs side by side with percentage deltas and export results.

If you're online and want to help me optimize hardware I don't own, there's an optional **Send to developer** button at the end—off by default, lets you inspect the entire anonymous report first, never includes usernames, paths, saves, or Miis, and automatically hides itself whenever you're offline (using native OS connectivity checks on every platform).

### Quality of Life, Accessibility, Achievements, and Bulletproof Saves

Outside of the big engine rewrites, I packed in every quality-of-life feature I always wished Super Mario Galaxy had. You can skip cutscenes (with a confirmation prompt so you don't accidentally mash through one) and speed up dialogue all the way to `Instant`, including Rosalina's storybook. There are **35 built-in achievements** (11 Story, 17 Challenge, and 7 Extra) with unlock pop-ups, and after your first Grand Star, a Luma shows up in the Comet Observatory displaying all of your achievements and play stats—mods can add up to 64 of their own achievements too, and an external **Achievements Hook** (`--achievement-hook` over JSONL, named pipe, or localhost socket) lets trackers and overlays watch unlocks live.

There's also a dedicated **Accessibility** tab with **14 settings**: Protanopia, Deuteranopia, and Tritanopia colorblindness filters with adjustable strength, Comet shape badges, a high-contrast pointer, Screen Shake (`0–100%`), Reduce Motion, High Contrast UI, Dialogue Size (`80–180%`), Dialogue Background opacity (`0–100%`), Speaker Names, Toggle Crouch, Hold to Spin, Early Spin Help, and Mono Sound.

Saves are stored as a plain `Nebula.sav` file written atomically—writing to a temp file first and swapping it in while keeping **2 prior backup copies**, so a power loss or crash mid-save can't corrupt your file. Right inside Settings you can import saves from a Wii SD card (`data.bin`), Dolphin (`GameData.bin`), or the Switch release (`GameData.bin`)—automatically backing up your current save to a dated folder first—export dated ZIP backups, and import Miis from a Wii, DS, 3DS, Wii U, Switch, Mii Studio, or Mii Creator for your save file icons. Discord Rich Presence displays your current galaxy and mission on Windows, Linux, and macOS, every setting lives inside the game's own UI (no external launcher app on desktop), and if anything ever does go wrong, 24 structured error codes (`NEB-C01` through `NEB-V01`, plus a 10-second hang watchdog) save a scrubbed crash report with personal file paths stripped out.

---

## Chapter 6: What's Next

Getting v2.0.0 to this point took way longer than I originally expected—mostly because every time it felt like I was two days from launch, testing on another GPU or another OS caught something I did not want to ship broken.

Going forward, v2.0.1 and later updates will focus on whatever real-world edge cases players run into after launch, including smoothing out Arm Mali mobile support and slow scene-load pipeline rebuilds on older low-end Android phones. **LumaLink v1.0.1** is also dropping right alongside v2.0.0, so if you want the full deep dive on how the native modding engine, LumaScript, `.luma` mods, and the fault guard work under the hood, check out the [LumaLink blog post](../lumalink-v1/) next!

And yeah... keep an eye out for whatever project I decide to work on next. 😉

Thank you all so much for sticking with Nebula and supporting this project. I can't wait for you guys to play v2.0.0, and come hang out on [Discord](https://discord.gg/2fJEdhAw2f)!
