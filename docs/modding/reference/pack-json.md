---
title: pack.json
shortTitle: pack.json
intro: Every key of a modpack's manifest, pack.json, with the rules the pack check applies.
contentType: reference
---

## About pack.json

`pack.json` is the manifest of a modpack. A modpack is a `.lumas` file that holds finished mods and installs as one row of the player's list. `pack.json` says what the pack is, which mods it holds, in which order they load, and how each starts.

A modpack folder holds:

| Path | What it is |
| ---- | ---------- |
| `pack.json` | The manifest. `lumalink pack-modpack` writes it as the first entry of the `.lumas`, as the game requires (L900). |
| `mods/` | The members' `.luma` files, each directly in `mods/`. Every file there must be a member (L901). |
| `media/` | The pack's icon, banner, pictures and description file, each directly in `media/`. Every file there must be named by a key (L215). |

`pack.json` is UTF-8 JSON with no comments and no duplicate keys. The keys it shares with `luma.json` follow the same rules, which are linked from the table below.

For how to make a modpack, see [Packing and sharing a mod](../how-tos/packing-and-sharing-a-mod.md).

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

`lumalink pack-modpack` writes each bundled member's `sha256` from its file. It also writes the member's `id` and `version` from the member's own `luma.json` when `pack.json` leaves them out. In your folder you can write just `{ "file": "mods/cosmic-hd.luma" }`.

## Keys

| Key | Required | Rules |
| --- | -------- | ----- |
| `format` | Yes | `"1.1"` or `"1.0"`. A game older than that refuses the pack (L205). In `pack.json`, either one takes the format 1.1 keys and forms below. |
| `id` | Yes | 3 to 64 characters: lowercase letters, digits, `-` and `.`, starting with a letter (L206). |
| `version` | Yes | A semantic version, `MAJOR.MINOR.PATCH`. |
| `name` | Yes | 1 to 64 characters on one line. |
| `summary` | Yes | 1 to 200 characters on one line. |
| `description` | No | The pack's longer description, in [Nebula Rich Text](rich-text.md): the text itself, or the path of a `.md` file directly in `media/`. |
| `text` | No | The pack's `name`, `summary` and `description` in other languages, by language folder, as in [luma.json](luma-json.md#text). An unknown language is L214. |
| `authors` | Yes | 1 to 16 names, each 1 to 64 characters. |
| `credits` | No | Up to 32 people, each `{ "name": ..., "role": ... }`, 1 to 64 characters each. |
| `license` | No | An SPDX license expression. |
| `links` | No | `home`, `source`, `issues`, `donate` and `discord`: each an `https` URL. |
| `categories` | No | Up to 3, each once, from the list in [luma.json](luma-json.md#keys). |
| `tags` | No | Up to 8 words of your own, each once, as in [luma.json](luma-json.md#keys). |
| `icon` | No | A square picture directly in `media/`, 64 to 1024 pixels. Use PNG or JPEG: the game can't show WebP pictures yet. |
| `banner` | No | A wide picture directly in `media/` for the top of the pack's page, as in [luma.json](luma-json.md#keys). |
| `pictures` | No | Up to 12 pictures directly in `media/`: each a path, or `{ "path": ..., "caption": ... }` with a caption of 1 to 120 characters. |
| `nebula` | No | A semantic version range of Nebula releases. A game outside it is L803 (too old) or L809 (newer than the range). |
| `game` | Yes | `id`: `"RMG"`. `regions`: the discs the pack works with, as in [luma.json](luma-json.md#keys). |
| `saves` | No | `"shared"` (the default): the pack plays on the player's own save. `"own"`: the pack plays on a save of its own, kept apart from the player's. |
| `library` | No | `true` or `false`, as in [luma.json](luma-json.md#keys). |
| `mods` | Yes | The members, 1 to 64, in load order. For more information, see [mods](#mods). |
| `options` | No | The values the pack gives its members' options. For more information, see [options](#options). |

Any other key is L202. A missing required key is L203, and a value that breaks its rule is L204.

### mods

Each member is an object. The first member is at the top of the pack: when two members change the same thing, the higher one wins, as in the player's list.

| Key | Required | Rules |
| --- | -------- | ----- |
| `id` | Yes | The member's id. It must be the id in the member's own `luma.json` (L903), and appear once in `mods` (L912). |
| `version` | Yes | The member's version. It must be the version in the member's own `luma.json` (L903). |
| `file` | One of `file` and `external` | A bundled member: `"mods/NAME.luma"`, directly in `mods/` (L901). The file must be stored in the `.lumas` without compression; `lumalink pack-modpack` does this. |
| `sha256` | With `file` | The SHA-256 of the member's file: 64 lowercase hex digits. A file that doesn't match it is L902. |
| `external` | One of `file` and `external` | A member the pack doesn't carry: `url`, the `https` address of its `.luma` file, and `sha256`, the SHA-256 that file must have. Both are required. An address that isn't `https`, or a `sha256` that isn't 64 lowercase hex digits, is L910. |
| `required` | No | `true` (the default): the pack needs the member, and its line in the pack's contents says "Required by" and the pack's name. `false`: the line says "Optional in" and the pack's name. |
| `enabled_by_default` | No | `true` (the default) or `false`: whether the member is on until the player chooses. A required member must be on by default (L204). |
| `role` | No | One line of 1 to 32 characters, shown on the member's line in the pack's contents in the game, for example `"Optional"`. |
| `note` | No | One line of 1 to 200 characters, shown on the member's line in the same place. |

The pack check also checks the members together:

* Each bundled member is checked as a mod on its own. Its own errors are listed under its name, and the pack gets one L904 for it.
* A member's `needs` can be met by another member, in any order, or by a mod the game already has, such as LumaKit. A member's calls to another member's functions are checked against that member.
* Members that load in a circle through their `load` keys are L905.
* A member that is on by default and needs a member the pack leaves off is L906.
* Two members that are on by default and conflict are L907.
* Members that replace the same game file give the note L908, which names the one that wins.
* The permissions the members ask for are listed together, one note L911 for each permission.

### options

`options` gives a member's options the values the pack wants, by member id and then option key:

```json
"options": {
  "big-mario": { "size": "four", "keep-hat": true }
}
```

Each member's option starts at the pack's value, as if it were the member's own default. A choice the player makes still wins, and resetting the pack on its page goes back to the pack's values.

Write each value as that kind of option takes its default in `luma.json`:

| Kind | Value |
| ---- | ----- |
| `toggle` | `true` or `false`. |
| `choice` | One of the option's `values`. |
| `number` | A number from the option's `min` to its `max`, on its `step`. |
| `text` | Text of at most the option's `max_length` (256 when it has none), with no newline or other control character. |
| `key` | A key or a control, as a key option's default: `"key:j"` or `"b"`. |

A member id the pack doesn't have, an option key the member doesn't have, or a value the option doesn't take is L909. The finding names which one it is.

## Further reading

* [Packing and sharing a mod](../how-tos/packing-and-sharing-a-mod.md)
* [lumalink pack-modpack](lumalink-commands/pack-modpack.md)
* [luma.json](luma-json.md)
* [Validator rules](validator-rules.md#modpacks-l900)
