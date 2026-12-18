---
title: Reloading a mod while playing
shortTitle: Reload while playing
intro: Run your mod in dev mode to rebuild and hot-reload changes into a running Nebula session using isolated dev saves.
contentType: how-tos
---

## About dev mode

When you launch a mod directory through LumaLink, Nebula starts in dev mode for that mod. Dev mode streamlines iterative development:

* **Automatic approval:** Your mod's code and declared permissions are allowed for the session without displaying the player prompt. Nothing is persisted, so normal launches outside dev mode still prompt as usual.
* **Crash persistence:** A crash does not disable your mod on the next launch, even when the crash report blames it. Other mods still follow standard crash recovery rules. See [When a mod fails](../concepts/when-a-mod-fails.md#the-next-start-after-a-crash).
* **Live hot-reloading:** Every time you save a change, LumaLink updates the running game and triggers a reload. Code always hot-reloads; additional asset types depend on your Nebula version, and LumaLink prints the supported list on launch.
* **Isolated saves:** Nebula uses a separate dev save directory by default so testing never modifies your personal saves.
* **Dev toolkit:** Nebula automatically loads the target's dev toolkit mod alongside your mod for in-game inspection and testing.

Dev mode is supported on Windows, Linux, and macOS. Android and iOS builds do not include dev mode.

> [!NOTE]
> Older Nebula builds predating isolated dev saves still support dev mode with reduced features: only code hot-reloads, Nebula uses your main saves, and the dev toolkit does not load. LumaLink warns you on launch when connected to an older build. Update Nebula to enable the full workflow.

## Prerequisites

* Nebula installed via Nebula Setup, or a portable Nebula copy with your game imported. For a portable installation, pass its directory with `--bin` (for example, `lumalink run moon-jump --bin D:\Games\Nebula-portable`); Nebula keeps that copy's mods and saves inside its `data` directory.
* LumaLink installed. See [Installing LumaLink](../get-started/installing-lumalink.md).
* A mod directory. See [Creating a mod](creating-a-mod.md).

## Starting Nebula in dev mode

You can start a dev session from either the LumaLink desktop app or the command line.

### From the LumaLink window

1. Select your mod directory in LumaLink.
1. Click **Play in Nebula**.

LumaLink builds the mod, installs it into Nebula's mods directory, and launches the game. If your mod depends on a bundled library such as LumaKit that Nebula has not yet unpacked (for example, on a fresh installation), LumaLink installs that library first and notes it in the log. The window also confirms which save set is active (for example, `"Dev Mode is on. The game plays on saves of its own; yours are not written."`).

### From the command line

1. Open a terminal inside your mod directory.
1. Launch Nebula with `lumalink run`:

   ```shell
   lumalink run .
   ```

   Pass arguments directly to the Nebula executable after `--`. For example, to close the game automatically after 10 minutes:

   ```shell
   lumalink run . -- --seconds 600
   ```

LumaLink stays attached and watches for file edits until you close the game.

## Choosing dev saves

By default, dev mode stores both game saves and mod save data inside a `dev` subdirectory under Nebula's saves folder, leaving your personal saves untouched.

Use `--dev-save` to select a different save profile:

| Value | Behavior |
| --- | --- |
| `isolated` | Uses isolated dev mode saves (default). |
| `main` | Uses your main personal save files. |
| `preset:120stars` | Uses a dedicated completed-game save (Mario file 1 with all 120 Power Stars except Grand Finale), generated automatically on first use. |

```shell
lumalink run . --dev-save preset:120stars
```

In the LumaLink desktop app, select a profile under **Dev Mode saves** on your mod card before clicking **Play in Nebula**: **Saves of its own**, **Your saves**, or **A file with every star** (shown when your installed Nebula supports dev mode).

## Using the dev toolkit

When your game target includes a dev toolkit mod, LumaLink loads it automatically in every dev session. The toolkit is pinned to the top of the in-game mod list, cannot be disabled during dev mode, and is never added to your normal mod list.

At startup, LumaLink prints the toolkit path:

```text
Dev toolkit: TARGET-FOLDER/dev-toolkit/lumakit-dev-toolkit.luma
```

Here `TARGET-FOLDER` is the game target's mod SDK directory (run `lumalink target list` to inspect it). If the target does not include a dev toolkit, LumaLink logs:

```text
This target has no dev toolkit, so Dev Mode runs without it.
```

If you are developing the dev toolkit itself (your `luma.json` has the same `id` as the target's toolkit), LumaLink runs your working copy instead of the bundled one:

```text
Playing your dev toolkit in place of the target's (TARGET-FOLDER/dev-toolkit/lumakit-dev-toolkit.luma).
```

To disable the dev toolkit for a session, pass `--no-toolkit` or turn off **Load the dev toolkit** in the LumaLink window:

```shell
lumalink run . --no-toolkit
```

## Hot-reloading changes

1. While Nebula is running in dev mode, edit any file in your mod directory.
1. Save the file.

LumaLink copies the updated files into Nebula and requests a reload for each changed category. On launch, LumaLink reports which categories your Nebula build can hot-reload:

```text
Playing moon.jump in Dev Mode. Each time you save a change, LumaLink puts it in the game, and the game reloads its code, textures, messages; other changes show the next time the game starts. Close the game to stop.
```

On builds that only reload code, LumaLink prints `"Playing MOD-ID in dev mode. Each time you save a change to its code in source/, LumaLink builds it and the game reloads it. Close the game to stop."` Edits to unsupported categories are skipped at runtime and take effect on the next launch.

Reload behavior depends on which path you save:

| Modified path | Hot-reload behavior |
| --- | --- |
| Files in `source/` | LumaLink rebuilds the mod; Nebula unloads the old library and loads the new one. |
| `luma.json` | Nebula revalidates the manifest. Name, summary, and option changes apply immediately. Edits to `permissions`, `needs`, `code`, or `layers` require a restart. |
| `textures/` under `layers/`, or `.png`, `.dds`, `.tga`, `.jpg`, `.bti`, `.ktx2` files there | Swaps textures in place. |
| `shaders/` under `layers/`, or `.hlsl` files there | Recompiles shaders. If compilation fails, Nebula keeps the previous shader and logs the error. |
| `MessageData/` under `layers/`, or `.bmg` files there | Reloads localized messages. |
| Other files under `layers/` (stage tables, models, audio) | Updates virtual mod files; stage edits appear the next time the stage loads. |

Edits to non-mod files (such as a README) outside `luma.json`, `source/`, and `layers/` do not trigger reloads.

### Reload status messages

| Message | Meaning |
| --- | --- |
| `"The code changed. Building it."` | LumaLink detected a change in `source/` and started compiling. |
| `"Built. The game is reloading it (N)."` | Compilation succeeded; Nebula is unloading and reloading the mod (`N` is the reload count). |
| `"Reloaded in the game."` | The updated code is now running. |
| `"Put in the game. It is reloading the KIND (N changed files; request N)."` | Nebula is reloading textures, shaders, tables and files, messages, or `luma.json`. |
| `"Reloaded in the game: KIND, N in N ms."` | Nebula finished reloading `KIND`, reporting item count and duration. |
| `"This Nebula does not reload KIND while it runs: the change shows the next time the game starts."` | Your Nebula version cannot hot-reload `KIND`; restart to apply the edit. |
| `"This change to luma.json shows the next time the game starts."` | The manifest edit requires a restart. |
| `"The game did not reload it: REASON"` | Nebula rejected the reload. After a failed code reload, your mod stays unloaded until a valid build succeeds. |
| `"The game was closed."` | The dev session ended. If Nebula relaunches itself automatically (for example, after cooking mod files), LumaLink follows the new process and continues watching. |

If compilation fails, LumaLink displays the compiler errors while Nebula keeps running the previous build. If validation fails, LumaLink prints the diagnostic findings and retries on your next save. When you save multiple edits during an active reload, LumaLink waits for the current reload to finish, installs the batched files once, and reloads one category at a time.

## Preserving state across reloads

A code reload stops the old library and starts the new one from a clean slate: services reset and global variables re-initialize. To carry state across reloads:

1. In `on stop`, call `keep(value)` with JSON-compatible data (`bool`, numbers, `text`, vectors, lists, maps, optionals of JSON data, or custom structs whose fields are JSON data).
1. In `on start`, before the first `wait`, call `kept<T>()` with the matching type. `kept` returns `none` on the first launch or if you changed the struct schema so the stored payload no longer matches.

This example preserves a coin counter and best time across reloads:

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

Kept payloads are limited to 1 MiB encoded; larger values make `keep` return `false` and log a warning. Kept data persists until Nebula exits.

In C, call `LumaCore`'s `keep(mod, bytes, size)` inside `stop` and `kept(mod, &size)` inside `start` (see comments in `luma.h`).

## How reloading works internally

Nebula polls for reload requests at frame start every 30 frames. When a request arrives:

1. Nebula unloads dependent mods first, followed by your mod, invoking each mod's `on stop`, reclaiming remaining mod memory, and closing its library while the game keeps running.
1. Nebula loads your updated mod from its installed directory, then reloads dependent mods in startup order, running full startup validation on each.
1. Nebula reports the reload outcome back to LumaLink.

If unloading does not finish within 600 frames, Nebula aborts the reload. Up to 32 reload requests can queue while one is active; exceeding the queue returns `"32 reloads wait already"` immediately.

> [!NOTE]
> Even in dev mode, Nebula validates every newly built library before running it and rejects any binary that fails validation or changes after validation. On Windows, Nebula loads code libraries from temporary copies so LumaLink can overwrite installed files while the game runs.

## Troubleshooting

* **"This version of the game does not give the mod's ID, so changes are not reloaded."** — Your Nebula build is older than LumaLink. Update Nebula.
* **"This Nebula has no Dev Mode: only changes to the code are reloaded, on your own saves, without the dev toolkit. Update Nebula for the rest."** — Your Nebula build predates full dev mode. Update Nebula.
* **"Dev Mode is off: the game did not take the session, and its log says why. Changes to the code are still reloaded, on your own saves."** — Nebula rejected the dev session handoff (for example, a session file older than two minutes). Check the game log for a line starting with `dev mode: off:`.
* **Nebula rejected a reload** — Read the reported reason. Adding a new service import or permission requires restarting Nebula.
* **A dependent mod stayed off after reload** — Dependent mods reload only when your mod succeeds. Fix your build and save again.

## Reloading in automated tests

To exercise hot-reloading in a test, add `{ "reload": "MOD-ID" }` to your test steps, replacing `MOD-ID` with your mod's `id` from `luma.json`. The subsequent step waits up to 600 frames for the reload to finish. For more information, see [Test files](../reference/test-files.md).

## Further reading

* [lumalink run](../reference/lumalink-commands/run.md)
* [Testing a mod](testing-a-mod.md)
* [How Nebula loads mods](../concepts/how-nebula-loads-mods.md)
