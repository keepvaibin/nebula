---
title: Installing Nebula
shortTitle: Install Nebula
intro: Install Nebula 2.0.2 on Windows, Linux, macOS, or Android using your Super Mario Galaxy disc image.
contentType: how-tos
---

## About installing Nebula

Nebula runs Super Mario Galaxy using assets prepared from your Super Mario Galaxy disc image. During setup, Nebula reads your disc image—as an `.iso`, `.rvz`, `.wia`, `.wbfs`, `.ciso`, or `.gcz` file, or an extracted disc folder—and builds the game data locally.

### Disc regions and languages

* **Verified discs:** North America (`RMGE01`), Europe (`RMGP01`), and Japan (`RMGJ01`) discs are fully verified.
* **Experimental discs:** Korea (`RMGK01`) is supported experimentally and has not yet been tested on a real Korean disc.
* **Languages:** Nebula's user interface supports 14 languages. In-game story and dialogue text uses the verified languages present on your disc:
  * **North America (`RMGE01`):** English, French, and Spanish
  * **Europe (`RMGP01`):** English, French, German, Spanish, Italian, and Dutch
  * **Japan (`RMGJ01`):** Japanese
  * **Korea (`RMGK01`):** Korean (experimental)

### Downloads and requirements

Download Nebula from the [latest Nebula release](https://github.com/keepvaibin/nebula/releases/latest). The `SHA256SUMS` file on the release page lists the SHA-256 checksum for each download.

| Platform | Download | Requirements |
|---|---|---|
| Windows | `Nebula-Setup.exe` | Windows 7 SP1 or later (64-bit) and a Direct3D 11-capable GPU. Direct3D 12 requires Windows 10 or later. |
| Linux (AppImage) | `Nebula-Linux-x86_64.AppImage` | x86-64, glibc 2.39 or later (such as Ubuntu 24.04 or Fedora 40), and a Vulkan 1.1 driver. |
| Linux (archive) | `Nebula-Linux-x64.tar.gz` | Same as the AppImage. |
| macOS | `Nebula-macOS.zip` | macOS 12 or later on Apple silicon or Intel. |
| Android | `Nebula-Android.apk` | Android 8 or later, 64-bit ARM, and Vulkan 1.1. Qualcomm Adreno GPUs are verified and supported; ARM Mali GPUs are currently experimental. |

> [!NOTE]
> Nebula is not distributed on the Apple App Store. To play on iPhone or iPad, build Nebula on a Mac and sideload it. For instructions, see [Nebula on iPhone and iPad](ios.md).

### Preparing the game

Nebula prepares the game from your disc below normal priority and leaves one processor free, so you can keep using the computer meanwhile. A phone with less than 6 GB of memory uses fewer. To choose the number of workers yourself, from 1 to 64, set the environment variable `NEBULA_IMPORT_WORKERS` before you run Nebula Setup or `nebula-launch`, or pass `--import-workers N` to `Nebula-Setup.exe` or `install.sh`, or `--workers N` to `nebula-import`.

## Installing Nebula on Windows

1. Download `Nebula-Setup.exe` from the [latest Nebula release](https://github.com/keepvaibin/nebula/releases/latest).

   > [!NOTE]
   > Because the installer is not code-signed, Windows SmartScreen displays an **Unknown publisher** warning. Select **More info**, then select **Run anyway**.

   > [!IMPORTANT]
   > Windows 11 **Smart App Control** is a different thing. Where it is on, Windows refuses to start Setup, and there is no **Run anyway** button. You can turn it off in **Windows Security** > **App & browser control** > **Smart App Control settings**. On an up-to-date Windows 11 you can turn it on again in the same place (an older version needs a reset of Windows for that), but it then blocks Nebula too. It is fine to leave it on and not install Nebula on that PC.
   >
   > If Windows says that the **side-by-side configuration is incorrect**, `Nebula-Setup.exe.manifest` lies next to Setup. Delete it: only updates read that file, on GitHub.

1. Select your disc image and click **Install**.
1. Launch **Nebula** from the Start menu.

The [ray tracing denoiser](#the-ray-tracing-denoiser) is selected for download in Setup. Clear its checkbox to install without it, which needs no internet connection.

On Windows 7 and 8.1, Setup requires the Universal C Runtime update (`KB2999226`) if Windows Update has not installed it. On Windows 7, custom mod shaders on Direct3D 11 also require the shader compiler update (`KB4019990`).

You can also use Nebula Setup to update, repair, or uninstall Nebula. Each update retains the previous version; to revert, open Nebula Setup and select **Restore Nebula VERSION**.

### Windows on ARM

Nebula runs on Windows on ARM through Windows x64 emulation. Install it using `Nebula-Setup.exe` the same way you would on any other Windows PC.

## Installing Nebula on macOS

1. Extract `Nebula-macOS.zip` and drag `Nebula.app` to your **Applications** folder.
1. Open **Nebula**. Because the app is not signed by Apple, macOS blocks it on the first launch. Open **System Settings** > **Privacy & Security** and click **Open Anyway**. You can also reference `How to open Nebula.txt` inside the archive.
1. Select your disc image when prompted.

The **Ray Traced** look on macOS needs macOS 14 or later and a GPU that supports Metal ray tracing, which every Apple silicon Mac has. On other Macs, the **Look** setting says why it is not available.

## Installing Nebula on Android

1. Download `Nebula-Android.apk` on your device and open it. Grant your browser or file manager permission to install unknown apps if prompted.
1. Open Nebula and select your disc image.
1. Tap **Play** to start the game.

To start the game without the launcher, open **Settings** > **Add to Home screen**, choose a name and, if you like, a picture. The shortcut opens the game directly.

To update Nebula on Android, choose **Update** in the app: it downloads the new version, and Android's installer asks you to confirm it. You can also install the new APK over the existing installation. Your saves and settings are preserved.

> [!WARNING]
> On Android, Qualcomm Adreno GPUs are verified and supported. ARM Mali GPUs (such as Mali-G57 and Mali-G720) are currently experimental and have not yet been tested on Mali hardware; the game may stop during the opening sequence ([issue 82](https://github.com/keepvaibin/nebula/issues/82), [issue 83](https://github.com/keepvaibin/nebula/issues/83)).

## Installing Nebula on Linux

Nebula for Linux is available as a standalone AppImage (`Nebula-Linux-x86_64.AppImage`) or an installer archive (`Nebula-Linux-x64.tar.gz`). On Steam Deck, use the AppImage in Desktop Mode.

### The AppImage

1. Make the file executable by running `chmod +x Nebula-Linux-x86_64.AppImage`, or enable **Allow executing file as program** in the file's properties.
1. Run the AppImage. On first launch, Nebula prompts you for your disc image.

The AppImage stores prepared game data, saves, and logs in `~/.local/share/Nebula` (or `$XDG_DATA_HOME/Nebula` if set). Because `install.sh` uses the same directory, both installation methods share these files.

#### Making the AppImage portable

To keep everything next to the AppImage, for example on a USB drive, do **one** of these before you start it:

* Make an empty file named `portable.txt` in the folder that holds the AppImage. Nebula then keeps its files in a folder named `data` beside it.
* Make a folder with the AppImage's full name followed by `.data`, such as `Nebula-Linux-x86_64.AppImage.data`. Nebula then keeps its files in that folder. Choose this if several programs share the folder.

The portable folder holds the prepared game, saves, settings, mods, and logs. Nothing goes to `~/.local/share/Nebula`, and Nebula does not read what is there. In-app updates keep the AppImage's name, so an updated AppImage goes on using the same folder.

A folder named `Nebula-Linux-x86_64.AppImage.home` also works. It is a feature of AppImages in general: the folder becomes the home folder of the program, so Nebula keeps its files in `.local/share/Nebula` inside it. If you have more than one of these, Nebula uses the `.data` folder first, then `portable.txt`, then the `.home` folder.

To move an existing setup, close Nebula and copy everything in `~/.local/share/Nebula` to the portable folder. You do not need to import your disc again. To go back, delete `portable.txt`, or rename the `.data` or `.home` folder.

If Nebula says that it cannot write to its portable folder, check that the drive is not read-only or full. Nebula does not switch to another folder by itself, because your saves would then be in two places.

#### If the AppImage does not start

Running an AppImage requires FUSE (`fusermount3`), which is preinstalled on most desktop distributions. If FUSE is unavailable, launch the AppImage with `--appimage-extract-and-run`.

### The package

1. Extract `Nebula-Linux-x64.tar.gz` and open a terminal in the extracted directory.
1. Run the installer:

   ```shell
   ./install.sh
   ```

1. Select your Super Mario Galaxy disc image (`.iso`, `.rvz`, `.wia`, `.wbfs`, `.ciso`, or `.gcz`) when prompted. The installer opens a graphical file picker if available, or prompts you in the terminal. To import from an extracted disc folder instead, pass it with `--disc`.

By default, `install.sh` installs Nebula for your user in `~/.local/share/Nebula`, creates an application menu entry, and associates `.luma` files with Nebula.

The extracted archive contains `install.sh`, `README.txt`, `files/` (the application binaries), and `support/` (helper scripts copied into the install folder, including the `nebula-launch` launcher). Launch the game from your application menu or by running `nebula-launch`.

If you run `install.sh` from a file manager rather than a terminal and `zenity` or `kdialog` is installed, it uses graphical dialogs to ask whether to install for your user or into a portable `Nebula` folder, and to select your disc image. With `zenity`, a progress window tracks preparation; closing that window cancels the installation cleanly. If no terminal or dialog tool is available, `install.sh` writes messages to `nebula-message.txt` next to `install.sh` (or in your home directory). `nebula-launch` follows the same fallback behavior if Nebula is not installed or exits with an error; the runtime log is written to `~/.local/share/Nebula/logs/game.log`.

Updates retain the previous version and back up your saves, settings, and small mod files to `update-backup/<previous-version>` inside the data directory. Run `nebula-launch --rollback` to revert to the previous version, or run it again to switch back. If you launch Nebula while game files are being prepared or an update is in progress, the second instance notifies you and exits.

### Installer options

Run `./install.sh --help` to view all available options.

| Option | Effect |
|---|---|
| `--disc IMAGE` | Uses the specified disc image or extracted disc folder instead of prompting. Optional when updating an installation that already has prepared game data. |
| `--import-workers N` | Prepares the game with `N` workers, 1 to 64. See [preparing the game](#preparing-the-game). |
| `--no-denoiser` | Installs without the [ray tracing denoiser](#the-ray-tracing-denoiser) and without asking about it. |
| `--portable FOLDER` | Installs Nebula into `FOLDER` and stores saves and settings inside it. |
| `--yes` | Runs non-interactively. Installs for the current user unless `--portable` is also specified. |

### Uninstalling Nebula on Linux

Run `uninstall.sh` from the installation directory, or right-click Nebula in your application menu and choose **Uninstall Nebula**. When launched from the menu, a dialog asks whether to keep your saves, settings, mods, and game files; closing the dialog cancels uninstallation.

```shell
./uninstall.sh
```

By default, your saves, settings, mods, and game files are kept. To remove them as well, run `./uninstall.sh --all`.

## The ray tracing denoiser

The **Ray Traced** look cleans its picture with a denoiser, NVIDIA NRD, which Nebula downloads once from its own release page (less than 1 MB). The **Original** and **Enhanced** looks do not use it, nor does the **Ray Traced** look while DLSS Ray Reconstruction or MetalFX cleans the picture.

* Nebula Setup on Windows and `install.sh` on Linux offer to download it while they install Nebula. An installation without an internet connection finishes without it.
* If it is not installed when you apply the **Ray Traced** look, Nebula asks to download it, and then to restart so that it can prepare its shaders. Without an internet connection, or if you decline, your settings stay as they were.
* On iPhone and iPad, Nebula cannot download it. The **Ray Traced** look is available there only on devices where MetalFX can denoise the picture; on others, the **Look** setting says why it is not available.

By downloading the denoiser, you accept the [NVIDIA RTX SDKs License](https://github.com/NVIDIA-RTX/NRD/blob/v4.18.0/LICENSE.txt). The license is also included in the download. Nebula checks the SHA-256 of every file and does not load a denoiser that differs from the one its version names.

## Updating Nebula

Nebula checks GitHub for updates automatically on startup. To check manually, open **Settings** > **SYSTEM** > **UPDATES** > **Check for updates**. To disable automatic checks, set **Check at start** to **OFF** and select **Apply**.

When a newer version is available, a notice at the title screen lists its changes. Where Nebula can update itself, **Update** installs the new version. **Later** closes the notice until you start Nebula again, and **Skip this version** stops it from appearing until an even newer version is released. You can still install a skipped version from the **UPDATES** page.

All updates are cryptographically signed, and Nebula verifies the signature before installing.

* **Windows:** Select **Update** on the **UPDATES** page. Nebula closes and Nebula Setup installs the new version.
* **macOS:** Select **Update**, then select **Restart**.
* **Linux:** Select **Update**, then select **Restart**. In-app updates work for the AppImage (which replaces the file and saves the previous version as `<name>.previous`) and for user or portable installations created by `install.sh`. For other installations, Nebula notifies you of the new release so you can install it manually.
* **Android:** Choose **Update** in the app, or install the new APK over your existing installation.

## Further reading

* [Command-line arguments](command-line-arguments.md)
* [Keyboard and controller controls](keyboard-and-controller-controls.md)
