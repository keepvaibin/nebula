---
title: The .luma file format
shortTitle: .luma file format
intro: Complete specification for the .luma mod archive, including ZIP container constraints, folder layout, layers, patches, binaries, and bundled saves.
contentType: reference
---

## About .luma files

A `.luma` file packages a complete cross-platform Nebula mod into a single archive. It stores source assets and declarative patches (cooked locally on the player's device) alongside compiled code libraries per target platform when the mod includes code. It contains no machine-specific paths, precompiled shaders, or cooked game data.

The format is strictly validated: every key, directory, and file must match this specification. Unrecognized entries fail validation rather than being silently ignored.

Format evolution is strictly additive within a major version: minor versions (`1.1`, `1.2`, and so on) add new keys and directories without changing existing semantics. Each mod declares its required format version in `luma.json`, and older Nebula builds reject newer formats with an explicit version error. Breaking changes would introduce format `2`.

## The container

A `.luma` package is a ZIP archive with the `.luma` file extension.

| Constraint | Requirement |
|---|---|
| Compression | Stored (uncompressed) or deflate only. |
| Zip64 | Supported. |
| Encryption and multi-disk archives | Rejected. |
| Entry types | Regular files and directories only (no symlinks or device nodes). Duplicate paths, overlapping entry data, and mismatched sizes or CRCs are rejected. |
| Size limits | Maximum 200,000 entries, 4 GiB uncompressed per file, and 64 GiB uncompressed total. Nebula verifies actual decompressed byte counts against headers. |
| Case sensitivity | Entries that collide case-insensitively are rejected to ensure compatibility with Windows, macOS, and Android filesystems. |

### Entry names

* Paths must be valid UTF-8, relative, and use `/` as the separator.
* Path segments cannot be empty, `.`, `..`, or end with `.` or a space.
* Reserved Windows device names (`CON`, `NUL`, `COM1`, etc.), characters `< > : " | ? *`, and control characters are forbidden.
* Unicode filenames must be precomposed (no combining marks or conjoining jamo) to prevent collisions on macOS filesystems.
* Maximum path length is 240 bytes.
* Layer names and the first path component under `files/` or `assets/` cannot start with `@`.

Archives created with `\` path separators throughout (such as .NET `ZipFile` or PowerShell `Compress-Archive`) are normalized to `/` with an informational note (`L108`). Archives mixing `\` and `/` are rejected.

## Folders

| Path | Loaded at runtime | Contents |
|---|---|---|
| `luma.json` | Yes | Mod manifest. See [luma.json](luma-json.md). |
| `layers/LAYER/` | Yes | Content layers: replacement files, row patches, merges, custom assets, and texture overrides. See [Layers](#layers). |
| `code/PLATFORM/` | Yes | Compiled binaries for each supported platform (entry library and optional extra native libraries). See [Code](#code). |
| `media/` | Yes (on the **MODS** page) | Icon, banner, gallery images, and description files referenced in `luma.json`. |
| `saves/REGION/` | Yes (with player confirmation) | Optional save files bundled by region. See [Saves a mod brings](#saves-a-mod-brings). |
| `certs/` | Yes (via `roots`) | PEM-encoded TLS root certificates referenced by a network permission's `roots` field. |
| `kit/MODULE/` | No (validated against schema) | Data consumed by library mods such as LumaKit, validated against a fixed JSON Schema subset supplied by the library module. |
| `code/ID.kit/MODULE/VERSION.json` | No | In library mods: JSON Schema definitions validating consumer data under `kit/MODULE/`, keyed by integer version (`1`–`1000000`). |
| `source/` | No (read by `lumalink verify`) | LumaScript and C source code plus build metadata. |
| `tests/` | No (read by `lumalink test`) | Automated test suites (`tests/**/test.json`). |

Any other top-level file or directory is rejected. Empty directories are allowed and ignored.

## Layers

Layers organize mod content under `layers/`. The manifest's `layers` array defines their order and activation conditions.

```text
layers/LAYER/
  files/GAME-PATH              A whole file placed at a game path, new or replacing the game's.
  patches/GAME-PATH.json       Rows changed, added or removed, in a file that has rows.
  merge/GAME-PATH              Rows, lines or particles added to a file that many mods add to at once.
  assets/MOD-PATH              The mod's own new assets: models, textures, sounds, effects.
  textures/TEXTURE.png         The game's textures replaced by name, as a texture pack does (.png or .dds).
```

### Game paths

Game paths mirror the disc hierarchy, such as `ObjectData/Kuribo.arc` or `StageData/EggStarGalaxy/EggStarGalaxyMap.arc`. Files inside archives use nested paths such as `ObjectData/Kuribo.arc/Kuribo.bdl`.

Paths match existing game files case-insensitively while preserving original casing. Unmatched paths create new files only for asset types the engine looks up by name (such as archives, audio streams, or movies).

### Whole files and patches

Structured tabular files—`.bcsv` tables, stage placements, scenario tables, and message files—must be modified with patches rather than replaced wholesale. Placing a tabular file under `files/` triggers an error directing you to use a keyed patch instead (`lumalink convert` generates these patches automatically when converting Wii mods).

Binary asset files (models, textures, audio streams, layouts, and movies) replace the original file when placed in `files/`. If multiple enabled mods replace the same path, the mod higher in the load order wins (`L305`), and the **MODS** page displays the conflict.

Files under `files/` may use original game formats (`.arc`, `.bdl`, `.bti`, `.ast`) or standard source formats at the target path (for example, `files/ObjectData/Mario.arc/Mario.glb`). Accepted source extensions are `.gltf`, `.glb`, `.png`, `.ktx2`, `.dds`, `.wav`, `.ogg`, `.mid`, `.json`, `.ttf`, `.otf`, `.webm`, and `.mp4`.

From Nebula 2.0.3, a video at a game movie's path, such as `files/MovieData/PrologueA.nmov`, replaces the picture of that cutscene and keeps the sound and subtitles from the player's disc. `.nmov` files play on every system. `.webm` and `.mp4` files at these paths only play on Windows, so convert them with `nebula-import movie` for a mod that you share.

### Mod paths

Files under `assets/` are namespaced as `MOD-ID:PATH`, guaranteeing they never collide with base-game files or other mods.

### Texture replacements

`textures/` overrides game textures by name, matching Nebula's texture pack system. Name files using either `MODEL/TEXTURE.png` (or `.dds`, which preserves custom mipmaps) or Dolphin `tex1_...` hashes (resolved once against your game data at install time). `MODEL` is the model filename without `.bdl`/`.bmd` and `TEXTURE` is the texture name (case-insensitive; run `lumalink list models` to inspect available names). Standalone `.bti` textures use only their filename. Names not present in the player's disc are skipped; running `lumalink check` against an imported game flags them with `L302`.

Nebula loads `textures/` entries through its standard texture pack pipeline, logging any invalid image with the mod ID and path.

A PNG takes less video memory when Nebula can compress it without a visible difference: to BC7, or to 16-bit color on a GPU without BC7. The first time an image is used it is shown as it is and compressed in the background. The result is kept in the `cache/texture_packs` folder of Nebula's data folder and used the next time the image loads. A PNG stays uncompressed when it belongs to the HUD, a menu, an icon or a font, when its width or height is not a multiple of 4, or when compression would change it too much. A changed file is compressed again. The folder holds at most 4 GB. Non-texture files inside `textures/` trigger error `L306`. Keep textures for custom mod models embedded in the model or under `assets/`, not in `textures/`.

A texture-only mod requires only `luma.json` and `layers/base/textures/`:

```text
shiny-coins/
  luma.json
  layers/base/textures/Coin/Env2.png
```

### Merged files

Shared registries that multiple mods commonly extend are placed under `merge/`, allowing all active mods' additions to combine cleanly. Placing unsupported file types in `merge/` triggers error `L309`.

| Path under `merge/` | Combined content |
|---|---|
| `GAME-PATH.json` (table) | Appends `{ "rows": [ { "COLUMN": VALUE } ] }` (omitted columns default to `0` or empty), and supports `remove` and `change` (`where` + `set`). |
| `MessageData/messages.json` | Dialogue strings and talk flows for all game languages. |
| `LANGUAGE/MessageData/Message.arc/message.bmg.json` | Dialogue strings and talk flows for a single language. |
| `Particles.jpc` alongside `ParticleNames.bcsv.json` | Custom particles indexed by their position in the name list. |

If a merge targets a nonexistent table, references an unknown column, or supplies a wrong value type, Nebula skips that file and logs the reason. A `remove` or `change` that matches zero rows logs an informational note while applying the remaining operations.

#### Lines and talk flows

```json
{
  "lines": {
    "AstroGalaxy_Tico034": "New words for a line of the game: its talk settings stay",
    "MyNpc_Hello": { "default": "Hi, [player]!", "fr": "Salut, [player] !", "like": "AstroGalaxy_Tico034" },
    "MyNpc_Ask": { "default": "Want a star?", "talk": "flow", "balloon": 0 }
  },
  "flows": {
    "MyNpc_Hello": "MyNpc_Ask",
    "MyNpc_Ask": { "ask": "select", "param": 0, "yes": { "event": "func", "value": 1, "next": "MyNpc_Yes" }, "no": "MyNpc_No" }
  }
}
```

* Each line is either a single string (all languages) or an object with `default` and per-language overrides keyed by BCP-47 tag (`fr-CA`, `fr`) or Nebula language folder (`UsFrench`).
* Message text supports bracketed game message tags. See [Message tags](lumascript/message-tags.md).
* New lines inherit talk metadata from `like` (or standard talk defaults) and can override `talk` (`normal`, `short`, `event`, `compose`, `flow`, or `null`), `balloon`, `camera` (`normal`, `event`, or `none`), `camera_set`, `sound`, `area`, and `already_read`.
* Entries in `flows` specify what follows a line: the next line ID, `null` (end conversation), a conditional branch, or an event.
* Branches specify `ask` (condition), `param`, `yes`, and `no`. For `select`, pass custom strings in `choices` or index one of the 19 built-in choice sets in `param`.
* Events specify `event` (`func`, `func_stop`, `none`, `skip`, `anime`, `switch_a`, `switch_b`, or `kill`), `value`, and `next`.
* Supported conditions: `select`, `func`, `near_player`, `switch_a`, `switch_b`, `player_normal`, `player_bee`, `player_boo`, `power_star_appeared`, `already_done`, `player_luigi`, `galaxy_result`, `time_keep_demo`, and `message_read`.

Nebula merges all lines into the game's message tables during mod preparation so there is zero runtime lookup overhead.

## Patches

Row patches live at `layers/LAYER/patches/GAME-PATH.json`:

```json
{
  "patch": 1,
  "key": ["name"],
  "set":    [ { "where": { "name": "Kuribo" }, "values": { "speed": 2.5 } } ],
  "add":    [ { "name": "GoldKuribo", "speed": 3.0 } ],
  "remove": [ { "name": "Unused" } ],
  "select": [ { "match": { "name": { "glob": "Kuribo*" } }, "values": { "speed": 2.5 } } ]
}
```

| Key | Description |
|---|---|
| `patch` | Patch schema version (`1`). |
| `key` | Primary key columns defined for this table (see [Table keys](table-keys.md)). |
| `set` | Updates fields on rows matching `where`. |
| `add` | Inserts new rows. Fails if a row with the same key already exists. |
| `remove` | Deletes rows matching the specified key. |
| `select` | Updates all rows where every matcher (`equals`, `prefix`, or `glob`) matches its column. |

Missing target rows in `where` or `remove` fail validation with the unmatched key values. Key case sensitivity follows the table's definition.

Selectors are declarative data validated against the table schema. At load time, Nebula logs match counts and emits an informational note if a selector matches zero rows. Every field value is type-checked against the game's table metadata.

### Patch order

* Patches apply from the bottom of the load order upward, then in manifest layer order, then in file order.
* Within a single mod, keyed `set` operations run before `select` operations.
* When two mods edit the same cell—or one adds a row another removes—the higher mod in the load order wins (`L404`), and the **MODS** page reports both mods and the conflicting cell.

### Patching another mod's file

To patch a file introduced by another mod, place the patch at `layers/LAYER/patches/@MOD-ID/MOD-PATH.json` and declare that mod in `needs`.

## Code

```text
code/PLATFORM/mod.ENDING           The entry library. It exports luma_mod.
code/PLATFORM/LIBRARY-FILE         Each extra library named in code.libraries, loaded first, in order.
```

| Platform | Entry library | Notes |
|---|---|---|
| `windows-x64`, `windows-arm64` | `mod.dll` | Standard native DLL. |
| `linux-x64`, `linux-arm64` | `mod.so` | Standard shared object. |
| `macos-arm64`, `macos-x64` | `mod.dylib` | Standard dynamic library. |
| `android-arm64`, `android-x64` | `mod.so` | Loaded by Nebula's custom loader. |
| `ios-arm64` | `mod.dylib` | Unsigned; runs in the iOS Simulator, not on physical iOS devices (iOS requires app-signed binaries). |

By default, `lumalink build` compiles for the seven standard target platforms plus any additional platforms already listed in `luma.json`.

### Rules for code

* Entry libraries export `luma_mod` (via `luma.h`) and cannot import OS libraries beyond loader-permitted symbols. `luma.h` provides `memcpy`, `memset`, and Windows stack probes so stack frames over 4 KiB require no CRT imports. Disallowed imports fail validation.
* Entry libraries may import symbols from extra libraries declared in `code.libraries`.
* Extra native libraries (such as physics or XR SDKs) require the `native` permission, which warns players that the library runs with full device access. The validator lists every system import of each extra library in its report. On iOS, extra libraries are subject to platform code-signing rules.
* Every `LumaImport` entry is validated against the game's self-description on import and against LumaLink's build self-description when packing.
* Service imports use `LUMA_IMPORT_SERVICE` (kind `5`) with a service name and `major.minor` version.
* Only one enabled mod can hold a `LUMA_REPLACE` hook on a given function; the higher mod wins and the lower mod fails with `L805`.
* If the player's platform is absent from `code.platforms`, Nebula disables the mod with an explanation (content-only mods without `code/` run on all platforms).
* Unlisted files under `code/` are rejected.

## Saves a mod brings

Mods can bundle optional save files under `saves/REGION/` declared in `luma.json`'s `saves` array (for example, challenge runs or pre-unlocked stages).

Nebula never overwrites player saves silently. When a player enables the mod, Nebula prompts them through the in-game save import flow—displaying the `why` explanation and requiring explicit slot selection and confirmation.

Each file must be a valid save for its `REGION` directory, and `REGION` must be listed in `game.regions`.

## Errors

Every constraint on this page corresponds to a localized validator rule. Findings always report:

* The mod ID (or archive filename if `luma.json` cannot be parsed)
* The exact archive entry path
* Line and column numbers (for JSON files)
* What was expected

The validator collects all findings in a single pass rather than stopping at the first error. See [Validator rules](validator-rules.md).

## Versions

* Format `1.0` defines the baseline specification on this page.
* Minor revisions add keys, directories, layer conditions, and patch features without altering earlier behavior.
* Each Nebula release supports a defined minor-version range and rejects newer archives with `"made for a newer Nebula (format 1.N)"`.
* Individual sub-formats carry independent version fields (such as `patch: 1`).

## Further reading

* [luma.json](luma-json.md)
* [Table keys](table-keys.md)
* [Validator rules](validator-rules.md)
