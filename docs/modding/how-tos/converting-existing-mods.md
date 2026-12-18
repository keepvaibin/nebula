---
title: Converting existing mods
shortTitle: Convert existing mods
intro: Convert Wii and Dolphin Super Mario Galaxy mods—including Riivolution packs, texture packs, and Gecko code lists—into Nebula .luma mods.
contentType: how-tos
---

## About mod conversion

Most existing Super Mario Galaxy mods were packaged for Wii hardware or Dolphin. LumaLink imports these formats, validates and cooks every asset using Nebula's exact pipeline, and outputs a native Nebula mod—catching unusable files during conversion rather than in-game.

LumaLink supports five input formats (as folders, `.zip`/`.7z`/`.rar` archives, or standalone files):

| Source format | What LumaLink converts |
| --- | --- |
| Riivolution pack | The `<wiidisc>` XML definition, referenced replacement files, and user options. |
| Disc-layout folder | Directories mirroring the Wii disc layout (for example, `files/StageData/...`). |
| Loose files | Individual game files without folder hierarchy, placed by matching against your imported game. |
| Texture pack | Dolphin texture packs (`tex1_...` filenames), loose or with a `manifest.json`, plus packs using Nebula texture names. |
| Gecko code list | `.gct` binaries and Dolphin `GameSettings/<game id>.ini` files (plain memory writes become table or script patches). |

## How each asset type converts

### Texture packs

* Dolphin-named textures (`tex1_...`) are mapped to Nebula's model/texture names when matched against your imported game. Unmatched textures keep their Dolphin names so Nebula can resolve them dynamically on each player's game.
* Custom mipmap levels (`_mip1`, `_mip2`, ...) and arbitrary mipmaps (`_arb`, placed before `_mip`) are preserved.
* Resource pack metadata from `manifest.json` populates the mod's name, version, authors, summary, and website; `logo.png` becomes the mod icon.
* Nested Dolphin resource pack `.zip` archives are unpacked automatically; when a resource pack and loose files both provide a texture, the resource pack takes priority (matching Dolphin's behavior).
* Nebula loads PNG and DDS textures. Unsupported formats (such as WebP) are skipped and reported so you can re-save them as PNG and re-run conversion.
* Auxiliary material maps (`_nrm`, `_spec`, `_rough`, `_metal`, `_emis`) and Dolphin material descriptors are skipped and reported; Nebula renders albedo/color textures only.

### Options and regions

* Every Riivolution option becomes a player-configurable option on Nebula's **Mods** page, backed by conditional mod layers.
* Region-only options are collapsed automatically: shared files apply to all regions while region-specific files activate only for their matching region.
* Patches targeting European or Japanese releases are remapped to the corresponding game locations.

### Tables and messages

When Nebula is installed, LumaLink diffs whole replacement tables and message archives against your imported game so multiple mods can edit different rows in the same file:

* **Tables (`.bcsv`):** Converted to row-level patches under `layers/LAYER/patches/` containing only added, changed, and removed rows. Identical tables are omitted.
* **Messages (`LANGUAGE/MessageData/Message.arc`):** Modified built-in lines are written to `layers/LAYER/merge/LANGUAGE/MessageData/Message.arc/message.bmg.json` (preserving only altered talk settings), while newly added lines go into `layers/LAYER/merge/MessageData/messages.json` so every language receives them with English fallback.
* Before saving each merge, LumaLink test-applies it against your game's messages and flags any rejected merges or lines that fail round-trip verification.
* Message archives missing `messageid.tbl` lack row identifiers and cannot be resolved automatically; LumaLink reports them as losses with their opening words so you can migrate them into a merge file manually.
* Modified talk flows are not auto-converted; LumaLink flags them so you can add them under `flows` in the merge file. See [Lines and talk flows](../reference/luma-file-format.md#lines-and-talk-flows).

### Music

Audio files under `AudioRes/Stream/` (BRSTM, BCSTM, BFSTM, WAV, FLAC, or Ogg Vorbis) convert into streaming assets under `layers/LAYER/assets/` paired with a `NAME.sound.json` descriptor:

* Files matching an existing game track name replace that track (for example, `AudioRes/Stream/SMG_astrodome02_strm.brstm` replaces the Comet Observatory theme).
* Unmatched tracks become custom mod streams played from code via `audio.music("NAME", FADE)`.
* Sample-accurate loop points are preserved and printed during conversion; files without loop metadata loop end-to-end.
* Unplayable audio files (such as tracks with more than 6 channels or out-of-range loop points) are reported as losses.

For more information, see [Adding sounds and music](adding-sounds-and-music.md).

### Gecko codes and Dolphin settings

LumaLink converts plain memory writes in `.gct` files and enabled entries under `[Gecko]`, `[ActionReplay]`, and `[OnFrame]` in Dolphin `.ini` files, documenting every entry in `source/convert-report.md`:

* **Well-known codes:** Common codes (such as moon jump, infinite health, 60 FPS, widescreen, or bloom) are matched by name. If Nebula provides a built-in setting—such as **Frame rate limit** for 60 FPS or **Aspect ratio** for widescreen—LumaLink points you to that setting. Otherwise, LumaLink generates a stub in `source/code-patches.lum` listing each memory write, target game function, and starter hook (unhookable unnamed functions receive a comment instead of a hook).
* **Disabled INI codes:** Skipped and listed in the report unless also present in a `.gct` file (because Dolphin executes `.gct` codes regardless of INI checkboxes).
* **Unsupported code types:** Action Replay codes, conditional/branching Gecko codes, injected assembly, and compiled Kamek `.bin` files cannot be auto-converted; they are documented in `source/convert-report.md` so you can reimplement them in LumaScript.
* **Unnamed `.gct` entries:** When a matching Dolphin `.ini` sits beside the `.gct`, LumaLink borrows its code names and summarizes write counts (for example, `60 FPS (2), Max Star Bits (1)`).
* **Dolphin settings (`[Core]`, `[Video_Settings]`):** Not converted; where Nebula offers an equivalent option (such as **Internal resolution**), the report names it.

> [!TIP]
> To include disassembled base game instructions alongside generated stubs in `source/code-patches.lum`, pass `--base` pointing to your disc image or extracted game folder.

For guidance on completing stubs in LumaScript, see [Creating a mod](creating-a-mod.md).

## Prerequisites

* LumaLink installed. See [Installing LumaLink](../get-started/installing-lumalink.md).
* Nebula installed via Nebula Setup with your game imported. Without an installed game, LumaLink cannot resolve loose file paths or Dolphin texture names.

## Converting a mod in the LumaLink window

1. Open LumaLink and click **Add mods** (or drag and drop the mod folder, archive, or file onto the window). LumaLink labels it `"A mod made for the Wii."`.
1. Select the mod to open its detail screen.
1. Click **Make a .luma** and choose an output destination.

When conversion succeeds, LumaLink displays `"Your .luma is ready."`. Open the `.luma` file or drop it onto Nebula's window to install it.

### Skipping unusable files

If some source files cannot be converted, LumaLink lists each file with its reason and stops without writing a `.luma`. To proceed without those files:

1. Toggle on **Leave out the files the game cannot use**.
1. Click **Make a .luma** again.

### Converting to an editable project folder

To inspect or modify a converted mod before packing:

1. On the mod's detail screen, click **Make an editable folder**.
1. Choose a destination path.

LumaLink creates and validates the directory, then opens it as `"A mod you are making."`. You can edit files, test via **Play in Nebula**, or pack a `.luma` when ready. See [Packing and sharing a mod](packing-and-sharing-a-mod.md).

### Structure of a converted folder

| Path | Contents |
| --- | --- |
| `luma.json` | Generated manifest with name, options, and layers. Mods that add galaxies or bundle saves automatically configure isolated `save_mode`. |
| `layers/` | Converted files, patches, merges, assets, and textures per layer. |
| `source/converted_patches.lum` | Converted gameplay rule overrides (added galaxies, progression rows, comet schedules/time limits, object swaps, and Mario/Luigi constants) applied at startup via the [game service](../reference/services/game.md) whenever their layer is active. |
| `source/main.lum` | Converted numeric memory patches applied while the mod is active. |
| `source/code-patches.lum` | Non-trivial code patches requiring manual LumaScript implementation, annotated with target functions and starter hooks. |
| `source/convert-report.md` | Full conversion summary covering layer conditions, skipped files, unconvertible items, and generated scripts (ignored by Nebula). |

All generated files under `source/` are standard LumaScript and build automatically during `lumalink pack` or **Make a .luma**.

> [!NOTE]
> Rules attached to layers conditioned on a language, platform, or the experimental Korean (`RMGK01`) disc cannot be evaluated automatically in generated startup scripts; LumaLink omits those rules and names the affected layer in the report.

## Converting from the command line

1. Open a terminal and run `lumalink convert` with your input path and a new output directory:

   ```shell
   lumalink convert MyRiivolutionMod.zip my-mod
   ```

   The output directory must not already exist. LumaLink prints conversion notes first, followed by validation results for the generated directory (`Check of my-mod: Errors: 0. Notes: 0. Rules not checked: 0.`).

1. Pack the converted directory into a `.luma` archive:

   ```shell
   lumalink pack my-mod
   ```

Use `--name` and `--author` to set metadata, or pass `--accept-losses` to skip unconvertible files (each skipped file is still logged). For all flags, see [lumalink convert](../reference/lumalink-commands/convert.md).

## Troubleshooting

* **`"left out: FILE: REASON"`** — Nebula cannot load this asset (for example, an unsupported image format). Fix the file in an editable folder or accept the omission.
* **Textures retain Dolphin `tex1_...` names** — LumaLink could not find an installed Nebula game or the textures did not match it. Install Nebula with Nebula Setup and reconvert.
* **A Gecko code was skipped** — Either Nebula already provides an equivalent built-in setting, or the code requires manual LumaScript porting. Follow the notes in `source/convert-report.md`.
* **`"The game's instructions here are not known"` in `source/code-patches.lum`** — Re-run conversion with `--base` pointing to your disc image or extracted game folder.
* **`"the game has no such file and the patch does not create it"`** — The patch targets a different game or release (such as Super Mario Galaxy 2) and cannot be migrated.
* **`"the game's own bytes of it are needed"`** — The binary patch modifies a file whose original disc bytes are no longer preserved in the imported game. Re-run conversion with `--base` and your disc image or extracted folder.
* **`"cannot be read as this game"`** — The path supplied to `--base` does not exist or is not a valid Super Mario Galaxy disc image or extracted folder.

## Further reading

* [Packing and sharing a mod](packing-and-sharing-a-mod.md)
* [Mod files and layers](../concepts/mod-files-and-layers.md)
* [lumalink convert](../reference/lumalink-commands/convert.md)
