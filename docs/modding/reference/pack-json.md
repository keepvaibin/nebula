---
title: pack.json
shortTitle: pack.json
intro: Complete schema and validation rules for pack.json, the modpack manifest.
contentType: reference
---

## About pack.json

`pack.json` is the manifest for a Nebula modpack (`.lumas`), which bundles multiple finished mods into a single installable entry in the player's mod list. It defines pack metadata, member mods, load order, default enable states, and option presets.

A modpack directory contains:

| Path | Purpose |
| ---- | ------- |
| `pack.json` | The modpack manifest. `lumalink pack-modpack` writes it as the first ZIP entry in the `.lumas` archive, as required by Nebula (`L900`). |
| `mods/` | Bundled member `.luma` archives stored directly under `mods/`. Every file in `mods/` must be listed in `mods` (`L901`). |
| `media/` | Pack icon, banner, gallery images, and optional description file stored directly under `media/`. Every file in `media/` must be referenced by a manifest key (`L215`). |

`pack.json` must be valid UTF-8 JSON without comments or duplicate keys. Metadata keys shared with `luma.json` follow the same rules (linked below).

For a walkthrough on creating and sharing modpacks, see [Packing and sharing a mod](../how-tos/packing-and-sharing-a-mod.md).

## Example of a full pack.json

```json
{
  "format": "1.1",
  "id": "cosmic-ultimate-pack",
  "version": "1.0.0",
  "name": "Cosmic Ultimate Pack",
  "summary": "New textures, a harder mode and a bigger Mario, set up to play together.",
  "description": "media/description.md",
  "authors": ["Ada"],
  "credits": [{ "name": "Lin", "role": "Textures" }],
  "license": "MIT",
  "categories": ["Gameplay", "Textures"],
  "tags": ["hard", "hd"],
  "links": { "home": "https://example.com/cosmic", "issues": "https://example.com/cosmic/issues" },
  "icon": "media/icon.png",
  "banner": "media/banner.png",
  "pictures": [{ "path": "media/shot1.jpg", "caption": "Good Egg Galaxy in HD" }],
  "nebula": ">=2.0.0",
  "game": { "id": "RMG" },
  "saves": "own",
  "mods": [
    { "id": "cosmic-hd", "version": "2.1.0", "file": "mods/cosmic-hd.luma", "sha256": "<64 hex digits>" },
    {
      "id": "hard-mode",
      "version": "1.1.0",
      "file": "mods/hard-mode.luma",
      "sha256": "<64 hex digits>",
      "required": false,
      "enabled_by_default": false,
      "role": "Optional",
      "note": "Fewer lives and faster enemies."
    },
    { "id": "big-mario", "version": "1.0.0", "external": { "url": "https://example.com/big-mario-1.0.0.luma", "sha256": "<64 hex digits>" } }
  ],
  "options": {
    "big-mario": { "size": "four", "keep-hat": true }
  }
}
```

> [!TIP]
> `lumalink pack-modpack` automatically computes `sha256` for each bundled `.luma` file and fills in `id` and `version` from each member's `luma.json` if omitted. In your source `pack.json`, you can write `{ "file": "mods/cosmic-hd.luma" }`.

## Keys

| Key | Required | Rules |
| --- | -------- | ----- |
| `format` | Yes | `"1.1"` or `"1.0"`. Older Nebula versions reject unsupported formats (`L205`). In `pack.json`, both values accept all format 1.1 keys below. |
| `id` | Yes | 3–64 characters: lowercase ASCII letters, digits, `-`, and `.`, starting with a letter (`L206`). |
| `version` | Yes | Semantic version (`MAJOR.MINOR.PATCH`). |
| `name` | Yes | Single-line display name, 1–64 characters. |
| `summary` | Yes | Single-line short summary, 1–200 characters. |
| `description` | No | Long description in [Nebula Rich Text](rich-text.md): inline string or path to a `.md` file directly under `media/`. |
| `text` | No | Localized `name`, `summary`, and `description` keyed by language name, as in [luma.json](luma-json.md#text). Unknown language keys trigger `L214`. |
| `authors` | Yes | 1–16 author names, 1–64 characters each. |
| `credits` | No | Up to 32 `{ "name": ..., "role": ... }` entries, 1–64 characters per field. |
| `license` | No | SPDX license expression. |
| `links` | No | `https` URLs for `home`, `source`, `issues`, `donate`, and `discord`. |
| `categories` | No | Up to 3 unique categories from [luma.json](luma-json.md#keys). |
| `tags` | No | Up to 8 unique custom tags following [luma.json](luma-json.md#keys). |
| `icon` | No | Square PNG, JPEG, or still WebP directly under `media/`, 64–1024 px per side. |
| `banner` | No | Wide header image directly under `media/`, as in [luma.json](luma-json.md#keys). |
| `pictures` | No | Up to 12 images directly under `media/`: paths or `{ "path": ..., "caption": ... }` objects (captions 1–120 characters). |
| `nebula` | No | SemVer range of compatible Nebula versions. Out-of-range versions trigger `L803` (too old) or `L809` (too new). |
| `game` | Yes | `id`: `"RMG"`. `regions`: supported disc regions, as in [luma.json](luma-json.md#keys). |
| `saves` | No | `"shared"` (default; uses the player's regular save) or `"own"` (isolated save dedicated to the modpack). |
| `library` | No | `true` or `false`, as in [luma.json](luma-json.md#keys). |
| `mods` | Yes | Array of 1–64 member mods in priority order. See [mods](#mods). |
| `options` | No | Default option overrides for member mods. See [options](#options). |

Unknown keys trigger `L202`, missing required keys trigger `L203`, and invalid values trigger `L204`.

### mods

Each object in `mods` declares one pack member. Priority runs top-to-bottom: when two members modify the same asset or cell, the earlier entry wins, matching the in-game mod list.

| Key | Required | Rules |
| --- | -------- | ----- |
| `id` | Yes | Must match the member's `luma.json` `id` (`L903`) and appear only once in `mods` (`L912`). |
| `version` | Yes | Must match the member's `luma.json` `version` (`L903`). |
| `file` | Either `file` or `external` | Bundled member path formatted as `"mods/NAME.luma"` directly inside `mods/` (`L901`). Must be stored uncompressed in the `.lumas` ZIP (`lumalink pack-modpack` handles this automatically). |
| `sha256` | Required with `file` | 64 lowercase hex digits matching the bundled `.luma` file's SHA-256 (`L902` on mismatch). |
| `external` | Either `file` or `external` | Unbundled download reference containing `url` (`https://` URL to a `.luma` file) and `sha256` (64 lowercase hex digits). Both are required; invalid URLs or hashes trigger `L910`. |
| `required` | No | `true` (default) marks the member as required ("Required by PACK" in the UI). `false` marks it optional ("Optional in PACK"). |
| `enabled_by_default` | No | `true` (default) or `false`. Required members must be enabled by default (`L204`). |
| `role` | No | Single-line label (1–32 characters) shown beside the member in the pack contents view (for example, `"Optional"`). |
| `note` | No | Single-line note (1–200 characters) shown beside the member in the pack contents view. |

Cross-member validation checks the entire pack as a unit:

* Every bundled member is validated individually; member errors are listed under its name and roll up to one `L904` error on the pack.
* Member `needs` can be satisfied by another pack member (in any order) or by built-in mods such as LumaKit. Cross-mod function imports are validated against the exporting member.
* Circular `load` ordering across members triggers `L905`.
* An enabled-by-default member depending on a disabled-by-default member triggers `L906`.
* Two conflicting members both enabled by default trigger `L907`.
* Two members replacing the same game file emit an informational note (`L908`) identifying the winning member.
* All permissions requested across members are aggregated and reported as one `L911` note per permission.

### options

`options` presets option values for member mods, keyed by member ID and then option key:

```json
"options": {
  "big-mario": { "size": "four", "keep-hat": true }
}
```

Member options initialize to the pack's values instead of the member's defaults. Player customizations still take precedence, and resetting the pack on its in-game page restores the pack's preset values.

Preset values follow the same formats as option defaults in `luma.json`:

| Kind | Allowed value |
| ---- | ------------- |
| `toggle` | `true` or `false` |
| `choice` | One of the option's `values` |
| `number` | Number in `[min, max]` aligned to `step` |
| `text` | String up to `max_length` (default `256`), with no newlines or control characters |
| `key` | Control name or key binding string (for example, `"key:j"` or `"b"`) |

Referencing an unknown member ID, unknown option key, or invalid option value triggers `L909` with the specific mismatch identified.

## Further reading

* [Packing and sharing a mod](../how-tos/packing-and-sharing-a-mod.md)
* [lumalink pack-modpack](lumalink-commands/pack-modpack.md)
* [luma.json](luma-json.md)
* [Validator rules](validator-rules.md#modpacks-l900)
