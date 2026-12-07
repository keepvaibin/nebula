---
title: Installing Nebula
shortTitle: Install Nebula
intro: Install Nebula on Windows or Linux from your own Super Mario Galaxy disc image.
contentType: how-tos
---

## About installing Nebula

Nebula plays Super Mario Galaxy from your own disc image. The installer reads the disc image you choose and prepares the game from it.

## Installing Nebula on Windows

1. Download `Nebula-Setup.exe` from the [Nebula 1.0.2 release](https://github.com/keepvaibin/nebula/releases/tag/v1.0.2).

   The file is not code-signed, so Windows SmartScreen shows "Unknown publisher". Click **More info**, then **Run anyway**.

1. Select your game and click **Install**.
1. Start **Nebula** from the Start menu.

Nebula Setup also updates, repairs and uninstalls Nebula. Each update keeps the version before it. To go back to it, open Nebula Setup and choose **Restore Nebula VERSION**.

### Windows on ARM

Nebula runs on Windows on ARM through Windows' x64 emulation. Install it with `Nebula-Setup.exe` as on any other Windows PC.

## Installing Nebula on Linux

Nebula for Linux comes as one file, `Nebula-Linux-<arch>.AppImage`, and as a package named `Nebula-Linux-<arch>.tar.gz`.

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

Nebula checks GitHub for a new version when it starts. To check now, open the settings and go to **SYSTEM** > **UPDATES** > **Check for updates**. To turn off the check at start, set **Check at start** to **OFF**.

Updates are signed, and Nebula checks the signature before it installs one.

* **Windows:** select **Update** on the **UPDATES** page. Nebula closes, and Nebula Setup installs the new version.
* **macOS:** select **Update**, then **Restart**.
* **Linux:** select **Update**, then **Restart**. This works for the AppImage (the file is replaced, the old one kept beside it as `<name>.previous`) and for a copy installed by `install.sh`, for your user or portable; for any other copy, Nebula shows the new version, and you install it as you installed the old one.
* **Android:** install the new app over the old one.

## Further reading

* [Command-line arguments](command-line-arguments.md)
* [Keyboard and controller controls](keyboard-and-controller-controls.md)
