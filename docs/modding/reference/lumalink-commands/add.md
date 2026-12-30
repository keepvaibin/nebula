---
title: lumalink add
shortTitle: add
intro: Add a validated dependency, option, asset, character, or manifest entry to a mod folder.
contentType: reference
---

## About lumalink add

`lumalink add` adds a component, asset, or manifest entry to a mod folder and validates the change before saving it. Common uses include adding dependencies (`add need lumakit <folder>`), configurable options (`add option balls <folder> --kind number --default 3 --name Balls`), game file replacements (`add file title.arc <folder> --at LayoutData/Title.arc`), and custom character models (`add character <model.glb> <folder> --replaces mario`).

## Example

```shell
lumalink add need lumakit moon-jump
lumalink add option balls moon-jump --kind number --default 3 --name Balls
lumalink add file title.arc moon-jump --at LayoutData/Title.arc
```

Format 1.2 options (`lumalink add` moves the manifest to `"format": "1.2"` for them):

```shell
lumalink add option who moon-jump --kind mii --default "" --name Mii --section Character
lumalink add option recolor moon-jump --kind button --name "Match color" --enabled-when '{"option":"who","not_empty":true}' --disabled-reason "Choose a Mii first."
lumalink add option glow moon-jump --kind color --alpha --default "#FFD20080" --name "Glow color"
lumalink add option size moon-jump --kind number --default 100 --min 50 --max 200 --step 5 --display slider --unit % --name Size --help-line "How large the character is."
```

## Usage

```text
lumalink add [OPTIONS] <ITEM> <VALUE> <FOLDER>
```

## Arguments

| Argument | Description |
|---|---|
| `<FOLDER>` | Path to the mod folder. |
| `<VALUE>` | Value for the item type: a model (`.glb`), mod ID, name, language code, file path, or game table path. |
| `<ITEM>` | Kind of item to add: `character`, `need`, `conflict`, `after`, `before`, `takes-over`, `author`, `text`, `permission`, `option`, `layer`, `file`, `asset`, `texture`, `icon`, `picture`, `save`, `patch`, or `script`. |

## Options

| Option | Description |
|---|---|
| `--replaces <NAME>` | Game character or model to replace: `mario`, `luigi`, or a model name. |
| `--as <PATH>` | For `character`: write the model as a mod asset at `layers/base/assets/<PATH>.glb` so your mod code can render it on the target character's skeleton without replacing the base game model. |
| `--joint <GAME=SOURCE>` | For `character`: map game joint `GAME` to model joint `SOURCE`, overriding automatic joint matching. Use `GAME=` to leave a joint unmapped. You can use this option more than once. |
| `--version <RANGE>` | For `need`: compatible semver version range for the dependency. Default: any version. |
| `--why <TEXT>` | For `conflict`, `permission`, and `save`: single-line explanation displayed to players. |
| `--host <HOST>` | For `permission net.internet`: allowed destination host (repeatable). |
| `--root <ROOT>` | For `permission fs.exchange`: allowed directory root for reading or writing (repeatable). |
| `--kind <KIND>` | For `option`: option type (`choice`, `number`, `toggle`, `text`, `key`, or, in format 1.2, `color`, `mii`, `button`). A `button` takes no `--default`. |
| `--default <VALUE>` | For `option`: default value used until the player changes it. For `key` options, pass a JSON object matching the `luma.json` schema to assign per-device bindings (for example, keyboard `key:q` and gamepad `dpad_up`). |
| `--name <TEXT>` | For `option`: label displayed on the Mods screen. For `text`: localized mod name for that language. |
| `--summary <TEXT>` | For `text`: localized mod summary for that language. |
| `--min <NUMBER>` | For `option` (`number`): minimum allowed value. |
| `--max <NUMBER>` | For `option` (`number`): maximum allowed value. |
| `--step <NUMBER>` | For `option` (`number`): increment between allowed values. |
| `--value <VALUE>` | For `option` (`choice`): choice entry, written as `value` or `value=display name` (repeatable, order preserved). |
| `--max-length <COUNT>` | For `option` (`text`): maximum character count. |
| `--section <TEXT>` | For `option` (format 1.2): the heading it stands under. |
| `--help-line <TEXT>` | For `option` (format 1.2): a line that says what it does. |
| `--enabled-when <JSON>` | For `option` (format 1.2): usable only while this [rule](../luma-json.md#format-12-options) holds. |
| `--visible-when <JSON>` | For `option` (format 1.2): shown only while this rule holds. |
| `--disabled-reason <TEXT>` | For `option` (format 1.2): why it cannot be used while `--enabled-when` does not hold. |
| `--alpha` | For `option` (`color`): the value has opacity too (`#RRGGBBAA`). |
| `--display slider` | For `option` (`number`): draw a slider. |
| `--unit <TEXT>` | For `option` (`number`): shown after the value. |
| `--value-image <VALUE=FILE>` | For `option` (`choice`): the picture on the value's card (repeatable). |
| `--preview-mii <KEY>` | For `option` (`choice`): the `mii` option whose face the cards draw. |
| `--when-option <KEY=VALUE>` | For `layer`: activate the layer when option `KEY` equals `VALUE` (repeatable; repeating the same key matches any of its values). |
| `--when-region <REGION>` | For `layer`: activate the layer in the specified game regions (repeatable). |
| `--when-language <LANGUAGE>` | For `layer`: activate the layer for the specified language folders (repeatable). |
| `--when-platform <PLATFORM>` | For `layer`: activate the layer on the specified platforms (repeatable). |
| `--when-code` | For `layer`: let mod code decide whether to activate the layer before content loads. |
| `--at <PATH>` | Target path: for `file`, the game path to replace; for `asset`, the path inside the mod (default: filename); for `texture`, the game texture name (default: filename). |
| `--language <LANGUAGE>` | Language for LumaLink and validator messages. Accepts any of the game's 14 language names (`UsEnglish`, `EuGerman`, `JpJapanese`, and so on). Default: `UsEnglish`. |
| `--layer <LAYER>` | For `file`, `asset`, `texture`, and `patch`: target layer name. |
| `--region <REGION>` | For `save`: game region for the save file. |
| `--target <TARGET>` | Target Nebula release, specified by ID (`nebula-2.0`), short ID (`2.0`), or name. Resolution order: `--target`, `LUMALINK_TARGET`, the target set with `lumalink target use`, then the newest installed target. |
| `--names <FOLDER>` | Path to the game metadata directory (function tables and type definitions) used to validate mod code. Default: the installed Nebula's metadata if it matches the target release and is not older than the Mod SDK that comes with LumaLink, otherwise the metadata in that SDK. |
| `--platform <PLATFORM>` | Target platform to check code for (repeatable). Default: the seven platforms that run mod code. |
| `--game <FILE>` | Path to your imported game archive (`game.pak`) containing game files, tables, and keys. Default: the installed Nebula's `game.pak` if it matches the target release, otherwise the disc imported for the target. |
| `--no-installed` | Ignore the installed copy of Nebula. Reads only the paths passed via `--game` and `--names`, and reports skipped rules whose inputs were omitted. |
| `--mods <FOLDER>` | Directory containing dependency mods (mod folders and `.luma` files). If omitted, LumaLink searches beside the mod folder, in the installed Nebula's mods directory, and in bundled mods. |
| `-h, --help` | Print help information. |

All output and help text support the game's 14 languages via `--language`.
Diagnostic findings report the same validator codes shown in Nebula.

## Further reading

* [luma.json](../luma-json.md)
