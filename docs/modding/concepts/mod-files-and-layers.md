---
title: About mod files and layers
shortTitle: Mod files and layers
intro: Learn how a Nebula mod directory is structured, how layers organize conditional content, and how mods replace, patch, and add game assets.
contentType: concepts
---

## Mod directory structure

Every Nebula mod starts as a standard directory. When you package a mod, LumaLink bundles that directory into a `.luma` archive (a ZIP file with the same layout). Every path in a mod has a defined role, and LumaLink rejects unrecognized files and directories.

```text
moon-jump/
  luma.json           Manifest: name, ID, version, options, permissions, and layers
  layers/base/        Content: replacement files, table patches, new assets, and textures
  source/main.lum     Source code in LumaScript or C
  code/               Compiled native libraries, one directory per platform
  media/              Icon and screenshots shown on the Mods page
  tests/              Automated mod tests
```

| Path | Contents | Read by Nebula at runtime |
| --- | --- | --- |
| `luma.json` | Mod manifest. See [luma.json](../reference/luma-json.md). | Yes |
| `layers/LAYER/` | Mod content organized into layers. | Yes |
| `code/PLATFORM/` | Compiled native libraries written by `lumalink build`. | Yes |
| `media/` | Icon and screenshots referenced in `luma.json`. | Yes, on the **Mods** page |
| `saves/REGION/` | Save files offered to the player. | Yes, offered to the player |
| `certs/` | TLS certificates trusted for custom internet hosts. | Yes, via a network permission |
| `kit/MODULE/` | Data definitions for library mods such as LumaKit. | Read by the library mod |
| `source/` | LumaScript and C source files. | No (verified by `lumalink verify`) |
| `tests/` | Automated test suites. | No (executed by `lumalink test`) |

For the complete format specification, see [The .luma file format](../reference/luma-file-format.md).

## About layers

A layer is a content directory under `layers/`. Most mods use a single `base` layer. If your mod includes multiple layers, list them in `luma.json` in the order Nebula should apply them, and attach optional `when` conditions to control when each layer activates:

* `option`: Activates when a mod option matches a specified value (for example, switching between "Shiny" and "Matte" texture layers based on a "Look" option).
* `region`: Activates for specific game disc regions.
* `language`: Activates for specific game languages.
* `platform`: Activates on specific operating systems or hardware platforms.
* `code`: Activates dynamically when selected by your mod's startup code.

```json
"layers": [
  { "name": "base" },
  { "name": "matte", "when": { "option": { "look": "matte" } } }
]
```

## Inside a layer

Each layer supports four content subdirectories:

```text
layers/base/
  files/GAME-PATH            Whole replacement or added file at a game disc path
  patches/GAME-PATH.json     Row-level patches for tables and other structured files
  assets/MOD-PATH            Mod-private assets addressed by MOD-ID:PATH
  textures/TEXTURE.png       Game texture replacements matched by name
```

### Replacing a whole file

Files under `files/` replace an existing game file at the same disc path or add a new file there. Disc paths follow the game's layout (such as `ObjectData/Kuribo.arc`), and files inside an archive are addressed directly through the archive path (such as `ObjectData/Kuribo.arc/Kuribo.bdl`).

You can provide either native game binary formats or standard source formats that Nebula converts automatically: glTF models, PNG and DDS textures, WAV and Ogg Vorbis audio, TrueType fonts, and WebM or MP4 video. Place converted source files at the target game path using the source format's extension—for example, `files/ObjectData/Mario.arc/Mario.glb`.

### Patching tabular files

Never replace tabular files whole. Tables, stage placements, scenario metadata, and message files are patched by row key so multiple mods can modify different rows in the same file without conflicting. For step-by-step instructions, see [Patching game tables](../how-tos/patching-game-tables.md).

### Adding new assets

Files under `assets/` are private to your mod. Nebula exposes them using the namespaced identifier `MOD-ID:PATH`, preventing collisions with base game files or other mods.

### Replacing textures

Images under `textures/` replace game textures by name, just like a texture pack. A mod can consist exclusively of textures:

```text
shiny-coins/
  luma.json
  layers/base/textures/Coin/Env2.png
```

Place each replacement image inside a folder named after the model, using the texture's name as the filename (case-insensitive). To discover model and texture names, run `lumalink list models Coin`—it prints `ObjectData/Coin.arc/coin.bdl` with `textures: Env2`, corresponding to `Coin/Env2.png`. When Nebula is installed with an imported game, `lumalink check` flags any texture path that does not match a game texture (`L302`).

## Conflict resolution between mods

When two enabled mods replace the same file or modify the same table cell, the mod higher in the **Mods** list takes priority. The **Mods** page identifies both conflicting mods and the affected file. For more information, see [How Nebula loads mods](how-nebula-loads-mods.md).

## Further reading

* [The .luma file format](../reference/luma-file-format.md)
* [luma.json](../reference/luma-json.md)
* [Table keys](../reference/table-keys.md)
