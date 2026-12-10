---
title: Converting existing mods
shortTitle: Convert existing mods
intro: Turn a mod made for the Wii, such as a Riivolution pack, a texture pack, or a Gecko code list, into a .luma that Nebula uses.
contentType: how-tos
---

## About converting mods

Most Super Mario Galaxy mods were published for the Wii and for Dolphin. LumaLink reads them and writes a mod in Nebula's form. Each file is cooked the way the game cooks it, so a file the game can't use is found when you convert, not when you play.

LumaLink converts these kinds of mods:

| Kind | What LumaLink reads |
| ---- | ------------------- |
| Riivolution pack | The `<wiidisc>` XML file and the files it names, with its options. |
| Disc-layout folder | A folder laid out like the game disc, for example `files/StageData/...`. |
| Loose files | Game files without a folder structure. LumaLink places each one against your game. |
| Texture pack | Dolphin texture packs (`tex1_...` file names), loose or with a `manifest.json`, and packs that use Nebula's texture names. |
| Gecko code list | `.gct` files and Dolphin game settings files (`GameSettings/<game id>.ini`). Plain memory writes become table changes. |

A mod can be a folder, an archive (`.zip`, `.7z`, or `.rar`), or a single file.

### Texture packs

* Textures with Dolphin names (`tex1_...`) are renamed to the game's names when LumaLink finds them in your game. The rest keep their Dolphin names, and Nebula renames them on each player's game.
* Custom mipmap levels (`_mip1`, `_mip2`, ...) and arbitrary mipmaps (`_arb`, before any `_mip`) are kept.
* A resource pack's `manifest.json` gives the mod its name, version, authors, summary and website, and its `logo.png` becomes the icon.
* A Dolphin resource pack that comes inside the mod as a `.zip` is unpacked and read with the rest. When it has a texture that the loose files have too, the resource pack's is used, as when Dolphin installs the pack.
* The game reads PNG and DDS textures. A texture in another format, such as WebP, is left out and named, so you can save it as PNG and convert again.
* Material maps beside a texture, such as `_nrm`, `_spec`, `_rough`, `_metal` and `_emis`, and material description files are left out and named. Nebula draws a texture's colors only.

### Options and regions

* Each option in a Riivolution pack becomes a choice the player makes on the game's **Mods** page. Each choice is a layer of the mod.
* An option that only picks the game's region is resolved for you: what all regions share is always used, and what differs is used only for that region.
* Patches written for the European or Japanese release are mapped to the matching places in the game.

### Tables and messages

With Nebula installed, a game table or message file that the mod replaces whole is written as only what it changes. Another mod can then change other rows or lines of the same file, and both apply.

* A table (`.bcsv`) becomes a patch in `layers/LAYER/patches/`, with the rows it changes, adds and removes. A table the same as the game's is left out.
* A language's message archive (`LANGUAGE/MessageData/Message.arc`) becomes merges. The game's lines it changes go in `layers/LAYER/merge/LANGUAGE/MessageData/Message.arc/message.bmg.json`, with only the talk settings that differ. Its new lines go in `layers/LAYER/merge/MessageData/messages.json`, so every language has them: a language the mod has no words for shows the English ones.
* Before it writes a merge, LumaLink adds it to your game's messages as the game does. It names a merge the game refuses, and counts any line that doesn't come back as the mod has it.
* A message archive with no `messageid.tbl` has no ids for its lines, so the game could find none of them. It is a loss: convert names it with its first words, and you write its lines in a merge.
* Talk flows that differ from the game's aren't converted, and the conversion says so. Write them in the merge's `flows`. For more information, see [Lines and talk flows](../reference/luma-file-format.md#lines-and-talk-flows).

### Music

Music in the game's stream folder (`AudioRes/Stream/`) as a BRSTM, BCSTM, BFSTM, WAV, FLAC or Ogg Vorbis file becomes a stream sound in `layers/LAYER/assets/`: the file, and a `NAME.sound.json` beside it.

* When your game has a track of the same name, the stream replaces it. For example, `AudioRes/Stream/SMG_astrodome02_strm.brstm` replaces the Observatory's music.
* Otherwise it is a track of the mod's own, which the mod's code plays with `audio.music("NAME", FADE)`.
* The file's loop points are kept to the sample, and the conversion says them. A file without loop points loops whole.
* A file the game can't play, for example one with more than 6 channels or a loop past its end, is a loss and is named.

For more information, see [Adding sounds and music](adding-sounds-and-music.md).

### Gecko codes and Dolphin settings

LumaLink reads each plain memory write in a code list as a change to the game, the same way it reads a Riivolution memory patch. In a Dolphin game settings file, it reads the codes in `[Gecko]`, `[ActionReplay]` and `[OnFrame]` that are turned on.

`source/convert-report.md` names every code and setting, and says what happened to it:

* Popular codes, such as moon jump, infinite health, 60 FPS, widescreen or bloom, are recognized by their names. When Nebula has a setting that does the same, LumaLink names it. For example, a 60 FPS code points to **Frame rate limit**, and a widescreen code to **Aspect ratio**. Otherwise, the code gets an entry under its name in `source/code-patches.lum`, where you write the behavior in LumaScript. Its memory writes are listed under that entry, each with the game function it changes and a hook to start from. A function a mod can't hook, such as one with no name of its own in the game, gets a note in place of the hook.
* A code that is turned off in the settings file is named and not converted. If a `.gct` file has it too, it is converted, because Dolphin runs a code list whatever its settings say. The report says so.
* Action Replay codes can't be read. Write what they do in LumaScript.
* Codes with conditions, jumps, or inserted machine code can't be read as changes. They are counted under the code's name.
* A `.gct` file doesn't name its codes. When a Dolphin settings file beside it has the same codes, LumaLink uses those names. The report counts the file's writes under each name, for example `60 FPS (2), Max Star Bits (1)`.
* Dolphin's own settings, such as those in `[Core]` and `[Video_Settings]`, are not converted. When the player can make the same choice in Nebula, such as **Internal resolution**, the report names that setting.
* Compiled code, such as Kamek `.bin` files, can't be converted.

Each change in `source/code-patches.lum` names the code it comes from and the game function it changes. To see the game's own instructions at that place too, convert with `--base` and your disc image or extracted game folder.

For more information on writing LumaScript, see [Creating a mod](creating-a-mod.md).

## Prerequisites

* LumaLink. For more information, see [Installing LumaLink](../get-started/installing-lumalink.md).
* Nebula, installed with Nebula Setup. LumaLink places files and names textures against your game. Without it, files whose place depends on the game can't be placed.

## Converting a mod in the LumaLink window

1. Open LumaLink.
1. Click **Add mods**, then select the mod: its folder, archive, or file. You can also drag the mod onto the LumaLink window.

   LumaLink shows the mod as "A mod made for the Wii."
1. Select the mod to open its screen.
1. Click **Make a .luma**, then choose where to save the file.

When the conversion works, LumaLink shows "Your .luma is ready." To add the mod to Nebula, open the `.luma` file, or drag it onto the game's window.

### When some files can't be used

When the game can't use some of the mod's files, LumaLink lists each file and the reason, and makes no `.luma`. To make the `.luma` without those files:

1. On the mod's screen, turn on **Leave out the files the game cannot use**.
1. Click **Make a .luma** again.

### Editing the converted mod

To change the mod before you share it, convert it to a folder instead of a `.luma`:

1. On the mod's screen, click **Make an editable folder**.
1. Choose where to put the folder.

LumaLink writes the folder and checks it. The folder opens in LumaLink as "A mod you are making." Edit its files, then click **Play in Nebula** to try it, or make a `.luma` to share it. For more information, see [Packing and sharing a mod](packing-and-sharing-a-mod.md).

### What the converted folder holds

| Path | What it is |
|---|---|
| `luma.json` | The mod's manifest: its name, options and layers. A mod that adds a galaxy, or brings a save, plays on a save of its own (`save_mode`). |
| `layers/` | Each layer's files, as the game reads them. |
| `source/converted_patches.lum` | The rules of the game the mod changed: the galaxies it adds, progression rows, comet schedules and time limits, object swaps, and Mario's and Luigi's constants. The mod's code sets them again at its start with the [game service](../reference/services/game.md), each layer's rules only while that layer is on. |
| `source/main.lum` | Code patches that are the game's numbers, set while the mod is on. |
| `source/code-patches.lum` | Code changes LumaLink can't bring over, each with the game function it changes and a hook to start from. |
| `source/convert-report.md` | What the conversion did: the layers and when each is on, what didn't come across and why, the files left out, and the code it wrote. The game never reads it. |

The `source/` files are LumaScript, so you can read and change them like any mod's code. `lumalink pack` and **Make a .luma** build the code before they pack it. A layer whose rules depend on a language, a platform or the Korean disc can't be tested by the code, so LumaLink leaves those rules out and names the layer.

## Converting a mod from the command line

1. Open a terminal.
1. Run `lumalink convert` with the mod and a new folder name:

   ```shell
   lumalink convert MyRiivolutionMod.zip my-mod
   ```

   LumaLink writes the folder `my-mod` and checks it. The folder must not exist yet. The conversion's notes come first. The last line, `Check of my-mod: Errors: 0. Notes: 0. Rules not checked: 0.`, counts what the check of the new folder found, not those notes.
1. Pack the folder into a `.luma`:

   ```shell
   lumalink pack my-mod
   ```

To set the mod's name or authors, use `--name` and `--author`. To leave out files the game can't use, add `--accept-losses`. LumaLink names each file it leaves out.

For every option, see [lumalink convert](../reference/lumalink-commands/convert.md).

## Troubleshooting

* "left out: FILE: REASON" The game can't use this file. The reason names the problem, for example a format the game doesn't read. Fix the file in the editable folder, or leave it out.
* Textures keep their Dolphin names. LumaLink found no installed game, or the game has none of those textures. Install Nebula with Nebula Setup, then convert again.
* A Gecko code is left out. Nebula does what the code does with a setting, or the code needs to be written again in LumaScript. Follow the advice LumaLink shows for it.
* "The game's instructions here are not known" in `source/code-patches.lum`. LumaLink reads them from your disc, which the imported game doesn't keep. Convert again with `--base` and your disc image or extracted game folder.
* "the game has no such file and the patch does not create it" The patch was written for another game or another release, for example a Super Mario Galaxy 2 path. That part can't come across.
* "the game's own bytes of it are needed" The patch writes part of a file, and the imported game keeps that file as Nebula changed it. Convert again with `--base` and your disc image or extracted game folder.
* "cannot be read as this game" The path you gave with `--base` isn't there, or isn't a Super Mario Galaxy disc image or extracted game folder. Nothing is converted.

## Further reading

* [Packing and sharing a mod](packing-and-sharing-a-mod.md)
* [Mod files and layers](../concepts/mod-files-and-layers.md)
* [lumalink convert](../reference/lumalink-commands/convert.md)
