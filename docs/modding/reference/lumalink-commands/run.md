---
title: lumalink run
shortTitle: run
intro: Start the installed game with a mod: a folder is packed first, then imported into the game's mods. A mod folder plays in dev mode until the game is closed: each change is put into the running game and reloaded. With a Nebula that has Dev Mode, that is its code, textures, shaders, tables, messages and luma.json, on saves of the session's own; with an older one, its code.
contentType: reference
---

## About lumalink run

Start the installed game with a mod: a folder is packed first, then imported into the game's mods. A mod folder plays in dev mode until the game is closed: each change is put into the running game and reloaded. With a Nebula that has Dev Mode, that is its code, textures, shaders, tables, messages and luma.json, on saves of the session's own; with an older one, its code.

In Dev Mode, the target's dev toolkit is loaded with every mod you play, unless you add `--no-toolkit`. When the mod you play is the dev toolkit itself (its `id` is the target's toolkit's), your folder is played and the target's copy is not loaded over it.

## Example

```shell
lumalink run moon-jump
lumalink run moon-jump --dev-save preset:120stars
lumalink run moon-jump --bin D:\Games\Nebula-portable
```

## Usage

```text
lumalink run [OPTIONS] <PATH> [ARGUMENTS]...
```

## Arguments

| Argument | Description |
|---|---|
| `[ARGUMENTS]...` | Arguments for the game after --, as its command line takes them (--seconds, --settings, --data...). |
| `<PATH>` | A mod folder, a .luma file or a .lumas file. |

## Options

| Option | Description |
|---|---|
| `--dev-save <MODE>` | Dev Mode's saves: isolated (the default: saves of the session's own, so yours are not written), main (your own saves) or preset:120stars (a file with every star). For a mod folder, with a Nebula that has Dev Mode. |
| `--no-toolkit` | Dev Mode without the dev toolkit, which is otherwise loaded with every mod you test. |
| `--bin <FOLDER>` | A Nebula folder to play in place of the installed one: a portable copy (its data stays in its own data folder) or an install. Default: LUMALINK_NEBULA, then the installed Nebula. |
| `--names <FOLDER>` | The game's self-description folder (function rows and types), for the rules on a mod's code. Default: the installed Nebula's when it is the target's release, else the target's. |
| `--platform <PLATFORM>` | A platform to check the code for (repeat for several). Default: the seven the game runs mods on, as build makes. |
| `--game <FILE>` | Your imported game (Nebula's game.pak): its files, tables and keys. Default: the installed Nebula's when it is the target's release, else the disc imported for the target. |
| `--no-installed` | Leave out the installed game: only what --game and --names name is read, and the rules they would check are named as not checked. |
| `--mods <FOLDER>` | Your mod folder: the mods (folders and .luma files) a mod's needs are found in. Without it, they are looked for beside the mod, in the installed game's mods and in the mods that come with the game. |
| `-h, --help` | Print this help. |
| `--language <LANGUAGE>` | The language LumaLink and the validator speak: one of the game's 14, by its name in the game (UsEnglish, EuGerman, JpJapanese...). Default: UsEnglish. |
| `--target <TARGET>` | The game target: its id (nebula-2.0), its short id (2.0) or its name. Default: LUMALINK_TARGET, then the one chosen with lumalink target use, then the newest. |

Every message and help text is available in each of the game's 14 languages, chosen with `--language`.

## Further reading

* [Reloading a mod while playing](../../how-tos/reloading-a-mod-while-playing.md)
