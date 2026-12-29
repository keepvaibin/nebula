---
title: Playing through RecompLauncher
shortTitle: RecompLauncher
intro: RecompLauncher can set up and start Nebula and show its achievements. Read what Nebula tells the launcher, when an unlock counts as Ranked, and where the files are.
contentType: reference
---

## About RecompLauncher

[RecompLauncher](https://recomplauncher.com) is a separate program that installs, starts and tracks recompiled games. Nebula works with it in two ways:

* The Linux AppImage and the Mac zip carry a `recomplauncher.json` file, which tells the launcher what to ask you for, how to prepare the game from your disc image, how to start Nebula, and where the saves, settings, mods and logs are. Every release has the same file as a download of its own.
* While the launcher runs Nebula, Nebula tells it which achievements you unlock.

Nebula started on its own does none of this. It opens no connection and writes no extra file.

## Downloads that work with it

| Download | What the launcher can do |
| --- | --- |
| Linux AppImage | Asks for your disc image, prepares the game from it and plays. |
| Mac zip | Asks for your disc image, prepares the game from it and plays. |
| Android app | Plays. Nebula asks for your disc image itself. The launcher cannot copy the app's saves. |
| Windows installer (`Nebula-Setup.exe`) | Nothing. The launcher does not run installers. |
| Linux `tar.gz` | Nothing. It is an installer. |

## Preparing the game

The launcher's setup screen asks for your disc image, or a folder it was extracted to, and hands it to Nebula:

```sh
./Nebula-Linux-x86_64.AppImage --prepare --game "galaxy.iso" --data "folder"
```

This opens no window and takes a few minutes. It prints `progress` lines from 0 to 1. A disc image Nebula cannot use is answered with `wrong-input game` and the reason, and the exit code 1. The prepared game is `content/game.pak` in the data folder. With the same disc image again, there is nothing to do and it says so.

## Where the files are

On Linux and the Mac, under the launcher, Nebula keeps the prepared game, saves, settings, mods and logs in the folder the launcher gives it (`recompdata` in the game's folder). The Android app keeps its files in the app's own storage, as always. A copy of Nebula you installed yourself keeps its own folder, and its saves are not moved. To carry a save over, export it from **Settings** in one copy and import it in the other. An imported save ends Ranked for that session.

The launcher installs new versions of Nebula, so Nebula does not look for updates of its own there.

## What Nebula sends

The launcher names a channel on your own computer when it starts Nebula (`RL_SESSION`). Nebula sends it:

* its version,
* the list of its achievements, and the achievements of your mods with each mod's name,
* each achievement you unlock, and the ones you had already,
* when a save file is loaded,
* when the session stops counting as Ranked, with the reason.

Nebula reads what the launcher sends and ignores it. Nebula's own achievement notice stays on screen, so you may see a notice from the launcher too. Nothing is sent to a server by Nebula. The game does not wait for the launcher.

A mod achievement that is hidden is listed as "Hidden achievement" until you unlock it.

## Ranked and Casual

An unlock can be Ranked only in a session that nothing changed. These make a session Casual, and it stays Casual until you close Nebula:

* a mod that is on, or one you turn on while playing (LumaKit, which comes with Nebula, does not count),
* any mod achievement,
* developer options (`--dev-mode`, `--mod-dev`, `--mandatory-mod`),
* importing a save, or bringing in a save from an older version,
* on Windows and Linux, another game module (`--module`).

A test run sends nothing at all: `--benchmark`, `--seconds`, `--start-check`, `--extension`, or a hidden start. Benchmarks and a mod's temporary session save unlock no achievements.

The settings under **Controls** and **Accessibility**, such as Co-Star, Spin help or a toggle for crouching, do not end Ranked. Nebula cannot tell that a save file, a game file or the program itself was changed outside Nebula.

## Related articles

* [Command-line arguments](command-line-arguments.md)
* [Achievements for other programs](../achievements-hook.md)
