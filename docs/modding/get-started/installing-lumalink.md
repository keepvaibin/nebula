---
title: Installing LumaLink
shortTitle: Install LumaLink
intro: Install LumaLink on Windows, Linux, or macOS (x64 or ARM64) to create, validate, build, test, and pack Nebula mods.
contentType: get-started
---

## About LumaLink

> [!TIP]
> **[HD cutscenes & Switch (Hagi) assets](hd-cutscenes-and-switch-assets.md)**
> How to use the HD cutscenes from your own Switch copy or Wii cutscenes you upscaled yourself, and why Switch textures don't work in Nebula yet.

LumaLink is the official modding toolkit for Nebula on Windows, Linux, and macOS. It includes:

* The **LumaLink** desktop app.
* The `lumalink` command-line tool.

LumaLink Setup installs both tools along with the bundled C toolchain (`clang` and `lld`) and LumaKit. Setup installs per-user and does not require administrator privileges.

> [!NOTE]
> LumaLink is a desktop authoring tool and does not run on Android or iOS. Build and pack your `.luma` file on a computer, then transfer it to your phone or tablet.

## Choosing a Setup

Download the installer that matches your operating system and CPU architecture:

| Operating system | Installer |
|---|---|
| Windows (x64) | `LumaLink-Setup.exe` |
| Windows (ARM64) | `LumaLink-Setup-windows-arm64.exe` |
| Linux (x64) | `LumaLink-Setup-linux-x64` |
| Linux (ARM64) | `LumaLink-Setup-linux-arm64` |
| macOS (Apple silicon) | `LumaLink-Setup-macos-arm64` |
| macOS (Intel) | `LumaLink-Setup-macos-x64` |

> [!NOTE]
> On Windows on ARM, `lumalink test` is unavailable because the automated test harness targets Windows x64 and Linux x64. All other commands (`new`, `build`, `check`, `pack`, and `run`) work normally.

## Installing LumaLink on Windows

1. Download `LumaLink-Setup.exe` from the [latest LumaLink release](https://github.com/keepvaibin/lumalink/releases/latest) (or `LumaLink-Setup-windows-arm64.exe` on Windows on ARM).

   To download with PowerShell instead, run the command for your architecture:

   ```shell
   curl.exe -fLO https://github.com/keepvaibin/lumalink/releases/latest/download/LumaLink-Setup.exe
   curl.exe -fLO https://github.com/keepvaibin/lumalink/releases/latest/download/LumaLink-Setup-windows-arm64.exe
   ```

2. Run the downloaded executable, review your setup options, and click **Install**.
3. Open a new terminal and verify the installation:

   ```shell
   lumalink --version
   ```

## Installing LumaLink on Linux

LumaLink Setup requires glibc 2.35 or later (for example, Ubuntu 22.04+, Debian 12+, or Fedora 36+).

1. Download and run the installer for your architecture.

   On x64:

   ```shell
   curl -fLO https://github.com/keepvaibin/lumalink/releases/latest/download/LumaLink-Setup-linux-x64
   chmod +x LumaLink-Setup-linux-x64
   ./LumaLink-Setup-linux-x64
   ```

   On ARM64:

   ```shell
   curl -fLO https://github.com/keepvaibin/lumalink/releases/latest/download/LumaLink-Setup-linux-arm64
   chmod +x LumaLink-Setup-linux-arm64
   ./LumaLink-Setup-linux-arm64
   ```

2. Choose your setup options and click **Install**.

## Installing LumaLink on macOS

1. Open **Terminal**, then download and run the installer for your Mac.

   On Apple silicon:

   ```shell
   curl -fLO https://github.com/keepvaibin/lumalink/releases/latest/download/LumaLink-Setup-macos-arm64
   chmod +x LumaLink-Setup-macos-arm64
   ./LumaLink-Setup-macos-arm64
   ```

   On Intel:

   ```shell
   curl -fLO https://github.com/keepvaibin/lumalink/releases/latest/download/LumaLink-Setup-macos-x64
   chmod +x LumaLink-Setup-macos-x64
   ./LumaLink-Setup-macos-x64
   ```

2. Choose your setup options and click **Install**.

> [!NOTE]
> LumaLink is not notarized with Apple. Download it with `curl` as shown above so macOS Gatekeeper does not quarantine the installer.

## Setup options

| Option | Default | Effect |
|---|---|---|
| **Add LumaLink to PATH** | On | Makes `lumalink` available in every new terminal window. |
| **Start menu shortcut** (Windows), **Applications menu entry** (Linux), or **Add to Applications** (macOS) | On | Adds the LumaLink desktop app to your application launcher. |
| **Desktop shortcut** | Off | Creates a shortcut to LumaLink on your desktop. |
| **Check for updates when LumaLink starts** | On | Tells you when a newer release is available, as described in [Updating LumaLink](#updating-lumalink). |

You can also choose the install directory. Setup remembers your selections when you run it again.

### Where LumaLink is installed

| Item | Windows | Linux | macOS |
|---|---|---|---|
| Install folder | `%LOCALAPPDATA%\Programs\LumaLink` | `~/.local/share/lumalink` | `~/Library/LumaLink` |
| Desktop app | Start menu: **LumaLink** | Applications menu: **LumaLink** | `~/Applications/LumaLink.app` |
| Uninstall | **Settings** > **Apps** > **Installed apps** | `~/.local/share/lumalink/LumaLink-Setup --uninstall` | `~/Library/LumaLink/LumaLink-Setup --uninstall` |

Uninstalling LumaLink does not delete your mod projects. It removes installed SDK targets and game files imported through LumaLink.

### How Setup changes PATH

When **Add LumaLink to PATH** is enabled, any new terminal session can run `lumalink` from any directory. Existing terminals must be restarted to pick up the change.

* **Windows:** Adds LumaLink's folder to your user `PATH` variable (leaving the system `PATH` untouched).
* **Linux and macOS:** Writes `env` and `env.fish` inside the install folder and appends one sourced line ending with `# LumaLink Setup` to `~/.profile`, `~/.bashrc`, `~/.bash_profile`, `~/.zshenv`, and `~/.config/fish/conf.d/lumalink.fish`. These lines are removed again when you uninstall LumaLink.

If you opt out of modifying `PATH`, invoke LumaLink by its full path (for example, `~/.local/share/lumalink/lumalink --help`).

### Opening .luma files

On Windows and Linux, Setup registers LumaLink in the **Open with** menu for `.luma` files. If Nebula is installed, double-clicking a `.luma` file still launches Nebula.

## Installing LumaLink from a script

For headless machines or CI environments, pass `--silent` to install without a GUI:

```shell
LumaLink-Setup --silent
```

| Option | Effect |
|---|---|
| `--desktop-shortcut` | Creates a desktop shortcut. |
| `--folder FOLDER` | Installs to `FOLDER` (must be an absolute path). |
| `--no-menu` | Skips creating Start menu or Applications menu entries (`--no-start-menu` is also accepted on Windows). |
| `--no-path` | Skips adding LumaLink to `PATH`. |
| `--no-update-check` | Disables automatic update checks. |
| `--uninstall` | Uninstalls LumaLink (combine with `--silent` for headless removal). |

> [!TIP]
> On Linux over SSH or without an active display server, always pass `--silent`.

## Updating LumaLink

When automatic update checks are enabled, the desktop app checks at most once per hour and the CLI checks at most once per day.

To update manually at any time:

```shell
lumalink update
```

LumaLink verifies that the downloaded installer matches the release version and is signed with the official LumaLink release key before running it. Anything that fails verification is deleted immediately.

## Connecting LumaLink to the game

LumaLink bundles the mod SDK for its matching Nebula release—including the game description, C SDK headers, and LumaKit. Because this target is bundled, `new`, `build`, `check`, and `pack` work even on machines where Nebula is not installed.

List your installed SDK targets:

```shell
lumalink target list
```

LumaLink looks for its bundled SDK in the `targets` folder next to the executable. If you relocate the binary manually, move `targets` alongside it; otherwise, add an SDK manually from `Nebula-<version>-ModSDK.zip` with `lumalink target add`.

Validation rules that inspect original game assets require access to your game files. If the matching version of Nebula is installed on your machine, LumaLink reads those files automatically. Otherwise, import them once from your Super Mario Galaxy disc image:

```shell
lumalink import "Super Mario Galaxy.iso"
```

`lumalink run` and `lumalink test` require the installed version of Nebula to match the active SDK target. To target a different Nebula release, install its SDK with `lumalink target add`. For more information, see [lumalink target](../reference/lumalink-commands/target.md) and [lumalink import](../reference/lumalink-commands/import.md).

## Next steps

* [Quickstart for Nebula mods](quickstart.md)
* [LumaLink commands](../reference/lumalink-commands/index.md)
