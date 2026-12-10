---
title: The LumaLink window
shortTitle: The LumaLink window
intro: Every screen and button of the LumaLink window, and the command each one runs.
contentType: reference
---

## About the LumaLink window

The LumaLink window does the same work as the `lumalink` commands, without typing them. LumaLink Setup installs both. The window's words are in your system's language when it is one of the game's 14, and you can choose another in **Settings**. LumaLink keeps the language you choose for the next start.

Each button runs the same code as a command, so a mod the window passes is one `lumalink check` passes, and the other way round. The window shows each finding with its validator code; select the code to read what it means, or the file name to show the file in its folder.

## Home

Home shows the mods you work with as tiles, with the time and date in the bar at the bottom. Drop files or folders on the window to add them, or select **Add mods**. Select a tile to open it, or **Remove from the list** to take it off the list. Removing a tile never deletes its files. The tiles are kept for the next start; a file or folder that is gone by then is left out.

**Add mods** offers:

| Choice | What it adds |
|---|---|
| **Open mod files** | `.luma` and `.lumas` files, Wii mods (`.zip`, `.7z`, `.rar` or patches), and models (`.glb`, `.gltf`). |
| **Open a folder** | A mod folder you are making, a modpack folder, or a Wii mod that is a folder. |
| **Make a new mod** | A new mod folder from a template. For more information, see [Making a new mod](#making-a-new-mod). |

LumaLink tells the kind of each item from its files, and gives it a color and its own buttons.

## A mod you are making

A folder with a `luma.json`. Its screen and its tile on Home show the mod's `name` from `luma.json`.

| Button | What it does | Command |
|---|---|---|
| **Play in Nebula** | Packs the mod, adds it to the installed Nebula, and starts the game with it. Each change you save is put into the running game. | [`lumalink run`](run.md) |
| **Check** | Checks the mod with the game's rules and lists every problem. | [`lumalink check`](check.md) |
| **Build code** | Builds the mod's LumaScript and C for every platform. Shown when the mod has code. | [`lumalink build`](build.md) |
| **Make a .luma** | Packs the mod into a `.luma` file to share. | [`lumalink pack`](pack.md) |
| **Add to Nebula** | Packs the mod and adds it to the installed Nebula's mods, without starting the game. | [`lumalink install`](install.md) |
| **Compare a .luma with its folder** | Asks for a `.luma` and says whether it is exactly what this folder packs to. | [`lumalink verify`](verify.md) |
| **Explore the game** | Opens [Exploring your game](#exploring-your-game) for this mod, so you can make a table patch in it from there. | [`lumalink list`](list.md) |

When the installed Nebula has Dev Mode, two more choices set how **Play in Nebula** runs:

* **Dev Mode saves**: **Saves of its own**, a fresh save for the session (the default); **Your saves**; or **A file with every star**. Your own saves are written only with **Your saves**.
* **Load the dev toolkit**: starts the dev toolkit with your mod, when the target has one.

For more information, see [Reloading a mod while playing](../../how-tos/reloading-a-mod-while-playing.md).

**Play in Nebula** and **Add to Nebula** need the Nebula the game target is for. When it isn't installed, the mod's screen says why, and **Check**, **Build code** and **Make a .luma** still work. To play with a portable Nebula, one that was not installed with Setup, run [`lumalink run`](run.md) or [`lumalink test`](test.md) with `--bin` and its folder.

## A .luma file

| Button | What it does | Command |
|---|---|---|
| **Play in Nebula** | Adds the mod to the installed Nebula and starts the game with it. | [`lumalink run`](run.md) |
| **Check** | Checks the file with the game's rules. | [`lumalink check`](check.md) |
| **Add to Nebula** | Adds the mod to the installed Nebula's mods. | [`lumalink install`](install.md) |
| **See what's inside** | Lists the files in the `.luma`, with their sizes. | [`lumalink list`](list.md) |
| **Unpack to a folder** | Writes the files out to a folder you choose. | [`lumalink extract`](extract.md) |
| **Compare a .luma with its folder** | Asks for the mod's folder and says whether the file is exactly what it packs to. | [`lumalink verify`](verify.md) |

## A modpack

A modpack folder has a `pack.json` and its mods' `.luma` files under `mods/`. A modpack file ends in `.lumas`.

| Button | For | What it does | Command |
|---|---|---|---|
| **Make .lumas** | A folder | Packs the modpack into a `.lumas` file. | [`lumalink pack-modpack`](pack-modpack.md) |
| **Add to Nebula** | Both | Checks the modpack the way Nebula does and adds it to the installed Nebula's mods, as one entry of your list. A folder is packed first. | [`lumalink install`](install.md) |
| **Check** | Both | Checks the modpack and each of its mods. | [`lumalink check`](check.md) |
| **See what's inside** | A file | Lists the mods in the `.lumas`. | [`lumalink list`](list.md) |
| **Unpack to a folder** | A file | Writes the files out to a folder you choose. | [`lumalink extract`](extract.md) |
| **Compare a .luma with its folder** | Both | Says whether the `.lumas` is exactly what the folder packs to. | [`lumalink verify`](verify.md) |

## A Wii mod

A Riivolution pack, a folder laid out like the disc, loose files, a texture pack or a Gecko code list.

| Button | What it does | Command |
|---|---|---|
| **Make a .luma** | Asks where to save the file, then converts the mod and packs it in one step. | [`lumalink convert`](convert.md), then [`lumalink pack`](pack.md) |
| **Make an editable folder** | Converts the mod to a mod folder you choose, to change it before you pack it. | [`lumalink convert`](convert.md) |

Some files of a Wii mod can't work in Nebula, such as code patches. The window lists them and why. To make the `.luma` without them, turn on **Leave out the files the game cannot use**. For more information, see [Converting existing mods](../../how-tos/converting-existing-mods.md).

## A model

A `.glb` or `.gltf` file.

| Button | What it does | Command |
|---|---|---|
| **Make a character mod** | Makes a new mod folder beside the model, in which the model plays in place of Mario or Luigi. | [`lumalink new`](new.md), then [`lumalink add character`](add.md) |
| **Add to a mod I have** | Adds the model as a character to a mod folder you choose. | [`lumalink add character`](add.md) |

Choose who the model replaces in **Stands in for**: **Mario** or **Luigi**. Both buttons need the game files, because the model is fitted to the character's own. For more information, see [Adding models](../../how-tos/adding-models.md).

## Making a new mod

**Make a new mod**, in **Add mods** or in **Settings**, asks for a name, a template and a place for the folder. Select **Make** to write it. The new mod is added to Home and opens on its own screen.

| Template | What you get |
|---|---|
| **Blank mod** | A mod with nothing in it yet: `luma.json`, an empty layer and a test that starts the game with it. |
| **Texture pack** | Textures that replace the game's by name, as a texture pack does. It starts with a gold coin. |
| **Music pack** | Music that replaces the game's tracks. It starts with a quiet loop over the Comet Observatory's music. |
| **Gameplay script** | LumaScript that changes how the game plays. It starts by counting Mario's jumps in the mod log. |
| **New character** | A new character, placed in Good Egg Galaxy, who greets Mario when he talks to it. |
| **New galaxy** | A new galaxy: a planet to walk around, its own music, and a star on the far side. |
| **HUD panel** | A panel in a corner of the screen with live facts: the stage, coins and star bits. An option hides it. |
| **Library** | Functions other mods use. A small mod in its test uses it. For more information, see [Sharing code between mods](../../tutorials/sharing-code.md). |
| **Modpack** | Several mods in one `.lumas`, with their order and defaults. It starts with one member to pack. |

The same templates are in `lumalink new --template`. For more information, see [lumalink new](new.md).

## Exploring your game

**Explore the game**, in **Settings** or on a mod's screen, shows what is in your game, by the names a mod uses for it. It reads the game files the window uses: the installed Nebula's, the `game.pak` you chose, or the ones you imported. **Functions** reads the mod SDK and the LumaKit that come with the game instead.

| Tab | What it lists |
|---|---|
| **Galaxies** | Each galaxy by its name in the game, with its stage folder and its stars. |
| **Tables** | Each table, with its rows, its columns and the column a patch finds its rows by. |
| **Models** | Each model, with its textures as small pictures (point at one for its name and size), its parts and its animations. |
| **Messages** | Each line of the game's words, by its id, in your language when the game has it. |
| **Sounds** | The music tracks, by the name a stream sound's `replace` takes, and the sound effects. On Windows, select **Play** to hear a track; a track with layers plays its first. |
| **Files** | Every file of the game, with its size (such as 277.5 MB, with its bytes). |
| **Functions** | What a mod can call: each LumaCore service (`svc.ui`, `svc.inspect`...) with its functions as a script writes them, and each LumaKit module (`lumakit.actor`...) with its declarations. Each says what it does, the version that added it and any permission it needs. A service function's notes for C mods (what it returns in C, and its `*out` and `user` arguments) are under **In C**, after what a script reads. |

Type in **Search** to narrow the list; it finds a name or a word of what it is. On **Functions**, a search for a function shows its service or module with that function alone. Select an item to see it in full, then select **Copy the name** to use it in your mod. What a button did is said under the item's name.

In a narrow window, the tabs become one list to open beside **Search**, and the list and the selected item take turns: select an item to see it in full, and select **Back** or press Esc to return to the list. In a short window, the list shows each item by its name alone, without the count; select an item to read the rest.

Opened from a mod's screen, a table has **Make a patch of it in** *your mod*. It writes an empty patch, keyed as the table needs, to `layers/base/patches/`. A patch that is there already is never written over. For more information, see [`lumalink add patch`](add.md).

## Settings

| Row | What it does | Command |
|---|---|---|
| **Game target** | The Nebula release your mods are made for. Select it to choose the next target, when there is more than one. | [`lumalink target use`](target.md) |
| **Choose game.pak** | Uses a `game.pak` you choose, the game files Nebula's Setup prepared, for the checks that read the game. | |
| **Import your disc** | Prepares the game files from your own disc image, as Nebula's Setup does. | [`lumalink import`](import.md) |
| **Remove the imported game files** | Deletes the game files LumaLink prepared for the target. | [`lumalink import --remove`](import.md) |
| **Add a target SDK** | Adds a target from a Nebula Mod SDK `.zip` or folder. | [`lumalink target add`](target.md) |
| **Take the installed Nebula's target** | Copies the target of the Nebula that is installed. | [`lumalink target sync`](target.md) |
| **Language** | The window's language. | `--language` |
| **Check for updates when LumaLink starts** | Turns the start-up check on or off. | |
| **Check for updates now** | Looks for a newer LumaLink. | [`lumalink update`](update.md) |
| **Make a new mod** | The same as in **Add mods**. | [`lumalink new`](new.md) |
| **Explore the game** | Opens [Exploring your game](#exploring-your-game). | [`lumalink list`](list.md) |
| **Add LumaScript to Visual Studio Code** | Installs the LumaScript extension in Visual Studio Code. | |

While **Import your disc** runs, its progress shows on every screen, with **Cancel**. Cancel stops it and leaves the files you had as they were. The window stays open until the import ends or you cancel it, and the target, game and import rows wait for it, as they wait for a mod's running job.

Without game files, mods are checked without the rules that read the game, and the window says so until you import your disc or choose a `game.pak`.

When a newer LumaLink is available, the window says so, with **What's new**, **Not now** and **Skip this version**. When LumaLink was installed with Setup, **Update** downloads the new version and installs it when the running jobs finish. Otherwise, **Download** opens the release's page.

## Keys

| Key | What it does |
|---|---|
| Esc | Goes back: from a mod's screen or **Settings** to Home, and from **Explore the game** to where you opened it. In a narrow window, from a selected item in **Explore the game** to its list first. With the list of kinds open, Esc closes that list only. |

## Further reading

* [LumaLink commands](index.md)
* [Installing LumaLink](../../get-started/installing-lumalink.md)
* [Testing a mod](../../how-tos/testing-a-mod.md)
