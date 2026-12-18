---
title: The LumaLink window
shortTitle: The LumaLink window
intro: Reference for every screen, button, and setting in the LumaLink desktop app and its equivalent CLI command.
contentType: reference
---

## About the LumaLink window

The LumaLink desktop app performs the same operations as the `lumalink` CLI without requiring you to type commands. LumaLink Setup installs both the GUI and CLI together. The interface automatically matches your system language if it is one of the game's 14 supported languages, and you can switch languages in **Settings**. Your language choice persists across sessions.

Every button invokes the same underlying implementation as its CLI counterpart, so validation results in the window always match `lumalink check`. Findings display their validator code; select a code to view its explanation, or select a filename to reveal that file in your file manager.

## Home

Home displays your tracked mods and files as tiles, with the current date and time in the bottom bar. Drag and drop files or folders onto the window to add them, or select **Add mods**. Select a tile to open its detail screen, or choose **Remove from the list** to remove it from Home without deleting any files on disk. Your tile list persists across launches, and missing files or folders are automatically removed when LumaLink restarts.

**Add mods** provides three options:

| Choice | What it adds |
|---|---|
| **Open mod files** | `.luma` and `.lumas` archives, Wii mods (`.zip`, `.7z`, `.rar`, or patches), and 3D models (`.glb`, `.gltf`). |
| **Open a folder** | A mod folder in development, a modpack folder, or an extracted Wii mod folder. |
| **Make a new mod** | Creates a new mod folder from a starter template. See [Making a new mod](#making-a-new-mod). |

LumaLink detects the type of each added item automatically and displays the matching color accent and action buttons.

## A mod you are making

Represents a mod folder containing a `luma.json` manifest. Both its Home tile and detail screen display the `name` field from `luma.json`.

| Button | What it does | Command |
|---|---|---|
| **Play in Nebula** | Packs the mod, installs it into Nebula, and launches the game in Dev Mode so saved edits reload live. | [`lumalink run`](run.md) |
| **Check** | Runs the Nebula validator and lists every finding. | [`lumalink check`](check.md) |
| **Build code** | Compiles the mod's LumaScript and C code for all supported platforms. Shown only when the mod contains code. | [`lumalink build`](build.md) |
| **Make a .luma** | Packages the mod into a distributable `.luma` archive. | [`lumalink pack`](pack.md) |
| **Add to Nebula** | Packs and installs the mod into Nebula's mods directory without launching the game. | [`lumalink install`](install.md) |
| **Compare a .luma with its folder** | Prompts for a `.luma` file and verifies whether it matches the exact packed output of this folder. | [`lumalink verify`](verify.md) |
| **Explore the game** | Opens [Exploring your game](#exploring-your-game) scoped to this mod so you can generate table patches directly. | [`lumalink list`](list.md) |

When the installed Nebula release supports Dev Mode, two additional controls configure **Play in Nebula**:

* **Dev Mode saves**: chooses between isolated session saves (default, a clean save per session), **Your saves** (writes to your personal save data), or **A file with every star** (120-star preset). Your personal saves are modified only when **Your saves** is selected.
* **Load the dev toolkit**: loads the target's dev toolkit alongside your mod when available.

For more information, see [Reloading a mod while playing](../../how-tos/reloading-a-mod-while-playing.md).

**Play in Nebula** and **Add to Nebula** require an installed Nebula build matching the active game target. If it is not installed, the mod screen explains the mismatch while **Check**, **Build code**, and **Make a .luma** remain available. To launch a portable Nebula build that was not installed via Setup, run [`lumalink run`](run.md) or [`lumalink test`](test.md) with `--bin`.

## A .luma file

| Button | What it does | Command |
|---|---|---|
| **Play in Nebula** | Installs the mod into Nebula and launches the game with it. | [`lumalink run`](run.md) |
| **Check** | Validates the `.luma` archive against Nebula's rules. | [`lumalink check`](check.md) |
| **Add to Nebula** | Installs the mod into Nebula's mods directory. | [`lumalink install`](install.md) |
| **See what's inside** | Lists every file inside the `.luma` archive along with its size. | [`lumalink list`](list.md) |
| **Unpack to a folder** | Extracts all files to a destination directory you choose. | [`lumalink extract`](extract.md) |
| **Compare a .luma with its folder** | Prompts for the source mod folder and verifies whether the archive matches its packed output. | [`lumalink verify`](verify.md) |

## A modpack

A modpack folder contains `pack.json` and its member `.luma` files under `mods/`. A packaged modpack uses the `.lumas` extension.

| Button | For | What it does | Command |
|---|---|---|---|
| **Make .lumas** | A folder | Packages the modpack folder into a `.lumas` archive. | [`lumalink pack-modpack`](pack-modpack.md) |
| **Add to Nebula** | Both | Validates the modpack with Nebula's rules and installs it as a single entry in your mod list (folders are packed first). | [`lumalink install`](install.md) |
| **Check** | Both | Validates the modpack and every member mod inside it. | [`lumalink check`](check.md) |
| **See what's inside** | A file | Lists the member mods inside the `.lumas` archive. | [`lumalink list`](list.md) |
| **Unpack to a folder** | A file | Extracts the archive contents to a directory you choose. | [`lumalink extract`](extract.md) |
| **Compare a .luma with its folder** | Both | Verifies whether the `.lumas` archive matches the packed output of the source folder. | [`lumalink verify`](verify.md) |

## A Wii mod

Supports Riivolution packs, disc-layout folders, loose files, texture packs, and Gecko code lists.

| Button | What it does | Command |
|---|---|---|
| **Make a .luma** | Prompts for an output location, then converts and packs the mod into a `.luma` file in one step. | [`lumalink convert`](convert.md), then [`lumalink pack`](pack.md) |
| **Make an editable folder** | Converts the Wii mod into a Nebula mod folder so you can edit it before packing. | [`lumalink convert`](convert.md) |

Some Wii mod files—such as compiled PowerPC code patches—cannot run in Nebula. The window lists each incompatible file and the reason it cannot be used. To pack a `.luma` archive without those files, enable **Leave out the files the game cannot use**. For more information, see [Converting existing mods](../../how-tos/converting-existing-mods.md).

## A model

Supports `.glb` and `.gltf` 3D model files.

| Button | What it does | Command |
|---|---|---|
| **Make a character mod** | Creates a new mod folder beside the model that replaces Mario or Luigi with your model. | [`lumalink new`](new.md), then [`lumalink add character`](add.md) |
| **Add to a mod I have** | Adds the model as a character replacement inside an existing mod folder. | [`lumalink add character`](add.md) |

Select which character the model replaces under **Stands in for** (**Mario** or **Luigi**). Both actions require imported game files so LumaLink can retarget the model to the character's skeleton. For more information, see [Adding models](../../how-tos/adding-models.md).

## Making a new mod

**Make a new mod** (available from **Add mods** or **Settings**) prompts for a mod name, starter template, and destination folder. Select **Make** to generate the project; LumaLink adds the new mod to Home and opens its detail screen.

| Template | What you get |
|---|---|
| **Blank mod** | A minimal mod with `luma.json`, an empty base layer, and a smoke test that launches the game with the mod loaded. |
| **Texture pack** | A texture replacement starter pack that replaces textures by name, starting with a gold coin texture. |
| **Music pack** | A music replacement starter pack that overrides the Comet Observatory theme with a quiet loop. |
| **Gameplay script** | A LumaScript starter project that counts Mario's jumps and logs them to the mod log. |
| **New character** | A custom NPC placed in Good Egg Galaxy that greets Mario when spoken to. |
| **New galaxy** | A custom galaxy with a walkable planet, custom music, and a Power Star on the far side. |
| **HUD panel** | A corner HUD overlay showing live stage, coin, and Star Bit counts, with a toggle option to hide it. |
| **Library** | A reusable library mod exposing functions for other mods, paired with a consumer test mod. See [Sharing code between mods](../../tutorials/sharing-code.md). |
| **Modpack** | A multi-mod `.lumas` starter with load order and default settings, pre-populated with one member mod. |

These match the templates available in `lumalink new --template`. See [lumalink new](new.md).

## Exploring your game

**Explore the game** (available from **Settings** or a mod's detail screen) lets you inspect game assets using the exact names and paths that mods reference. It reads from the active game archive (installed Nebula, selected `game.pak`, or imported disc files). The **Functions** tab instead reads from the active target's Mod SDK and bundled LumaKit.

| Tab | What it lists |
|---|---|
| **Galaxies** | Every galaxy by internal game name, including its stage folder and stars. |
| **Tables** | Every BCSV table, including its rows, columns, and primary key column used by patches. |
| **Models** | Every 3D model, including texture thumbnails (hover to see name and dimensions), meshes, and animations. |
| **Messages** | Every localized message entry by ID, displayed in your selected language when available. |
| **Sounds** | Streamed music tracks (using the names accepted by `replace`) and sound effects. On Windows, select **Play** to preview a track (multi-layer tracks play their first layer). |
| **Files** | Every file in the game archive with formatted and exact byte sizes (for example, 277.5 MB). |
| **Functions** | Callable mod APIs: every LumaCore service (`svc.ui`, `svc.inspect`, and others) with LumaScript call syntax, plus every LumaKit module (`lumakit.actor`, and others) with declarations, descriptions, version history, and required permissions. C-specific notes (return values, `*out` pointers, and `user` context parameters) appear under **In C**. |

Use **Search** to filter items by name or description. In **Functions**, searching for a function filters each service or module down to matching entries. Select any item to inspect full details, then select **Copy the name** to copy its identifier to the clipboard. Confirmation messages appear beneath the item name.

In a narrow window, tabs collapse into a single dropdown next to **Search**, and the list and detail views alternate—select an item to inspect it, then select **Back** or press `Esc` to return to the list. In a short window, the list displays item names without counts; select an item to view full details.

When opened from a mod screen, each table includes **Make a patch of it in** *your mod*, which generates an empty patch pre-keyed for that table under `layers/base/patches/`. Existing patch files are never overwritten. See [`lumalink add patch`](add.md).

## Settings

| Row | What it does | Command |
|---|---|---|
| **Game target** | Displays the active target Nebula release. Select to cycle to the next target when multiple targets are installed. | [`lumalink target use`](target.md) |
| **Choose game.pak** | Selects a custom `game.pak` archive prepared by Nebula Setup for game-dependent checks. | |
| **Import your disc** | Imports game files directly from your disc image, matching Nebula Setup. | [`lumalink import`](import.md) |
| **Remove the imported game files** | Deletes the game files imported by LumaLink for the active target. | [`lumalink import --remove`](import.md) |
| **Add a target SDK** | Registers a new target from a Nebula Mod SDK `.zip` archive or extracted folder. | [`lumalink target add`](target.md) |
| **Take the installed Nebula's target** | Synchronizes a target from your installed copy of Nebula. | [`lumalink target sync`](target.md) |
| **Language** | Changes the interface and validator language. | `--language` |
| **Check for updates when LumaLink starts** | Toggles automatic startup update checks on or off. | |
| **Check for updates now** | Checks immediately for a newer LumaLink release. | [`lumalink update`](update.md) |
| **Make a new mod** | Opens the new-mod wizard (identical to **Add mods**). | [`lumalink new`](new.md) |
| **Explore the game** | Opens [Exploring your game](#exploring-your-game). | [`lumalink list`](list.md) |
| **Add LumaScript to Visual Studio Code** | Installs the LumaScript extension in Visual Studio Code. | |

While **Import your disc** is running, progress appears across every screen alongside a **Cancel** button. Canceling aborts the import and leaves any previously imported files untouched. The window stays open until the import finishes or is canceled, and the target, game, and import controls wait for active imports or mod jobs to finish.

Without imported game files, LumaLink runs all checks that do not require game data and displays a banner until you import a disc or select a `game.pak`.

When a newer version of LumaLink is available, the window displays a notification with **What's new**, **Not now**, and **Skip this version**. If LumaLink was installed via Setup, **Update** downloads and installs the update once running jobs complete; otherwise, **Download** opens the release page.

## Keys

| Key | What it does |
|---|---|
| `Esc` | Navigates back: returns from a mod screen or **Settings** to Home, and from **Explore the game** to the previous screen. In a narrow window, returns from an item detail view in **Explore the game** to the list first; if the category dropdown is open, closes only the dropdown. |

## Further reading

* [LumaLink commands](index.md)
* [Installing LumaLink](../../get-started/installing-lumalink.md)
* [Testing a mod](../../how-tos/testing-a-mod.md)
