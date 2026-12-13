---
title: Reloading a mod while playing
shortTitle: Reload while playing
intro: Play your mod in dev mode so that each change you save is put into the running game and reloaded, on saves of its own.
contentType: how-tos
---

## About dev mode

Dev mode is for the person who makes a mod. When you play a mod folder, LumaLink starts the game in dev mode for that mod. In dev mode:

* Your mod's code and every permission it declares are allowed without the question players see. Nothing is saved, so the next start without dev mode asks as usual.
* A crash doesn't turn your mod off for the next start, even when the crash names it. Other mods follow the usual rules. For more information, see [When a mod fails](../concepts/when-a-mod-fails.md#the-next-start-after-a-crash).
* Each time you save a change, LumaLink puts it into the running game and the game reloads it. The code is always reloaded. Which other files are depends on your Nebula, and LumaLink names them when the game starts.
* The game plays on saves of their own, so testing never writes over your own save files.
* The dev toolkit, a mod of tools for testing, is loaded with your mod.

Dev mode is available on Windows, Linux, and macOS. Nebula for Android and iOS has no dev mode.

An older Nebula, from before dev mode had its own saves, still plays your mod folder in dev mode, with less: only changes to the code are reloaded, the game plays on your own saves, and the dev toolkit is not loaded. LumaLink says so when the game starts. Update Nebula to get the rest.

## Prerequisites

* Nebula, installed with Nebula Setup, or a portable copy of Nebula with your game imported. For a portable copy, add `--bin` and the copy's folder to `lumalink run`, for example `lumalink run moon-jump --bin D:\Games\Nebula-portable`. The game keeps that copy's mods and saves in its own `data` folder.
* LumaLink. For more information, see [Installing LumaLink](../get-started/installing-lumalink.md).
* A mod folder. For more information, see [Creating a mod](creating-a-mod.md).

## Starting the game in dev mode

Use the LumaLink window or the command line.

### Starting from the LumaLink window

1. In LumaLink, select your mod folder.
1. Click **Play in Nebula**.

LumaLink builds the mod, adds it to the game's mods, and starts the game. If the mod needs a mod that Nebula or the target comes with, such as LumaKit, and the game's mods do not have it yet (a Nebula that has not started since it was installed), LumaLink adds that one first and says so. The window says which saves the game plays on, for example "Dev Mode is on. The game plays on saves of its own; yours are not written."

### Starting from the command line

1. Open a terminal in your mod folder.
1. Run `lumalink run`:

   ```shell
   lumalink run .
   ```

   To pass options to the game, put them after `--`. This example ends the game after 10 minutes:

   ```shell
   lumalink run . -- --seconds 600
   ```

LumaLink keeps running until you close the game.

## Choosing the saves

By default, dev mode plays on saves of its own, in a `dev` folder under the game's saves. Your own save files are never written. A mod's own saves go there too.

To choose other saves, add `--dev-save`:

| Value | Saves |
|---|---|
| `isolated` | Saves of dev mode's own. This is the default. |
| `main` | Your own save files. |
| `preset:120stars` | A save file of a finished game, in a folder of its own: Mario's file 1 with 120 Power Stars, every one but the Grand Finale's. The game makes it the first time you use it. Use it to test a mod that needs a finished game. |

```shell
lumalink run . --dev-save preset:120stars
```

In the LumaLink window, choose the saves under **Dev Mode saves** on your mod folder's card, before you click **Play in Nebula**: **Saves of its own**, **Your saves** or **A file with every star**. The window shows the choice when the installed Nebula has Dev Mode.

## The dev toolkit

The dev toolkit is a mod of tools for testing a mod in the game. When the game target has one, LumaLink loads it with your mod in every dev mode session. It is pinned at the top of the game's mod list and can't be turned off there. It is never added to your own mod list, so the game doesn't load it outside dev mode.

LumaLink says which file it loads:

```text
Dev toolkit: TARGET-FOLDER/dev-toolkit/lumakit-dev-toolkit.luma
```

TARGET-FOLDER is the folder of the game target's mod SDK. `lumalink target list` shows it.

When the game target has no dev toolkit, LumaLink says so and plays without it:

```text
This target has no dev toolkit, so Dev Mode runs without it.
```

When the mod you play is the dev toolkit itself, a folder whose `luma.json` has the same `id` as the target's toolkit, LumaLink plays your folder and doesn't load the target's copy over it, so the changes you save are the ones you see:

```text
Playing your dev toolkit in place of the target's (TARGET-FOLDER/dev-toolkit/lumakit-dev-toolkit.luma).
```

To play without it, add `--no-toolkit`, or in the LumaLink window turn off **Load the dev toolkit**:

```shell
lumalink run . --no-toolkit
```

## Changing your mod while you play

1. With the game running in dev mode, edit a file of your mod.
1. Save the file.

LumaLink puts the changed mod into the game's mods, then asks the game to reload what changed. When the game starts, LumaLink names what your Nebula reloads, for example:

```text
Playing moon.jump in Dev Mode. Each time you save a change, LumaLink puts it in the game, and the game reloads its code, textures, messages; other changes show the next time the game starts. Close the game to stop.
```

When your Nebula reloads only code, the line is "Playing MOD-ID in dev mode. Each time you save a change to its code in source/, LumaLink builds it and the game reloads it. Close the game to stop."

A change of a kind your Nebula doesn't reload is not put into the running game. LumaLink says so, and the change shows the next time the game starts.

What the game does depends on the file:

| What you changed | What the game reloads |
|---|---|
| A file in `source/` | LumaLink builds the mod first. The game takes out the mod and loads the new code. |
| `luma.json` | The game checks it again. Its name, summary and options change at once. A change to `permissions`, `needs`, `code` or `layers` needs a restart, and LumaLink says so. |
| A file in a `textures` folder under `layers/`, or a `.png`, `.dds`, `.tga`, `.jpg`, `.bti` or `.ktx2` file there | The textures, swapped in place. |
| A file in a `shaders` folder under `layers/`, or a `.hlsl` file there | The shaders, built again. When a shader doesn't build, the game keeps the old one and says why. |
| A file in a `MessageData` folder under `layers/`, or a `.bmg` file there | The messages. |
| Any other file under `layers/` (stage tables, models, sounds) | The mod's files. A change to a stage shows the next time the stage loads. |

A file outside `luma.json`, `source/` and `layers/`, such as a readme, is not part of the mod, so it asks for nothing.

LumaLink shows each step:

| Message | Meaning |
| ------- | ------- |
| "The code changed. Building it." | LumaLink saw a change in `source/` and is building the mod. |
| "Built. The game is reloading it (N)." | The build passed. The game takes out the mod and loads the new build. N counts the reloads. |
| "Reloaded in the game." | The new code is running. |
| "Put in the game. It is reloading the KIND (N changed files; request N)." | The game is reloading textures, shaders, tables and files, messages, or `luma.json`. |
| "Reloaded in the game: KIND, N in N ms." | The game reloaded them, and says how many and how long it took. |
| "This Nebula does not reload KIND while it runs: the change shows the next time the game starts." | Your Nebula doesn't reload that kind of file. Restart the game to see the change. |
| "This change to luma.json shows the next time the game starts." | The change needs a restart. |
| "The game did not reload it: REASON" | The game refused the change. After a failed code reload, the mod stays off until a build that passes. |
| "The game was closed." | Dev mode ended. When the game starts itself again, for example after it prepares a mod's files, LumaLink follows the new start and goes on, so this line means the game really closed. |

When the build fails, LumaLink shows the errors and the game keeps the code it has. Fix the errors and save again. When the mod doesn't pass its check, LumaLink shows the check's findings, and asks for the change again with your next save.

When you save while a reload is still running, LumaLink waits for the game's answer, then asks for the next one. Changes saved at the same moment are put into the game once, then reloaded one kind at a time.

## Keeping values across a reload

A reload ends the old code and starts the new code from nothing. Each service your mod uses starts fresh, and every value in your mod's code is reset. To carry a value into the new code, keep it when the mod stops and read it back when the mod starts.

1. In your mod's `on stop`, call `keep` with the value. The value must be JSON data: `bool`, a number, `text`, a vector, a list, map, or optional of JSON data, or a struct of your mod whose fields are JSON data.
1. In your mod's `on start`, before its first `wait`, call `kept` with the value's type. `kept` returns `none` when nothing was kept, for example on the first start, or when the kept value no longer matches the type because you changed the struct.

This mod keeps a coin count and a best time across reloads:

```lumascript
struct Saved { coins: int, best: u32 }

var coins = 0
var best_time: u32 = 0

on start {
    if let saved = kept<Saved>() {
        coins = saved.coins
        best_time = saved.best
    }
}

on stop {
    keep(Saved { coins: coins, best: best_time })
}
```

A kept value can be at most 1 MiB once encoded. `keep` returns `false` for a larger value and writes a line to the mod log. Kept values last until the game closes.

In C, use LumaCore's `keep(mod, bytes, size)` in `stop` and `kept(mod, &size)` in `start`. For more information, see the comments in `luma.h`.

## How a reload works

The game checks for a reload request every 30 frames, at the start of a frame. When it finds one:

1. The game takes out the mods that use your mod, then your mod. Each mod's `on stop` runs, the game frees the memory the mod still holds, and the mod's library closes. The game keeps running while it waits.
1. The game loads your mod from its installed folder, then the mods that use it, in their start order. Each load is checked as at a start.
1. The game answers with the result, which LumaLink shows.

If the mods are not taken out within 600 frames, the reload ends and is not done.

The new code runs only when it is the code that was checked. The game checks each new library in Dev Mode as it checks an import, and refuses one that fails or that changed after its check. Outside Dev Mode, the game runs only the code the player allowed.

Reloads run one at a time. While one runs, up to 32 wait for their turn; the next is answered at once with "32 reloads wait already".

On Windows, the game runs each mod's code from a copy, so LumaLink can replace the installed files while the game runs.

## Troubleshooting

* "This version of the game does not give the mod's ID, so changes are not reloaded." Your Nebula is older than LumaLink. Update Nebula.
* "This Nebula has no Dev Mode: only changes to the code are reloaded, on your own saves, without the dev toolkit. Update Nebula for the rest." Your Nebula is from before dev mode had its own saves. Update Nebula.
* "Dev Mode is off: the game did not take the session, and its log says why. Changes to the code are still reloaded, on your own saves." The game started without dev mode's saves and toolkit. The game's log has a line that starts with `dev mode: off:` and gives the reason, for example a session file written more than two minutes before the game started.
* The game did not reload the mod. The reason names the check that failed, for example a service or permission the new build needs that the mod did not have at its start. Restart the game to load the mod with its new needs.
* A mod that uses yours stays off after a reload. It starts only when your mod starts. Fix the build of your mod, then save again.

## Testing a reload

A test can reload a running mod with the step `{ "reload": "MOD-ID" }`. The next step waits until the reload ends, up to 600 frames. Replace MOD-ID with your mod's `id` from `luma.json`. For more information, see [Test files](../reference/test-files.md).

## Further reading

* [lumalink run](../reference/lumalink-commands/run.md)
* [Testing a mod](testing-a-mod.md)
* [How Nebula loads mods](../concepts/how-nebula-loads-mods.md)
