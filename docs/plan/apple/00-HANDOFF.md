# Apple track B: handoff (2026-12-06)

Branch: `apple/track-b-100pct`. Read this first, then the three plans in this folder:

- `A-rendering.md`: the Metal rendering audit (the Beach Bowl water tint, and every graphics feature checked against Vulkan).
- `B-platform.md`: the Apple platform audit (the iOS touch overlay, prompts, controllers, audio, controls, mods, lifecycle, Intel).
- `C-performance.md`: performance, GPU timing and pacing.

The plan was in two phases. In phase 1 (these audits), Opus agents audited and planned. In phase 2, Sonnet agents implement the work packages (WP-A*, WP-B*, WP-C*) in parallel, with files kept apart. Then one round of tests and a push.

## Working and verified (on this branch)
- Mac display pacing with CAMetalDisplayLink (preferred frame latency 1). With VSync on at 60 Hz: 100% of frames within 1 ms of their moment, 0 jumps, about 20.5 ms from game step to screen.
- Textures were not resident: the black penguins, the textureless sea and the missing HUD glyphs are fixed (8081eb969, grey textures carry their own swizzle).
- The benchmark runs to the end. The matrix ring is sized for compose inputs.
- A failed GPU command buffer is reported as device lost with its reason, never a silent hang.
- 4x MSAA works: SPIRV-Cross's projective divide is rewritten as a reciprocal multiply, so Apple's compiler links it (3de11c513).
- iOS/iPadOS:
  - rotation in every supported orientation at native resolution, with the display link on (6 live turns, no crash);
  - importing the disc image from the Files app;
  - content mods;
  - the audio session;
  - the build-and-sideload guide `docs/using-nebula/ios.md`.
- Mac services:
  - microphone and camera for mods (AVFoundation);
  - draw.native on Metal (backend 4);
  - clipboard pictures (ImageIO);
  - the Universal 2 build (`build_macos.sh -a "arm64 x86_64"`).
- Website: macOS, Linux and Android link to the GitHub releases, and there is an iPhone & iPad build section.
- Graphics settings captured clean at Beach Bowl: MetalFX temporal, FSR 1, internal heights 360 to 2160, dynamic resolution, 21:9, 4:3 and 32:9, FXAA, SMAA, aniso 16, bloom, AO and SSAO, per-pixel and enhanced lighting, HUD resolution, curved surfaces, 10-bit, post off, interpolated frames. A clean capture is not proof that each setting changes the picture: see `A-rendering.md`.

## Open (the reason for phase 2)
1. **Beach Bowl water has no blue tint on Metal.** The water at the spawn is the planet's own `heavenlybeachplanetWater` J3D model, drawn through the generated TEV programs. It is not the OceanBowl: the game itself clips the OceanBowl 28,000 units away, on every renderer (proven by a run). The model draws (the ripples show), but its blue colour term is lost. The leading hypothesis is that Metal's pixel program doesn't get the material colour rows (including the BRK-animated ones). Next steps and WP-A1 are in `A-rendering.md` §1.3. The diagnostic edits are in `water-diagnostic.patch`.
2. **The iOS touch overlay is not drawn.** Its input works (the on-screen A reaches the game) and the prompts switch, but UIKit never calls its drawRect. Commit 1a0439e3d has the input. Root cause (proven with lldb): SDL_Metal_CreateView replaces SDL's first view, and takes the overlay out of the window with it. The fix is WP-B1 in `B-platform.md`. The earlier keeper attempt is in `ios-touch-overlay-attempt.patch`.
3. **Metal GPU frame timing is starved.** It is read before the completed handlers run, so dynamic resolution and the interpolation's GPU governor see about 1 sample in 300, and the benchmark prints "GPU times for 0". The design is in `C-performance.md` WP-C1.
4. **Uncapped/VSync-off pacing is at 80% within 1 ms.** Two rewrites were tried and measured, and both stalled. The next design is in WP-C3.
5. **Not run anywhere:**
   - the iPad Simulator benchmark;
   - "Open in Nebula" from another app (743ef0fce builds);
   - a real iPhone, iPad or Intel Mac. None is available here.

## Building and running (no admin anywhere)
- Mac: `export PATH="$HOME/.local/bin:$HOME/.cargo/bin:$PATH" LLVM_ROOT="$HOME/nebula-tools/toolchain/llvm"; platform/apple/build_macos.sh -t ~/nebula-tools -w ~/nebula-work/build -j 6`
- iOS Simulator: `sh platform/ios/build_ios.sh -t ~/nebula-tools -w ~/nebula-work/ios-sim -H ~/nebula-work/build/macos-arm64/host/host-tools -p iphonesimulator -j 6`. Use `-p iphoneos` for a device; see `docs/using-nebula/ios.md` for the .ipa.
- A run: `Nebula.app/Contents/MacOS/Nebula --pak <game.pak> --saves <dir> --data <dir> --seconds N --diagnostics present-stats`, with `config.ini` in the data folder (for example `vsync_interval=0`, `max_fps=unlimited`, `msaa_samples=4`). The `[pace]` line gives the within-1-ms share, jumps and the delay.
- One GPU: run one game at a time. Runs that overlap spoil each other's numbers.

## Rules for this track
- Author and committer `keepvaibin <122556909+keepvaibin@users.noreply.github.com>`, with no AI attribution.
- Never use sudo.
- Call noise added before rounding "triangular noise", never by its older name.
- Never modify `tools/gate/`.
- Change only Apple files and shared code.
- Before each push: `tools/verify/console_census.py`, `tools/nebula_text.py --check` and `tools/check_apple_gpu_features.py` exit 0.
