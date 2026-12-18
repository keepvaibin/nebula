---
title: Creating a mod
shortTitle: Create a mod
intro: Scaffold a Nebula mod directory with LumaLink, then add dependencies, translations, options, permissions, assets, and code.
contentType: how-tos
---

## Prerequisites

* LumaLink installed on your system. See [Installing LumaLink](../get-started/installing-lumalink.md).
* Nebula installed via Nebula Setup with your game disc imported. LumaLink validates your mod against the installed game data.

## Creating the mod directory

1. Open a terminal and navigate to the directory where you store your mod projects.
1. Run `lumalink new` to scaffold the mod:

   ```shell
   lumalink new MOD-FOLDER --id MOD-ID --name "MOD NAME" --summary "ONE LINE ON WHAT IT DOES" --author YOUR-NAME
   ```

   Replace the placeholders:

   * `MOD-FOLDER`: Name of the new directory to create (must not already exist).
   * `MOD-ID`: Unique identifier, 3 to 64 characters using lowercase letters (`a`–`z`), digits (`0`–`9`), hyphens (`-`), and dots (`.`), starting with a letter. Keep this ID permanent once players install your mod.
   * `MOD NAME` and `ONE LINE ON WHAT IT DOES`: Display title and summary shown on the **Mods** page.
   * `YOUR-NAME`: Author name. Pass `--author` multiple times to credit several authors.

LumaLink creates `luma.json` and an empty `layers/base/` directory.

## Starting from a template

To scaffold a working mod instead of an empty directory, pass `--template` with a template name:

```shell
lumalink new MOD-FOLDER --id MOD-ID --name "MOD NAME" --summary "ONE LINE ON WHAT IT DOES" --author YOUR-NAME --template hud-overlay
```

Every template produces a playable mod that passes `lumalink check` out of the box. You can also select these same templates from **New mod** in the LumaLink desktop window.

| Template | Starter contents |
| --- | --- |
| `blank` | Minimal scaffold with `luma.json`, an empty `base` layer, and a startup test (default). |
| `texture-pack` | Name-matched texture replacement pack starting with a gold coin texture. |
| `music-pack` | Streaming music replacement pack starting with a quiet loop for the Comet Observatory. |
| `gameplay-script` | LumaScript gameplay mod that counts Mario's jumps in the mod log. |
| `custom-actor` | Custom character placed in Good Egg Galaxy that greets Mario when spoken to. |
| `custom-galaxy` | Custom galaxy with a walkable planet, custom music, and a Power Star. |
| `hud-overlay` | Corner HUD overlay showing the current stage, coins, and Star Bits, with a toggle option. |
| `library` | Reusable library mod exporting functions imported via `use MOD-ID.tools`, plus a consumer test mod. |
| `modpack` | Multi-mod `.lumas` bundle with ordered members and defaults, starting with one sample member. |

> [!NOTE]
> The `library` template requires a single-word `MOD-ID` containing only lowercase letters and digits (such as `moontools`), because dependent mods reference the ID directly in LumaScript code.

The `modpack` template creates `MOD-FOLDER/pack` for the modpack manifest and `MOD-FOLDER/members` for its starter texture pack. To build the `.lumas` archive, see [Packing and sharing a mod](packing-and-sharing-a-mod.md).

## Adding items to your mod

Use `lumalink add ITEM VALUE MOD-FOLDER` to update `luma.json` or copy files into the right directory while validating the change automatically:

| Goal | Command |
| --- | --- |
| Add a dependency (such as LumaKit) | `lumalink add need lumakit MOD-FOLDER` |
| Add localized name and summary | `lumalink add text EuGerman MOD-FOLDER --name "NAME" --summary "SUMMARY"` |
| Add a player-configurable option | `lumalink add option speed MOD-FOLDER --kind number --default 2 --min 1 --max 5 --name Speed` |
| Declare a permission | `lumalink add permission net.internet MOD-FOLDER --host api.example.org --why "Uploads your best times."` |
| Replace or add a file at a game path | `lumalink add file title.arc MOD-FOLDER --at LayoutData/Title.arc` |
| Add a mod-private asset | `lumalink add asset ball.glb MOD-FOLDER` |
| Replace a game texture | `lumalink add texture Env2.png MOD-FOLDER --at Coin/Env2` |
| Add a script source file | `lumalink add script main.lum MOD-FOLDER` |
| Set the **Mods** page icon | `lumalink add icon icon.png MOD-FOLDER` |
| Declare an incompatible mod | `lumalink add conflict OTHER-ID MOD-FOLDER --why "Both change the Fire Flower."` |

For the complete list of subcommands and flags, see [lumalink add](../reference/lumalink-commands/add.md).

## Writing code

Place LumaScript source files under `source/`, using `source/main.lum` as the entry point. For a guided first script, see [Quickstart for Nebula mods](../get-started/quickstart.md).

## Validating and building

1. Validate your mod against Nebula's full rule set:

   ```shell
   lumalink check MOD-FOLDER
   ```

   LumaLink prints the count of errors and notes. Fix all errors before testing or packing. To inspect any diagnostic code, run `lumalink explain CODE`.

1. If your mod includes code, compile native libraries for all target platforms:

   ```shell
   lumalink build MOD-FOLDER
   ```

   LumaLink writes the compiled binaries into `code/`.

## Running your mod in Nebula

Launch Nebula directly from your mod directory:

```shell
lumalink run MOD-FOLDER
```

In the LumaLink desktop window, click **Play in Nebula** to perform the same action.

### Live reloading in dev mode

Running a mod directory launches Nebula in dev mode (supported on Windows, Linux, and macOS):

* Whenever you save changes under `source/`, LumaLink rebuilds your code and Nebula hot-reloads it while the game continues running. Depending on your Nebula version, textures, shaders, tables, messages, and `luma.json` hot-reload the same way; LumaLink lists supported hot-reload targets on launch and reports every reload result.
* Your mod's code and declared permissions are auto-approved without prompting, crashes do not disable your mod, and Nebula uses isolated dev saves so your personal save files stay untouched.
* To preserve state across code reloads, call `keep(value)` in `on stop` and `kept<T>()` in `on start` (in C, use `LumaCore`'s `keep` in `stop` and `kept` in `start`).

Close the game window to end the dev session. For full details, see [Reloading a mod while playing](reloading-a-mod-while-playing.md) and [lumalink run](../reference/lumalink-commands/run.md).

## Next steps

* [Testing a mod](testing-a-mod.md)
* [Packing and sharing a mod](packing-and-sharing-a-mod.md)
