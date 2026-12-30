# Nebula

[![Listed on Reversed with AI](https://reversedwithai.com/badge.svg)](https://reversedwithai.com/p/super-mario-galaxy-6e3b5348)

<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="installer/assets/nebula-icon-light.svg" />
    <img src="installer/assets/nebula-icon-dark.svg" alt="Nebula icon by laihco" width="120" height="120" />
  </picture>
</p>

Nebula is an unofficial native PC port of **Super Mario Galaxy** for Windows, Linux, macOS and Android. You need your
own copy of the game.

Website: [nebula.keepvaibin.com](https://nebula.keepvaibin.com/)

The current release is on the [Releases page](https://github.com/keepvaibin/nebula/releases/latest) (Windows, Linux, macOS, Android).
[Nebula 1.0.2](https://github.com/keepvaibin/nebula/releases/tag/v1.0.2) (Windows) stays available. This branch (`main`) is Nebula 2.

[Download Nebula 2](https://github.com/keepvaibin/nebula/releases/latest) ·
[Download 1.0.2](https://github.com/keepvaibin/nebula/releases/tag/v1.0.2) ·
[Install](docs/using-nebula/installing-nebula.md) ·
[Controls](docs/using-nebula/keyboard-and-controller-controls.md) ·
[Modding](docs/modding/index.md) ·
[Build from source](#build-from-source)

Not affiliated with or endorsed by Nintendo.

## What's in Nebula 2

Nebula 1 was a static recompilation of the original executable for Windows. Nebula 2 is built directly from the
[Petari](https://github.com/SMGCommunity/Petari) C++ decompilation and replaces the console-era engine layers (graphics,
audio, loading, UI, particles, input and saves) with native ones while keeping the original gameplay, physics and
60 Hz game logic intact.

- **Platforms and renderers:** Windows 7 SP1–11 (Direct3D 12, Direct3D 11 and Vulkan in one install), Linux (x86-64,
  Vulkan), macOS 12+ (Apple Silicon and Intel, Metal) and Android 8+ (Vulkan, including custom Turnip drivers).
- **Regions and languages:** North America (RMGE01), Europe (RMGP01) and Japan (RMGJ01) discs, each in its own
  languages, with Nebula's menus in the game's language. Korea (RMGK01) is experimental: not yet tested on a real disc.
- **iPhone and iPad:** iOS and iPadOS 16+, built on a Mac and sideloaded ([how to](docs/using-nebula/ios.md)). These
  builds have only been started in the iOS Simulator, never on a real device.
- **Graphics:** Three looks: Original, Enhanced, and Ray Traced (traced lighting, shadows, reflections and water on
  Direct3D 12 or Vulkan with a GPU that has inline ray queries, or Metal on macOS 14+ with a GPU that supports ray
  tracing; LOW to ULTRA presets; DLSS Ray Reconstruction, MetalFX (macOS 26) or the built-in denoiser, NVIDIA NRD, downloaded once). 3D water with rolling
  swells, shore foam and whitecaps. Draw-list renderer with 10-bit color blending, stencil shadows, precompiled shader
  pipelines, arbitrary aspect ratios, HDR, MSAA/SMAA/DLAA, SSAO/GTAO, dynamic resolution, curved surface
  smoothing, Dolphin-format texture packs and, on Windows, replacement movies (MP4, MKV, WebM).
- **Upscaling and frame rate:** DLSS, FSR 1, FSR 3, XeSS, SGSR 2 and MetalFX, plus native frame interpolation for high
  refresh-rate displays, DLSS/FSR Frame Generation and NVIDIA Reflex.
- **Audio and text:** Native floating-point mixer at your device's sample rate with per-category volume controls (music,
  voices, cutscenes, ambience) and crisp signed-distance-field fonts.
- **Mods and setup:** No compiling during install — Nebula Setup imports your disc once into a `game.pak`, supports
  portable installs and signed updates, and runs cross-platform `.luma` mods with LumaKit and
  [LumaLink](https://github.com/keepvaibin/lumalink).

## What's in this repository

| Part | What it is | Source |
|---|---|---|
| Nebula | The game. Runs Super Mario Galaxy and includes the settings menu, mods, saves and updates. | `runtime/`, `native/`, `platform/` |
| Game module | The game code from the [Petari](https://github.com/SMGCommunity/Petari) decompilation, compiled natively for each platform (`smg_game.dll` on Windows). | `native/` |
| Nebula Setup | Windows installer. Installs, updates, repairs and uninstalls Nebula, or sets up a portable copy. | `installer/native/` |
| Nebula starter | The `Nebula.exe` in the install folder. Starts the installed version of the game. | `installer/native/start.cpp` |
| Game importer | Reads your disc image and cooks the game files into `game.pak`. Setup and the Android app use it. | `crates/nebula-import` |
| Android app | Sets up the game from your disc image and runs Nebula on Android. | `platform/android/` |
| Linux package | An AppImage (one file that runs as it is), and a folder with `install.sh` that installs Nebula for the current user or as a portable copy. | `installer/package-linux.sh`, `installer/linux/` |
| macOS app | `Nebula.app`. | `platform/apple/` |
| LumaKit | The library mod that comes with the game, built from LumaLink's source. | `installer/lumakit/` |
| Website & assets | The player site, docs and canonical icon masters. | `website/`, `installer/assets/` |

[LumaLink](https://github.com/keepvaibin/lumalink) is a separate app for making, checking and converting mods.

## Credits and how Nebula was made

- **Icons, art and website:** [laihco](https://github.com/laihco) created the Nebula icons, brand artwork and website.
  No AI was used to generate or create any icons or artwork in this project.
- **Code:** AI tools were used to help write and maintain parts of Nebula's host, renderer, installer, tests and
  documentation, directed, reviewed and tested by the project's author.
- **Game decompilation:** The game's own logic, including Mario's physics, comes from the
  [Petari](https://github.com/SMGCommunity/Petari) decompilation by SMGCommunity, adapted for native 64-bit,
  little-endian platforms.

## Requirements

- Super Mario Galaxy (revision 0) as a disc image (ISO, RVZ, WIA, WBFS, CISO, GCZ) or extracted folder: North America
  (RMGE01), Europe (RMGP01) or Japan (RMGJ01). Korea (RMGK01, revision 0 or 1) is experimental: not yet tested on a real
  disc.
- Windows 7 SP1 or later, 64-bit (Direct3D 12 needs Windows 10); a CPU with SSE4.2; 4 GB of RAM; a GPU with Direct3D 12 or
  Direct3D 11
- Linux on x86-64 with glibc 2.39 or later (for example Ubuntu 24.04 or Fedora 40) and a Vulkan 1.1 driver
- macOS 12 or later, on Apple silicon or Intel
- Android 8 or later, 64-bit ARM, with Vulkan 1.1. Tested on Qualcomm Adreno graphics; Arm Mali graphics (for example
  Mali-G57 and Mali-G720) are experimental, and the game can stop during the opening there (issues 82 and 83).
- Not tested: AMD graphics cards, the Steam Deck, Windows 7, Intel Macs, ray tracing on Intel Arc, and HDR,
  controllers, gyro and sound by hand on a Linux desktop.

## Install

- **Windows:** run `Nebula-Setup.exe`, choose your game and select **Install**. Start Nebula from the Start menu.
  Choose **Portable (choose a folder)** to keep Nebula in one folder instead.
- **Linux:** make the AppImage executable and open it, or unpack the package and run `./install.sh`. An empty file named
  `portable.txt` beside the AppImage keeps everything in a folder `data` beside it.
- **macOS:** unzip the download, move `Nebula.app` to Applications and open it. The first time, click **Open Anyway** in
  **System Settings > Privacy & Security**.
- **Android:** install the app and choose your disc image.

Nebula checks GitHub for a new version at start and shows it on the home screen. **Settings > SYSTEM > UPDATES** has
**Check for updates**, and **Check at start** turns the start's check off. Updates are signed; Nebula verifies each
download before installing it. On Windows, Nebula Setup installs the update; on macOS and on Linux (the AppImage, or a copy
installed by `install.sh`), Nebula installs it itself. To go back to the previous version on Windows, choose **Restore** in
Nebula Setup.

See [Installing Nebula](docs/using-nebula/installing-nebula.md) for details.

## Settings

Press **F1** on a keyboard, **View + Menu** on an Xbox controller or **Minus + Plus** on a Switch controller to open
the settings in the game. Every setting is available on every platform. On Windows, Linux and macOS, **F2** saves a
screenshot to the `screenshots` folder beside your saves; **Settings > GENERAL > Screenshot key** changes the key.

## Saves

Each release of the game keeps its save as `<code>/Nebula.sav` in the saves folder (`RMGE` North America, `RMGP`
Europe, `RMGJ` Japan, `RMGK` Korea). On Windows the saves folder is `%LOCALAPPDATA%\Nebula\saves`; on Linux,
`~/.local/share/Nebula/saves`.

To import or export saves, open **Settings > GENERAL > SAVES**. **Import saves** reads a `.zip` exported by Nebula, a
`Nebula.sav`, a `GameData.bin` from Dolphin, a Wii or the Nintendo Switch release, or a Wii SD card save
(`data.bin`). Choose **Replace** to confirm; Nebula moves the save it replaces to a dated backup folder beside the
saves folder and restarts. **Export saves** writes all saves to one `.zip` file where you choose.

To import a Dolphin save, right-click Super Mario Galaxy in Dolphin, choose **Open Wii Save Folder**, and import the
`GameData.bin` from that folder.

## Languages

Each disc plays in its own languages, and Nebula's menus use the game's language. The North American, European and
Japanese discs hold ten language versions between them (English, French and Spanish each in a North American and a
European version).

| Disc | Languages |
|---|---|
| North America (RMGE01) | English, French, Spanish |
| Europe (RMGP01) | English, French, German, Spanish, Italian, Dutch |
| Japan (RMGJ01) | Japanese |
| Korea (RMGK01) | Korean (experimental: not yet tested on a real disc) |

## Mods

A mod is a single `.luma` file that works on every platform and every supported disc. To add one, drop it on the game
window or open **Settings > MODS**. Use [LumaLink](https://github.com/keepvaibin/lumalink) to make mods and to convert
Riivolution mods and texture packs. See the [modding documentation](docs/modding/index.md).

## Build from source

Tools:

- CMake 3.24 or later, and Ninja
- LLVM 21 or later (game module)
- Rust stable with the MSVC target (game importer)
- Visual Studio 2022 C++ tools and the Windows SDK (Windows host and Setup)

In PowerShell, run `. .\tools\enter_msvc_environment.ps1` first. CMake downloads the other dependencies from pinned
archives and checks each by SHA-256.

### Import the game

```powershell
cargo build --release --locked -p nebula-import
.\target\release\nebula-import.exe identify D:\Games\SMG.rvz
.\target\release\nebula-import.exe import D:\Games\SMG.rvz --output D:\nebula\content
```

`identify` must report RMGE01, RMGP01, RMGJ01 or RMGK01. An extracted game folder also works. The content folder then holds
`game.pak`.

### Build the host

```powershell
cmake -S . -B build\host -G Ninja -DCMAKE_BUILD_TYPE=Release -DNEBULA_VULKAN=ON -DNEBULA_D3D11=ON
cmake --build build\host --target Nebula NebulaVk NebulaD11
```

This builds one program for each renderer: `Nebula.exe` (Direct3D 12), `NebulaVk.exe` (Vulkan) and `NebulaD11.exe`
(Direct3D 11). `Nebula.exe` starts the other two when **Renderer** in **Settings** or `--renderer` asks for them. The
programs are built for AVX2. For CPUs without AVX2, configure a second folder with `-DNEBULA_HOST_BASELINE=ON`. It
builds `Nebula-x86-64-v2.exe`, `NebulaVk-x86-64-v2.exe` and `NebulaD11-x86-64-v2.exe`, which go beside the others.

### Build the game module

```powershell
.\native\build.ps1 -Petari native\petari -Build build\game
```

This builds `build\game\smg_game.dll` and `build\game\x86-64-v2\smg_game.dll` (CPUs without AVX2). Add `-Pgo` for a
release build with ThinLTO and the profile in `native/pgo`.

### Build on Linux

```sh
sh tools/fetch_build_deps.sh deps
sh platform/linux/build_linux.sh -d deps -l <LLVM folder> -w build/linux
```

`build_linux.sh` builds the host (`nebula`), the game module (`libsmg_game.so` and `libsmg_game_plain.so`) and the
game importer into `build/linux/bin`, with clang from LLVM 21 or later. It also needs the development packages of
SDL's system libraries (X11, Wayland, ALSA, PulseAudio, D-Bus and udev).

### Build on macOS

Needs a Mac with Xcode (its command-line tools and Metal compiler) and none of the steps need an administrator: every
tool goes in a folder of your own. Tools: CMake 3.24 or later and Ninja on `PATH` (the CMake app's universal download
and Ninja's release binary both work from your home folder), Rust from rustup, and a release of LLVM 21 or later
unpacked into `<tools>/toolchain/llvm` together with the same release's source (for libc++).

```sh
sh tools/fetch_build_deps.sh <tools>/deps apple
sh platform/apple/build_libcxx.sh <llvm source> <tools>/toolchain/llvm <tools>/toolchain/libcxx macos arm64
LLVM_ROOT=<tools>/toolchain/llvm sh platform/apple/build_macos.sh -t <tools> -w build/macos
```

`build_macos.sh` builds `build/macos/Nebula.app` (the Metal renderer, the game module and the game importer) and
`Nebula-macOS.zip`. `-a "arm64 x86_64"` makes a universal app for Intel Macs too (build libc++ for `x86_64` first and
add the `x86_64-apple-darwin` Rust target). Open `Nebula.app` and choose your disc image: the first start imports it.

### Run

Put `Nebula.exe` and `smg_game.dll` in one folder, then run:

```powershell
.\Nebula.exe --pak D:\nebula\content\game.pak --saves "$env:LOCALAPPDATA\Nebula\saves"
```

### Run the tests

Every check, from one command at four levels: `--quick` (minutes), `--main` (what moves main, with an Android device
named by `--tablet`), `--long` and `--final` (docs/plan/04-GATE-AND-MAIN.md). The runs in the game need `game.pak`:

```powershell
python tools/gate/gate.py --quick --pak D:\nebula\content\game.pak
```

The unit tests alone:

```powershell
cmake -S . -B build\host -DNEBULA_EXTRA_CMAKE=tools/test_driver/test_driver.cmake
cmake --build build\host
ctest --test-dir build\host --output-on-failure
.\native\build.ps1 -Petari native\petari -Build build\game -Target native_tests
ctest --test-dir build\game --output-on-failure
cargo test -p nebula-import -p luma-validate
```

On Linux and macOS, `cmake -S tests/unit -B build/unit` builds the same unit tests.

### Build the packages

- Windows: `installer\build-native-setup.ps1` builds `Nebula-Setup.exe` and the Nebula starter.
- Android: `platform\android\build_apk.ps1` builds the app.
- Linux: `installer/package-linux.sh --bin build/linux/bin --version <version> --shipped <folder>` builds
  `Nebula-Linux-<arch>.tar.gz`.
- macOS: `platform/apple/build_macos.sh` builds `Nebula.app` and `Nebula-macOS.zip`.

Each script lists its arguments at the top. Each takes a folder holding `lumakit.luma` (`-ShippedMods`, `--shipped`
or `-m`): copy `installer/lumakit/lumakit.luma` there. `tools/build_lumakit.py` builds LumaKit from LumaLink's
`lumakit` folder, at the LumaLink commit in `tools/lumacore/lumalink.commit`, and checks that the file in
`installer/lumakit` is that build.

### Make a release

1. Write the release notes in `.github/release-notes/<version>.md`.
2. Push the tag `v<version>`. The [release workflow](.github/workflows/release.yml) builds every package into a draft
   release. To build the packages without a release, run the workflow with **dry run**.
3. On the PC with the release keys, run `tools\release_finish.py`. It compares the draft with what the workflow checked, signs
   the Android app and adds the signatures that the updates check.
4. Publish the draft release.

[Making a release](docs/releasing.md) has each step.

## Known issues

- Heavy background CPU load can make the audio skip.
- HD replacement movies at 4K need hardware video decoding.

Report problems on the [issue tracker](https://github.com/keepvaibin/nebula/issues). If Nebula closes unexpectedly,
attach the crash report: [where it is on each system](docs/using-nebula/error-codes.md#about-error-codes).

## License

Nebula is Copyright (C) 2026 keepvaibin and licensed under the GNU General Public License v3.0 only
([LICENSE](LICENSE)). It is open source, closed contribution: forks must keep the attribution [NOTICE](NOTICE) asks
for, and pull requests are not accepted at this time ([CONTRIBUTING.md](CONTRIBUTING.md)). Third-party code and its
licenses are listed in [THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md).

Nebula builds on the Petari decompilation (SMGCommunity), Aurora, Dusklight, SMAA, AMD FidelityFX, NVIDIA
Streamline and the `nod` disc library.

"Super Mario Galaxy", "Wii" and "Nintendo" are trademarks of Nintendo.
