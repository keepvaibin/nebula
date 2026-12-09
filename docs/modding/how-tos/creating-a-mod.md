---
title: Creating a mod
shortTitle: Create a mod
intro: Create a mod folder with LumaLink, then add what the mod needs, its text in other languages, its options, its permissions and its files.
contentType: how-tos
---

## Prerequisites

* LumaLink. For more information, see [Installing LumaLink](../get-started/installing-lumalink.md).
* Nebula, installed with Nebula Setup, with your game imported. LumaLink checks your mod against the installed game.

## Creating the mod folder

1. In a terminal, go to the folder where you keep your mods.
1. Create the mod.

   ```shell
   lumalink new MOD-FOLDER --id MOD-ID --name "MOD NAME" --summary "ONE LINE ON WHAT IT DOES" --author YOUR-NAME
   ```

   Replace these values:

   * MOD-FOLDER: the folder to create. It must not exist yet.
   * MOD-ID: the mod's ID, 3 to 64 characters of `a`-`z`, `0`-`9`, `-` and `.`, starting with a letter. The ID never changes once players have your mod.
   * MOD NAME and ONE LINE ON WHAT IT DOES: what players see on the **Mods** page.
   * YOUR-NAME: your name. To list several authors, repeat `--author`.

LumaLink writes `luma.json` and an empty `base` layer.

## Starting from a template

To start from a working mod of a common kind instead of an empty one, add `--template` with the template's name:

```shell
lumalink new MOD-FOLDER --id MOD-ID --name "MOD NAME" --summary "ONE LINE ON WHAT IT DOES" --author YOUR-NAME --template hud-overlay
```

Every template makes a mod that passes `lumalink check` and plays as it is. Change it from there.

| Template | What it makes |
|---|---|
| `blank` | A mod with nothing in it yet: `luma.json`, an empty layer and a test that starts the game with it. This is the default. |
| `texture-pack` | Textures that replace the game's by name, as a texture pack does. It starts with a gold coin. |
| `music-pack` | Music that replaces the game's tracks. It starts with a quiet loop over the Comet Observatory's music. |
| `gameplay-script` | LumaScript that changes how the game plays. It starts by counting Mario's jumps in the mod log. |
| `custom-actor` | A new character, placed in Good Egg Galaxy, who greets Mario when he talks to it. |
| `custom-galaxy` | A new galaxy: a planet to walk around, its own music, and a star on the far side. |
| `hud-overlay` | A panel in a corner of the screen with live facts: the stage, coins and star bits. An option hides it. |
| `library` | A library: functions other mods use with `use MOD-ID.tools`. A small mod in its test uses it. |
| `modpack` | A modpack: several mods in one `.lumas` file, with their order and defaults. It starts with one member to pack. |

The `library` template needs an ID that is one word of lowercase letters and digits, such as `moontools`, because other mods write the ID in their code.

The `modpack` template makes a modpack folder in `MOD-FOLDER/pack` and its first member, a texture pack, in `MOD-FOLDER/members`. To pack it, see [Packing and sharing a mod](packing-and-sharing-a-mod.md).

In the LumaLink window, **New mod** offers the same templates.

## Adding to the mod

Each `lumalink add` command changes `luma.json` or copies a file into the right place, and checks the result. The form is always `lumalink add ITEM VALUE MOD-FOLDER`.

| To add | Run |
|---|---|
| A mod your mod needs, such as LumaKit | `lumalink add need lumakit MOD-FOLDER` |
| The name and summary in another language | `lumalink add text EuGerman MOD-FOLDER --name "NAME" --summary "SUMMARY"` |
| An option the player sets | `lumalink add option speed MOD-FOLDER --kind number --default 2 --min 1 --max 5 --name Speed` |
| A permission | `lumalink add permission net.internet MOD-FOLDER --host api.example.org --why "Uploads your best times."` |
| A file at a game path | `lumalink add file title.arc MOD-FOLDER --at LayoutData/Title.arc` |
| A new asset of the mod's own | `lumalink add asset ball.glb MOD-FOLDER` |
| A replacement for a game texture | `lumalink add texture CoinBody.png MOD-FOLDER --at Coin/CoinBody` |
| A source file for code | `lumalink add script main.lum MOD-FOLDER` |
| An icon for the **Mods** page | `lumalink add icon icon.png MOD-FOLDER` |
| A mod yours cannot run beside | `lumalink add conflict OTHER-ID MOD-FOLDER --why "Both change the Fire Flower."` |

For every item and option, see [lumalink add](../reference/lumalink-commands/add.md).

## Writing code

Put LumaScript files in `source/`. The mod's entry is `source/main.lum`. For a first example, see [Quickstart for Nebula mods](../get-started/quickstart.md).

## Checking and building

1. Check the mod with the same rules Nebula uses.

   ```shell
   lumalink check MOD-FOLDER
   ```

   The check ends with the number of errors and notes. Fix every error. For what a code means, run `lumalink explain CODE`.

1. If the mod has code, build it for every platform.

   ```shell
   lumalink build MOD-FOLDER
   ```

   LumaLink writes the libraries to `code/`.

## Trying it in the game

To start Nebula with your mod from its folder, run:

```shell
lumalink run MOD-FOLDER
```

In the LumaLink window, **Play in Nebula** does the same.

### Changing the mod while you play

A mod folder plays in dev mode. Each time you save a change to the code, LumaLink builds it and the game reloads it while you play. Depending on your Nebula, the game reloads textures, shaders, tables, messages and `luma.json` the same way; LumaLink names what it reloads when the game starts. LumaLink shows whether each reload worked. To stop, close the game.

In dev mode, your mod's code and the permissions it declares are allowed without asking, a crash doesn't turn its code off, and the game plays on saves of its own, so your save files are never written. Dev mode is available on Windows, Linux, and macOS.

To keep values across a reload, call `keep(value)` in your mod's `on stop` and `kept<T>()` in its `on start` (in C, LumaCore's `keep` in `stop` and `kept` in `start`).

For more information, see [Reloading a mod while playing](reloading-a-mod-while-playing.md) and [lumalink run](../reference/lumalink-commands/run.md).

## Next steps

* [Testing a mod](testing-a-mod.md)
* [Packing and sharing a mod](packing-and-sharing-a-mod.md)
