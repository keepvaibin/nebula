---
title: 'LumaLink v1.0.1 & LumaCore: Building a Native Modding Engine for Super Mario Galaxy'
date: 2026-12-25
summary: The full deep dive into how LumaCore, LumaLink v1.0.1, LumaScript, and LumaKit work under the hood, and how native cross-platform modding works in Nebula.
author: keepvaibin
chapters: true
image: cover.jpg
---

Hey everyone! Right alongside Nebula v2.0.0, **LumaLink v1.0.1** is officially out so you can start building, converting, testing, and sharing mods right away!

I wanted to keep this separate from the [Nebula v2 blog post](../nebula-v2-0-0/) because LumaCore and LumaLink honestly turned into a whole second project on their own. When I started designing mod support for Nebula v2, I knew I wanted more than "drop some replacement files into a folder and hope two mods don't overwrite each other". I also didn't want a slow scripting VM tacked onto the side of the game that can only poke five hardcoded variables.

What I wanted instead was a real modding system where people can build pretty much anything—custom galaxies, new power-ups, custom bosses, multiplayer modes, new UI screens, ghost time trials, first-person cameras—running at full native machine-code speed. And I thought it would be perfect for it to be packed into **one `.luma` file** that works across Windows, Linux, macOS, and Android on every disc region, backed by compile-time checking, a single shared validator, and in-process crash recovery so one broken mod doesn't wreck your game. I wanted to show SMG some love y'know.

Because there's a ton of engineering under the hood, I split this deep dive into seven chapters. Feel free to read straight through or jump straight to whichever system you want to see!

### Chapters

- [Chapter 1: LumaCore, LumaLink, LumaKit, and Why It's v1.0.1](#chapter-1-lumacore-lumalink-lumakit-and-why-its-v101)
- [Chapter 2: LumaScript (Native Machine-Code Speed With Zero VM or GC)](#chapter-2-lumascript-native-machine-code-speed-with-zero-vm-or-gc)
- [Chapter 3: 27,985 Game Functions Checked at Compile Time](#chapter-3-27985-game-functions-checked-at-compile-time)
- [Chapter 4: Universal `.luma` Mods, `.lumas` Modpacks, and Converting Wii Mods](#chapter-4-universal-luma-mods-lumas-modpacks-and-converting-wii-mods)
- [Chapter 5: One Validator, Honest Permissions, and In-Process Crash Isolation](#chapter-5-one-validator-honest-permissions-and-in-process-crash-isolation)
- [Chapter 6: The Authoring Workflow, ABI War Stories, and Dogfooding With First-Person Camera](#chapter-6-the-authoring-workflow-abi-war-stories-and-dogfooding-with-first-person-camera)
- [Chapter 7: Getting Started](#chapter-7-getting-started)

---

## Chapter 1: LumaCore, LumaLink, LumaKit, and Why It's v1.0.1

Before jumping in, it'll help to clear up the four names you'll see across the modding docs and why everything is split the way it is.

**LumaCore** is the modding engine built directly inside Nebula v2.0.0 (`LUMA_API = 1`, `lumacore_api = 1.5`). It handles the C ABI (`luma.h`), function hooking and C++ class subclassing, the kernel-wide weak-reference and memory pools, **36 host services** (rendering, instancing, lighting, post-processing, camera views, audio, input, UI, saves, files, networking, movies, animations, content cooking, and more), the validator (`luma-validate`), the permission consent screens, the runtime fault guard, and post-crash recovery.

**LumaLink (v1.0.1)** is the standalone desktop workbench (native Rust GUI, CLI, LSP server, and self-updater) for Windows, Linux, and macOS. It creates, checks, builds, tests, converts, verifies, and packs `.luma` mods and `.lumas` modpacks. Because LumaLink uses **Game Targets** (`target.json` + `capabilities.json`), Setup installs everything you need—including the bundled **LLVM 22.1.6 (`clang` + `lld`)** cross-compiler, the **LumaScript** compiler, and the **Nebula 2.0 Mod SDK**—so `new`, `build`, `check`, `convert`, and `pack` all work even if you don't have Nebula installed on that machine! Starting LumaLink at v1.0.0 also means one LumaLink installation can cleanly target future Nebula releases (`lumalink target add`) without tying its version number to Nebula's. LumaLink 1.0.0 was the build from the beta time (published 15 November, game file form 34), and 1.0.1 is the one that works with Nebula 2.0.0's game files (form 67).

![LumaLink's home screen: tiles for the Dev Toolkit, First Person Camera and five starter mods, a clock, and the Settings and Add mods buttons](lumalink-home.webp "LumaLink's home screen with a few mods.")

**LumaKit (v1.2.2)** is the official built-in library mod (`id: "lumakit"`, `"library": true`) written in LumaScript, packaged for all 9 platforms, and shipped inside both Nebula and LumaLink's SDK. Instead of forcing every modder to reinvent basic Mario Galaxy plumbing from scratch, LumaKit gives you **26 high-level modules**: custom actors, areas, cameras, cutscenes, custom gravity fields, HUD widgets, items, pause menus, `net.kit` multiplayer helpers, playable characters, power-up forms, movement states, pointer tools, custom stars and progress, projectiles, ghost replays, rides, full-screen UI, shops, custom galaxies and stages, dialogue trees, and interactive UI widgets. Best of all, it stays completely unloaded unless an enabled mod actually lists `"lumakit"` in `needs`.

Finally, there's a companion **Dev Toolkit** mod (`v1.0.3`) bundled inside LumaLink's Nebula 2.0 SDK that automatically loads and pins at the top during `lumalink run` dev sessions (unless you pass `--no-toolkit`) so jumping around stages and inspecting state while building a mod is way faster. All of its keys are in the [Dev Toolkit shortcuts](#dev-toolkit-shortcuts) list in Chapter 6.

![The Dev Toolkit's Warper card over Good Egg Galaxy, listing galaxy, star and Grand Stars with its keys](lumakit-warper.webp "The Dev Toolkit's Warper card.")

---

## Chapter 2: LumaScript (Native Machine-Code Speed With Zero VM or GC)

Most game modding tools force a pretty annoying trade-off: either you write a slow scripting language like Lua or JavaScript where per-frame hooks crawl and garbage collection causes random frame-time spikes, or you fight raw C++ header hacks, manual memory management, and giant OS-specific compiler SDKs. I wanted the simplicity of a modern scripting language with the runtime speed of C, so I built **LumaScript** (`.lum` files).

LumaScript has **no virtual machine, no bytecode interpreter, and no garbage collector**. When you run `lumalink build`, the compiler lexes, parses, and type-checks your `.lum` modules straight against Nebula's real game metadata (`luma_functions.json`, `luma_types.json`, `luma_numbers.json`, `luma_services.json`, plus your `luma.json` options/permissions and any library `.lumi` interface files). It then emits clean, deterministic **C17**—one `lum/<module>.c` file per module annotated with `#line` directives pointing back to your exact `.lum` file and line number (so debuggers, crash reports, and profiles point to your actual script instead of generated C), an auto-generated sorted `LumaImport` table (`imports.c`), the mod descriptor (`mod.c`), and a tiny freestanding static runtime (`lumart.c`, identical across every OS with zero libc dependency). Finally, LumaLink cross-compiles all of it with the bundled **LLVM 22.1.6** toolchain into real native shared libraries (`mod.dll`, `mod.so`, `mod.dylib`) for **7 active platforms by default** (`windows-x64`, `linux-x64`, `linux-arm64`, `macos-arm64`, `macos-x64`, `android-arm64`, and `android-x64`, plus `windows-arm64` and `ios-arm64` on demand)—all from one computer, without needing Visual Studio, Xcode, or the Android NDK installed.

### Memory Safety Without a Garbage Collector

Because LumaScript is built specifically for Super Mario Galaxy, its type system matches how the game actually works: `vec2`, `vec3` (matching Galaxy's `TVec3f`), `vec4`, `quat`, `mat34` (`TPos3f`/`Mtx`), `#RRGGBBAA` colors with clamped math, immutable UTF-8 `text`, `bytes`, copy-on-write `list<T>` / `map<K,V>` / `set<T>`, optionals `T?` (`?.`, `??`), tuples, `struct`s, tagged-union `enum`s, and capturing closures.

Under the hood, there are no raw pointers, no manual `free`, and no GC pauses:
- Owned containers and strings are deterministically reference-counted out of `lumart` pools backed by `LumaCore.alloc` (static string literals carry `LUMART_FOREVER` so they never allocate). Each mod is capped at **512 MiB** with pre- and post-block canary guard checks to catch buffer corruption immediately.
- Transient per-frame values—log lines, interpolated strings, temporary `const char*` arguments passed to game functions—live in a stack-structured **scratch arena** (starting at 64 KiB and doubling as needed) that unwinds automatically at scope exit, even if a script error aborts the callback.
- References to live game objects use **generation-checked `ref<C>` handles** backed by a single kernel-wide weak-reference table (`LumaCore.weak`). The instant an enemy dies, an arena frees, or a stage unloads, that handle's generation invalidates and `ref<C>` cleanly evaluates to `none` instead of crashing the game with a use-after-free.
- Runtime script errors (`S0901+`—out-of-bounds indexing, dereferencing an empty handle, integer overflow, divide-by-zero, out-of-range casts, or embedded NUL in a C-string) are **contained**: they report the exact mod, `.lum` file, and line number, release all owned locals cleanly, and abort only that single hook or callback while the game keeps running. Engine calls also carry **scene precondition guards** (`can(F)` / `holds("stage")`) so calling a stage function before a stage exists safely returns empty and logs `Call.NotNow` instead of dereferencing a null singleton.

### First-Class Hooks, Zero-Stack Coroutines, State Machines, and C/C++ FFI

Game modding constructs live right inside the language:
- **Hooks:** `hook before` (with `skip` / `skip val`), `hook after` (which can inspect or modify `result`), `wrap` (with `proceed()` statically verified to run 0 or 1 times along every path), exclusive `replace` (conflicts caught cleanly at load with `L805`), constructor/destructor hooks, class-scoped hooks (automatically inserting `is_a`), and `hook ... every override of Base::virtualMethod`.
- **Cooperative `task` coroutines:** Write `wait 30 frames`, `wait 2.5 seconds` (pause-aware!), `wait until cond`, `wait <task>`, `wait event`, or `wait <pending>`, with `defer` cleanup if canceled. The compiler lowers every task into a zero-stack state struct + step function—and its lifetime checker refuses to let you hold a raw game-object view across a `wait`, forcing you to store a safe `ref<C>`.
- **State machines & custom C++ subclasses:** `states Name for MyActor` mirrors Mario Galaxy's native actor nerve system directly (including `wait` inside states and `go NextState`). You can also subclass polymorphic game classes (`LumaCore.define_class`), attach zero-initialized per-object auxiliary data cleaned up on destruction, override virtual methods, build custom `PlanetGravity` subclasses (`make_gravity`), and alias factory names (`alias_class`).
- **Full C17 and C++20 support:** Prefer C or C++? Drop `.c` or `.cpp` files right into `source/`. LumaLink compiles C17 and C++20 (`-fno-exceptions -fno-rtti`) with the same bundled LLVM 22.1.6 toolchain, supports bidirectional FFI (`extern c fn` to call C from LumaScript, `export c fn` with auto-generated `lm_exports.h` to call LumaScript from C), or lets you write a 100% pure C/C++ mod using `LUMA_MOD(...)` from `luma.h` with zero `.lum` files.

---

## Chapter 3: 27,985 Game Functions Checked at Compile Time

One of the worst parts of traditional native game modding is guessing memory addresses, reverse-engineering struct offsets by hand, and finding out you made a typo when the game segfaults ten minutes into a galaxy.

Every Nebula build generates a complete machine-readable self-description directly from the game's C++ source code and ships it inside the Mod SDK:
- **27,985 game functions** (`luma_functions.json`) with exact C++ signatures, overload sets, hookability rules, and lifecycle guarantees (`system`, `stage`, `player`).
- **7,127 game types** (classes, structs, enums) and **3,575 global variables** (`luma_types.json`), plus **8,532 explicitly catalogued `left_out` symbols** with structured reasons (`LeftOut.InternalLinkage`, `LeftOut.ThreadLocal`, `LeftOut.VirtualBase`, etc.) so the compiler can tell you *why* something isn't hookable instead of giving a cryptic error.
- **21,954 named runtime numeric constants** and **686 game data tables** (`luma_numbers.json`).
- **36 host services** (`luma_services.json`).

In LumaScript, you just call `MR::getPlayerPos()` or hook `Kuribo::exeWander` directly by name. If you misspell a function, pass the wrong overload, try to hook something unhookable, forget to declare a required permission (`S0164`), or reference a nonexistent mod option key, LumaLink catches it immediately at compile time with file and line numbers (and underlines it live in VS Code through `lumalink lsp`).

Even better: **struct field offsets and sizes are never hardcoded into compiled mod binaries**. They are emitted as symbolic import slots (`LUMA_IMPORT_FIELD`, including bit-field helpers `LUMA_BITS_GET`/`LUMA_BITS_SET`, and `LUMA_IMPORT_SIZE`) that Nebula resolves dynamically at load time against the running binary's actual layout. That means a minor engine update that shifts a field inside a class won't silently corrupt memory in existing mods.

---

## Chapter 4: Universal `.luma` Mods, `.lumas` Modpacks, and Converting Wii Mods

### Inside a Universal `.luma` Archive

A `.luma` file is a strict, deterministic ZIP archive with hard security and cross-OS rules enforced on every file: stored or deflate only, no encryption, no symlinks or device nodes, no duplicate or case-insensitive path collisions, ≤200,000 entries, ≤4 GiB per file, ≤64 GiB total uncompressed (verified against actual inflated bytes, not just headers), ≤240-byte NFC-normalized UTF-8 paths (so macOS never chokes on decomposed combining characters), and no Windows reserved filenames (`CON`, `NUL`, `COM1`). Every top-level path is strictly allowlisted (`luma.json`, `layers/`, `code/`, `media/`, `saves/`, `certs/`, `kit/`, `source/`, `tests/`).

There are four reasons a single `.luma` file works across Windows, Linux, macOS, and Android, and across US (`RMGE01`), European (`RMGP01`), Japanese (`RMGJ01`), and experimental Korean (`RMGK01`) discs:

1. **Portable source assets, cooked locally:** Instead of shipping precompiled GPU shaders or console-specific binaries, mods ship clean source assets—`.glb`/`.gltf` models (plus `.kcl.glb` collision), `.png`/`.ktx2`/`.dds` textures, `.wav`/`.flac`/`.ogg`/`.mid` audio, `.ttf`/`.otf` fonts, `.mp4`/`.webm` movies, HLSL material shaders, and JSON data. Nebula cooks and caches them locally for whichever graphics backend you're running.
2. **Whole-file table conflicts are blocked by design:** If a mod tries to drop an entire game table (like a `.bcsv` file) into `files/`, the validator rejects it (`L303`). Instead, mods put keyed row edits in `patches/` (including cross-mod patches under `patches/@OTHER-MOD-ID/...`) and additive shared entries—dialogue, particles, RT surface/lamp/water/sky tables—in `merge/`. That way ten different mods can all tweak the same galaxy table, add actors, or add dialogue without clobbering each other.
3. **Conditional layers (`when`) and up to 64 rich options:** One archive can adapt cleanly by disc region, any of the 14 UI languages, OS platform, Nebula version, or user-configurable options shown right inside Nebula's Settings menu (`choice`, `number`, `toggle`, `text`, and `key` bindings with per-device keyboard/mouse/gamepad maps and modifier chords like `minus+dpad_left`).
4. **Side-by-side multi-platform binaries:** All 7 default platform native binaries sit cleanly under `code/<platform>/mod.<ext>` inside the same `.luma` file. (The one exception is physical iPhones and iPads, where Apple's code-signing rules don't allow third-party native code—content-only `.luma` mods still work normally on iOS.)

For curated collections, **`.lumas` modpacks** (`pack.json`) bundle 1 to 64 mods with a locked load order, required/optional member toggles, per-member option overrides, optional isolated pack saves (`"saves": "own"`), and SHA-256 verification whether the `.luma` files are bundled inside or hosted over HTTPS. You can even export an existing Nebula mod profile straight into a `.lumas` modpack with `lumalink profile export`.

### Converting Existing Wii Mods (Riivolution, Dolphin, and Gecko)

Super Mario Galaxy has almost 20 years of community mods, texture packs, custom music, and Gecko codes, and I didn't want all of that stuck on the Wii.

`lumalink convert` (also available via drag-and-drop in the GUI, or directly inside Nebula's own import menu) handles **five legacy formats** cleanly from folders, `.zip`, `.7z`, `.rar`, or loose files:
- **Riivolution packs:** Parses `<wiidisc>` XML, turns Riivolution options into conditional `when` layers, collapses region-only duplicates, diffs whole `.bcsv` tables against your imported `game.pak` into keyed row patches so converted mods don't fight each other, diffs `.bmg` messages into round-trip-verified `merge/` files, and converts `BRSTM`/`BCSTM`/`BFSTM` music while preserving sample-accurate loop points.
- **Dolphin texture packs:** Automatically maps Dolphin's `tex1_...` hash filenames back to semantic `MODEL/TEXTURE` names while preserving mipmaps (`_mip`/`_arb`) and importing `manifest.json` and `logo.png`.
- **Gecko code lists (`.gct` / Dolphin `.ini`):** Recognizes known codes, points built-in hacks like 60 FPS or widescreen straight to Nebula's native settings, converts plain memory writes into LumaScript stubs under `source/code-patches.lum` (with optional `--base` PowerPC disassembly), and writes a transparent `source/convert-report.md` flagging anything like raw ASM/Kamek/AR codes that needs a manual port.
- **Disc-layout folders & loose files:** Sorted cleanly into the proper `layers/` structure automatically.

---

## Chapter 5: One Validator, Honest Permissions, and In-Process Crash Isolation

### One Validator Crate (`L100`–`L912`) & Four Compatibility Tiers

Nothing is more frustrating than an authoring tool telling you your mod is fine and then the game refusing to load it. To make sure that never happens, LumaLink compiles Nebula's exact **`luma-validate`** Rust crate directly ("one rule, one implementation"). Both `lumalink check` and Nebula enforce identical rules `L100` through `L912` with identical localized diagnostics across all 14 languages: ZIP container integrity, manifest schema & Rich Text checks, layer/table-patch validation, ELF/PE/Mach-O binary inspection (checking disallowed OS imports `L504`, rejecting load-time constructors, verifying ABI/service/symbol versions and LumaScript runtime layout `L513`), library `kit/` JSON schema checks, dependency/conflict/`replace` checks, and memory/work budgets (2 GiB RAM, 64M records, 64 nesting depth). `lumalink pack` refuses to write a `.luma` if any error *or* unchecked rule remains, and re-validates the written file on disk before returning success.

To keep future Nebula updates from needlessly breaking mods, LumaCore defines **four compatibility tiers**: **Tier 0** (pure assets) always loads across updates and downgrades removed paths into a harmless note (`L310`); **Tier 1** (data & stages) checks every table key and column before applying all-or-nothing; **Tier 2** (services & LumaKit) checks service versions with optional fallbacks; and **Tier 3** (native hooks) binds by exact function name and signature so your mod keeps working without a rebuild as long as the symbols you hooked didn't change signature. Mods whose upper-bound Nebula range is older than the running build downgrade to `L809` (Tier 0 runs immediately; Tier 1–3 unlock behind the player's **Compatibility Mode** toggle).

### Honest Permissions (Not Fake Sandboxing)

I want to be completely upfront about security: native code mods run in-process at full machine-code speed, so **permissions are NOT a sandbox**. Anytime you enable a mod containing native code, Nebula shows an explicit consent screen warning that the mod runs its own code and can do anything on your device—with default focus on **Not now** and every shortcut key (`F1`, `Tab`, `Y`, `Enter`) locked down so you can never accidentally mash through it.

On top of that, **12 external/privileged capabilities** must be declared in `luma.json` with a player-facing `why` explanation (localizable in all 14 languages): `net.internet` (scoped to an explicit allowlist of 1–32 hosts + optional custom PEM TLS root certs in `certs/`), `net.local`, `save.game` (proposes save replacements with per-replacement player confirmation), `fs.exchange`, `audio.microphone`, `capture.camera`, `input.devices`, `input.inject`, `system.clipboard`, `system.links`, `inspect.progress`, and `native` (extra native libraries + direct GPU API, always required). Normal in-game services (`draw`, `audio`, `input`, mod-private saves/files, `ui`, `anim`, `movie`) need zero permissions. Optional permissions let players selectively deny capabilities via **Choose** while the mod still starts (with compile-time null checks in LumaScript), and if a mod ever updates its compiled code or adds a permission or network host, Nebula disables it and asks you again.

### In-Process Fault Guard, Infinite-Loop Watchdog, and Post-Crash Recovery

Native speed means a buggy mod can still dereference null, divide by zero, or spin forever in `while (true) {}`. Instead of letting one bad mod instantly kill your session with no clue who broke it, LumaCore wraps every mod entry point in an in-process **Fault Guard** (`luma_guard.cpp`) that adds zero overhead when no code mods are enabled.

On Windows, the guard installs a first-chance Vectored Exception Handler walking real `.pdata` unwind tables (`RtlVirtualUnwind`); on Linux, macOS, and Android, it uses `sigaction` with `SA_ONSTACK` on an alternate signal stack (`SIGSEGV`, `SIGBUS`, `SIGILL`, `SIGFPE`) walking frame records (`-fno-omit-frame-pointer`). If a mod faults inside its own code, Nebula cleanly cuts out only that mod, calls `on mods.cut(c)` on any surviving mods in the call stack so they can restore invariants, and keeps the game running. Blame attribution walks the `needs` dependency graph too: if User Mod A passes garbage into Library Mod B, Mod A gets blamed—unless Library B faults while serving **two different caller mods**, in which case Nebula flags Library B itself on the Mods page and offers to disable it and re-enable the callers.

For infinite loops, a dedicated watchdog thread polls every **250 ms** against a **10-second** threshold (`LUMA_GUARD_STUCK_MS`). If mod code runs continuously past 10 seconds—while never interrupting a legitimately long game or host function—it sets the CPU Trap Flag on Windows or fires `pthread_kill` on POSIX to break out of the runaway loop safely.

Just as importantly, the guard knows the four cases where it must NOT try to recover: a stack overflow, a fault outside mod code (in game/host/OS code), a nested fault, or a re-entrant call where game frames sit between the boundary and the fault. Trying to unwind there could leave engine C++ memory half-corrupted, so Nebula writes an async-signal-safe `.crash` record and exits cleanly. On the next launch, Nebula reads `.crash` and automatically disables the blamed mod (offering **Keep it off**, **Turn it on again**, or **Remove**). If a mod crashes during startup twice in a row (`.crashed_at_start`), Nebula keeps it permanently disabled until you manually turn it back on (gameplay crashes never trip that lock, and Dev Mode keeps the mod you're actively debugging enabled). On Windows, you can also hold `Shift` at startup for manual Safe Mode. Every mod's detail page also shows a live **120-frame profiler** (average and peak frame times) so you can immediately spot if a mod is dragging down your FPS.

---

## Chapter 6: The Authoring Workflow, ABI War Stories, and Dogfooding With First-Person Camera

### GUI, 22 CLI Commands, Live Hot-Reload, and Automated Testing

I didn't want people to memorize twenty terminal flags just to make a texture pack or test a script, so LumaLink ships with both a native Rust desktop GUI (`eframe`/`egui`) and a full 22-command CLI.

In the GUI, you can drag and drop mod folders, `.luma` files, `.lumas` modpacks, rigged `.glb`/`.gltf` character models, or old Wii/Riivolution/Dolphin archives straight onto the window, and every build, check, pack, and convert job runs off-thread so the UI never freezes. In the terminal, the CLI covers the entire lifecycle: `new` (with **9 templates** from `blank` and `texture-pack` to `custom-actor`, `custom-galaxy`, `library`, and `modpack`), `add` (**19 validated item types** including auto-rigged `.glb` characters), `check --json`, `build`, `pack`, `pack-modpack`, `profile`, `install`, `run`, `test`, `convert`, `format`, `list` (inspects `.luma` archives *or* searches `game.pak` tables/models/messages/sounds), `extract`, `verify` (byte-for-byte deterministic reproducibility check), `explain`, `lsp`, `services`, `target`, `import` (imports a Wii disc straight into a target without needing Nebula), signed `update` (RSA-SHA256 verified against the embedded release public key), and localized `help`. There's also an official **VS Code extension** (`lumascript.vsix`, one-click install from LumaLink Settings) with autocomplete, hover signatures, go-to-definition, rename, and live diagnostics, plus Neovim and Helix configs in the docs.

![A mod called HUD Overlay open in LumaLink, with the buttons Check, Build code, Make a .luma, Explore the game, Add to Nebula and Play in Nebula, and below them the check's result: Errors: 0. Notes: 0. Rules not checked: 0.](lumalink-mod-check.webp 'A mod after its check: no errors.')

When you hit **Play in Nebula** (or run `lumalink run --dev-save preset:120stars` for an instant 120-star test save), Nebula launches in Dev Mode with **live hot-reload** across **6 categories** (code, textures, shaders—retaining the old shader if recompile fails—messages, `luma.json` metadata/options, and virtual layer files on next stage load). Nebula polls every 30 frames, unloads and reloads dependent mods in order, loads Windows DLLs from temp copies so LumaLink never fights Windows file locks, and lets you pass up to **1 MiB** of live mod state across a reload via `keep(state)` in `on stop` and `kept<T>()` in `on start`.

![The Dev Toolkit's freecam panel beside Mario, with position, field of view, speed and the freecam keys](toolkit-freecam.webp "The Dev Toolkit's freecam.")

### Dev Toolkit Shortcuts

These are the default keys in Dev Toolkit `v1.0.3`. You can change every one of them in Nebula under **Settings > CONTROLS**, and each panel shows the key you picked.

**Open a tool.** These work anywhere in a stage. Press the same key again to close a tool. The console closes by itself after a few seconds.

| Tool | Keyboard | Controller | What it does |
|---|---|---|---|
| Freecam | <kbd>F5</kbd> | Minus + D-pad Up | Takes the camera off Mario so you can fly it |
| Warper | <kbd>F7</kbd> | Minus + D-pad Left | Goes to any galaxy and star, or to the Observatory with 0 to 6 Grand Stars |
| Inspector | <kbd>F8</kbd> | Minus + D-pad Right | Draws collision, gravity and sensors, and shows a card for the actor in the middle of the screen |
| Sandbox | <kbd>F9</kbd> | Plus + D-pad Left | Changes world speed, Grand Stars, coins and Star Bits |
| Profiler | <kbd>F3</kbd> | Minus + D-pad Down | Shows frame time, the number of actors and the stage name |
| Console | <kbd>`</kbd> (backtick) | Minus + B | Lets you type a command |
| Test recorder | <kbd>F10</kbd> | Plus + B | Records your input. Press it again to stop and write a test |
| Hide the HUD | <kbd>F4</kbd> | Plus + D-pad Up | Hides the game's HUD and the freecam panel for clean screenshots |
| Reload the stage | <kbd>F6</kbd> | Minus + A | Starts the stage again |

**While the freecam is on.** Mario stands still until you leave it.

| Action | Keyboard and mouse | Controller |
|---|---|---|
| Fly | <kbd>W</kbd> <kbd>A</kbd> <kbd>S</kbd> <kbd>D</kbd> | Left stick or D-pad |
| Up, down | <kbd>Space</kbd>, <kbd>Left Shift</kbd> | Wii 1, Wii 2 |
| Look around | Hold the right mouse button and move the mouse | Mouse only |
| Fly speed, 0.2x to 10x | Mouse wheel | Mouse only |
| Narrower, wider view | <kbd>Q</kbd>, <kbd>E</kbd> | Minus + Wii 1, Minus + Wii 2 |
| Freeze the world | <kbd>P</kbd> | Plus + D-pad Down |
| Step one frame | <kbd>.</kbd> (full stop) | Plus + D-pad Right |
| Bring Mario to the camera | <kbd>T</kbd> | Plus + A |
| Save bookmark 1 to 5 | <kbd>Left Ctrl</kbd> + <kbd>1</kbd> to <kbd>5</kbd> | Hold Z, then the bookmark's buttons |
| Fly to bookmark 1 to 5 | <kbd>1</kbd> to <kbd>5</kbd> | C + D-pad Up, Right, Down, Left, then C + A |

**In the Warper and the Sandbox.** <kbd>W</kbd> and <kbd>S</kbd> (D-pad Up and Down) pick a row, and <kbd>A</kbd> and <kbd>D</kbd> (D-pad Left and Right) change it. In the Warper, <kbd>T</kbd> (Plus + A) goes there. In the Sandbox, <kbd>.</kbd> steps one frame while the world is held.

**In the console.** <kbd>Enter</kbd> runs the line and <kbd>Esc</kbd> cancels it.

| Command | What it does |
|---|---|
| `warp NAME [STAR] [GRAND_STARS]` | Goes to a galaxy, for example `warp EggStarGalaxy 1` |
| `stars N` | Goes to the Observatory with 0 to 6 Grand Stars |
| `rate N` | Sets the world speed. 1000 is normal, 500 is half speed |
| `reload` | Starts the stage again |
| `help` | Lists the commands |

The controller columns use the Wii names. On an Xbox controller, Minus is View, Plus is Menu, B is LB, Z is LT and C is a left stick click. On a PlayStation controller, they are Share (Create), Options, L1, L2 and L3. Normal controllers have no Wii 1 or 2 button, so pick your own buttons for those in **Settings > CONTROLS**.

The recorder saves its tests in Nebula's data folder, under `mod-data/lumakit-dev-toolkit/tests/`.

For automated testing, pure LumaScript `test` blocks run natively inside LumaLink with no Nebula needed, while `test game` blocks and `tests/**/test.json` suites launch Nebula headless and muted on a deterministic 60 FPS clock (out of the box on Windows x64 and Linux x64) to assert on actor fields, menu flows, live hot-reloads, fault-guard recovery, audio WAV recordings, and golden screenshots.

### Cross-Platform Freestanding ABI War Stories

Getting freestanding native mods to compile on one computer and load safely across 4 OSes and 2 CPU architectures with zero OS SDKs produced some gnarly low-level problems:

- **Stopping OS loaders from running mod code too early:** Normal `.dll`, `.so`, and `.dylib` files run `.init_array`, `DllMain`, or `__mod_init_func` the instant `LoadLibrary` or `dlopen` fires—*before* Nebula can even validate the mod or wrap it in the Fault Guard! Stopping that took a completely different trick on every OS: `-Wl,/NOENTRY -Wl,/NODEFAULTLIB` with custom `.CRT$XCA..XCZ` markers on Windows, `-fno-use-init-array` + a custom linker script (`luma_ctors.ld`) on Linux and Android, and a Mach-O section rewriter (`macho_ctors.py`) rewriting init sections to `S_REGULAR` on Apple platforms so `dyld` skips them and `luma.h` runs constructors strictly under Nebula's control.
- **Hidden intrinsics, stack probes, and cross-CPU float determinism:** Even with `-ffreestanding` and no libc, Clang still quietly emits calls to `memcpy`, `memmove`, `memset`, `memcmp`, Apple's `__bzero`, Windows `_fltused`, and Windows `__chkstk` whenever a function uses more than 4 KiB of stack. So `luma.h` carries hidden `no_builtin` implementations of all of them—including hand-written x64 and ARM64 inline assembly `__chkstk` stack probes. We also locked `-ffp-contract=off` (Clang fuses FMA by default on ARM64 but not x86-64, which broke bit-exact float parity between CPUs) and `-mno-outline-atomics` (stopping ARM64 Linux/Android from pulling in unlinked compiler-rt helpers), added `-Wl,-z,max-page-size=16384` for Android 15's 16 KiB-page devices, solved SysV vs. MSVC `va_list` ABI differences, and locked `/Brepro` + `--build-id=none` + sorted `1980-01-01` ZIP entries so `lumalink verify` reproduces byte-for-byte identical `.luma` files.
- **Android ART's hidden stack guard pages (`M-031`):** On Android, a 4 KiB stack overflow landed inside ART's internal protected guard pages *inside* the OS-reported stack bounds. Treating that as a normal access violation caused a double-fault inside our signal handler with zero crash report—fixed by checking a 64 KiB window on both sides of `stack.low`. Across **38 Nebula drops** and **15 LumaLink drops**, we also drove **73 dedicated modding QA tickets (`MODQA`)** down to zero, right down to 180% French UI scaling and making sure no stray key can ever slip past a permission modal.

### Dogfooding My Own Docs With a First-Person Camera Mod

It's way too easy to convince yourself your modding API and docs are intuitive when you wrote the engine. So before locking LumaLink v1.0.1, I built a full **First-Person Camera** mod for Super Mario Galaxy using *only* our public docs and LumaScript.

It compiled for all 9 platforms, localized into all 14 languages, and comes with **13 automated headless tests** covering normal movement, all 7 power-up forms, underwater swimming, walking completely upside-down around spherical planets (gravity vector `+1.0` to `-0.999`), losing a life and coming back, galaxy arrival cutscenes, and the Comet Observatory. Building a real mod from the outside immediately exposed subtle friction we fixed in Nebula and LumaKit right away—including 1-frame camera lag, `MR::hidePlayer` accidentally locking player input, missing relative mouse-look plumbing, and `MarioAccess::getPlayerActor` crashing if called before a stage finished loading.

![A first-person view in Beach Bowl Galaxy: a penguin close by, the sea with ruins under it, palm trees and a waterfall](first-person-beach-bowl.webp 'First-Person Camera in Beach Bowl Galaxy.')

![A first-person view from a grassy planet in Good Egg Galaxy, with a green pipe, a wooden rim, the sea and small planets in the sky](first-person-good-egg.webp 'First-Person Camera in Good Egg Galaxy.')

---

## Chapter 7: Getting Started

LumaLink v1.0.1 is available right now for **Windows** (x64 and ARM64, per-user install with no admin needed), **Linux** (x64 and ARM64, glibc 2.35+), and **macOS** (Apple Silicon and Intel; since it isn't notarized by Apple yet, download it with `curl` in Terminal using the install guide so Gatekeeper doesn't quarantine Setup). LumaLink runs on desktop and builds `.luma` mods for desktop and mobile targets alike; the bundled `lumalink test` kit works out of the box on Windows x64 and Linux x64 with Python 3 and Nebula 2.0.0 installed.

![LumaLink's Settings screen: Game target Nebula 2.0, Choose game.pak, and under Import your disc the line Preparing the game files with a Cancel button](lumalink-disc-import.webp 'LumaLink 1.0.1 importing a disc, on its Settings screen.')

- **Download LumaLink v1.0.1:** [github.com/keepvaibin/lumalink/releases/latest](https://github.com/keepvaibin/lumalink/releases/latest)
- **Modding Docs & LumaScript Reference:** [nebula.keepvaibin.com/modding/docs/](https://nebula.keepvaibin.com/modding/docs/)
- **14 Complete Example Mods & Tutorials** (starting from a tiny first tweak and going all the way up to a full custom galaxy with a custom boss *OrbKing*, Ghost Time Trials, Balloon World, LiveSplit Link, Online Leaderboards, and pure C mods): [nebula.keepvaibin.com/modding/docs/tutorials/](https://nebula.keepvaibin.com/modding/docs/tutorials/)

If you build something cool with LumaLink (even a tiny silly tweak), come show it off in the [Nebula Discord](https://discord.gg/2fJEdhAw2f)! I really can't wait to see what people end up making with this!
