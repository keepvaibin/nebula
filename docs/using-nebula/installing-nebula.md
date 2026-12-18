---
title: Installing Nebula
shortTitle: Install Nebula
intro: Install Nebula 2.0.0 on Windows, Linux, macOS or Android from your own Super Mario Galaxy disc image.
contentType: how-tos
---

## About installing Nebula

Nebula plays Super Mario Galaxy from your own disc image. The installer reads the disc image you choose and prepares the game from it. Nebula reads the North American (RMGE01), European (RMGP01) and Japanese (RMGJ01) discs, as an ISO, RVZ or WBFS file or an extracted disc folder. The Korean disc (RMGK01) is experimental: Nebula reads it, but it has not yet been tested on a real Korean disc.

Each disc plays in its own languages: the North American disc in English, French and Spanish; the European disc in English, French, German, Spanish, Italian and Dutch; the Japanese disc in Japanese; the Korean disc in Korean. Nebula's own menus use the game's language.

Download Nebula from the [latest Nebula release](https://github.com/keepvaibin/nebula/releases/latest). `SHA256SUMS` on the release page lists the SHA-256 of each download.

| System | Download | Needs |
|---|---|---|
| Windows | `Nebula-Setup.exe` | Windows 7 SP1 or later (64-bit), a GPU with Direct3D 11 or later. Direct3D 12 needs Windows 10. |
| Linux, one file | `Nebula-Linux-x86_64.AppImage` | x86-64, glibc 2.39 or later (for example Ubuntu 24.04 or Fedora 40), a Vulkan 1.1 driver. |
| Linux, package | `Nebula-Linux-x64.tar.gz` | The same as the AppImage. |
| macOS | `Nebula-macOS.zip` | macOS 12 or later, on Apple silicon or Intel. |
| Android | `Nebula-Android.apk` | Android 8 or later, 64-bit ARM, Vulkan 1.1. Tested on Qualcomm Adreno graphics; Arm Mali graphics are experimental. |

There is no App Store version for iPhone and iPad: you build Nebula on a Mac and install it yourself. See [Nebula on iPhone and iPad](ios.md).

## Installing Nebula on Windows

1. Download `Nebula-Setup.exe` from the [latest Nebula release](https://github.com/keepvaibin/nebula/releases/latest).

   The file is not code-signed, so Windows SmartScreen shows "Unknown publisher". Click **More info**, then **Run anyway**.

1. Select your game and click **Install**.
1. Start **Nebula** from the Start menu.

On Windows 7 and 8.1, Setup asks for the Universal C Runtime update (KB2999226) when Windows Update has not installed it. On Windows 7, mods' own shaders on Direct3D 11 also need the shader compiler update (KB4019990).

Nebula Setup also updates, repairs and uninstalls Nebula. Each update keeps the version before it. To go back to it, open Nebula Setup and choose **Restore Nebula VERSION**.

### Windows on ARM

Nebula runs on Windows on ARM through Windows' x64 emulation. Install it with `Nebula-Setup.exe` as on any other Windows PC.

## Installing Nebula on macOS

1. Unzip `Nebula-macOS.zip` and move `Nebula.app` to your Applications folder.
1. Open Nebula. Nebula is not signed by Apple, so macOS stops it the first time. Open **System Settings** > **Privacy & Security**, and click **Open Anyway**. The file `How to open Nebula.txt` in the download has the same steps.
1. Choose your disc image when Nebula asks for it.

## Installing Nebula on Android

1. Download `Nebula-Android.apk` on your device and open it. Allow your browser or file manager to install apps when Android asks.
1. Open Nebula and choose your disc image.

To update, install the new APK over the old one. Your saves and settings stay.

Nebula for Android is tested on phones and tablets with Qualcomm Adreno graphics. On Arm Mali graphics (for example Mali-G57 and Mali-G720) it is experimental: the game can stop during the opening there ([issue 82](https://github.com/keepvaibin/nebula/issues/82), [issue 83](https://github.com/keepvaibin/nebula/issues/83)). It has not been tested on a Mali device yet.

## Installing Nebula on Linux

Nebula for Linux comes as one file, `Nebula-Linux-x86_64.AppImage`, and as a package, `Nebula-Linux-x64.tar.gz`. On a Steam Deck, use the AppImage in Desktop Mode.

### The AppImage

1. Make the file executable: `chmod +x Nebula-Linux-x86_64.AppImage`, or tick **Allow executing file as program** in its properties.
1. Open it. The first start asks for your disc image.

The AppImage keeps the prepared game, your saves and the log in `~/.local/share/Nebula` (`$XDG_DATA_HOME/Nebula` when that is set), the same folder `install.sh` installs to, so the two share them. It needs FUSE (`fusermount3`, installed with most desktops). Without it, start it with `--appimage-extract-and-run`.

### The package

1. Unpack the package and open a terminal in its folder.
1. Run the installer.

   ```shell
   ./install.sh
   ```

1. When the installer asks, choose your Super Mario Galaxy disc image, such as an `.iso`, `.rvz` or `.wbfs` file. The installer opens a file chooser when your desktop has one, and asks in the terminal otherwise. To use an extracted game folder, give it with `--disc`.

By default, the installer installs Nebula for your user in `~/.local/share/Nebula`, adds a menu entry, and makes `.luma` files open in Nebula.

The unpacked folder holds `install.sh`, `README.txt` and two folders: `files` (the program) and `support` (what the installer copies to the install folder, among it `nebula-launch`, which starts the game). Start the game from the menu entry, or run `nebula-launch`.

If you start `install.sh` from a file manager instead of a terminal, it asks and answers in windows when `zenity` or `kdialog` is installed: whether to install for your user or as a portable folder (a folder named `Nebula` in the folder you choose), and your disc image. With `zenity`, a window shows how far preparing the game is; closing that window stops it, and nothing is installed. When it has nowhere to say something, it writes `nebula-message.txt` beside `install.sh` (or in your home folder). `nebula-launch` does the same when Nebula is not installed yet or the game stops with an error; the game's log is `~/.local/share/Nebula/logs/game.log`.

An update keeps the version that was there before, and first copies your saves, settings and the mods' small files to `update-backup/<that version>` in the data folder. `nebula-launch --rollback` goes back to that version, and the same command again goes forward. While the game files are being prepared or an update is being installed, a second start says so and ends.

### Installer options

To list the options, run `./install.sh --help`.

| Option | Effect |
|---|---|
| `--disc IMAGE` | Uses this disc image or extracted game folder. Without it, the installer asks. An update of an install that already has the game does not need it. |
| `--portable FOLDER` | Installs Nebula in this folder. Saves and settings are kept in the folder. |
| `--yes` | Does not ask questions. Installs for your user unless `--portable` is given. |

### Uninstalling Nebula on Linux

Run `uninstall.sh` in the installed folder, or choose **Uninstall Nebula** from the actions of Nebula's menu entry (right-click it in your app menu). Started from the menu, it asks in a window whether to keep your saves, settings, mods and game files; closing the window removes nothing.

```shell
./uninstall.sh
```

Your saves, settings, mods and game files stay. To remove them too, run `./uninstall.sh --all`.

## Updating Nebula

Nebula checks GitHub for a new version when it starts. To check now, open the settings and go to **SYSTEM** > **UPDATES** > **Check for updates**. To turn off the check at start, set **Check at start** to **OFF** and press **Apply**.

Updates are signed, and Nebula checks the signature before it installs one.

* **Windows:** select **Update** on the **UPDATES** page. Nebula closes, and Nebula Setup installs the new version.
* **macOS:** select **Update**, then **Restart**.
* **Linux:** select **Update**, then **Restart**. This works for the AppImage (the file is replaced, the old one kept beside it as `<name>.previous`) and for a copy installed by `install.sh`, for your user or portable; for any other copy, Nebula shows the new version, and you install it as you installed the old one.
* **Android:** install the new app over the old one.

## Further reading

* [Command-line arguments](command-line-arguments.md)
* [Keyboard and controller controls](keyboard-and-controller-controls.md)
