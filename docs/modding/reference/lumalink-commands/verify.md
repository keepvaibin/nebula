---
title: lumalink verify
shortTitle: verify
intro: Verify that a `.luma` or `.lumas` archive matches the exact output packed from its source folder.
contentType: reference
---

## About lumalink verify

`lumalink verify` checks that a `.luma` mod archive or `.lumas` modpack archive is byte-for-byte identical to the output produced by packing its source folder.

## Example

```shell
lumalink verify moon-jump.luma --source moon-jump
```

## Usage

```text
lumalink verify --source <FOLDER> [OPTIONS] <FILE>
```

## Arguments

| Argument | Description |
|---|---|
| `<FILE>` | Path to the `.luma` or `.lumas` archive to verify. |

## Options

| Option | Description |
|---|---|
| `--source <FOLDER>` | Path to the source mod folder or modpack folder used to produce the archive. |
| `-h, --help` | Print help information. |
| `--language <LANGUAGE>` | Language for LumaLink and validator messages. Accepts any of the game's 14 language names (`UsEnglish`, `EuGerman`, `JpJapanese`, and so on). Default: `UsEnglish`. |
| `--target <TARGET>` | Target Nebula release, specified by ID (`nebula-2.0`), short ID (`2.0`), or name. Resolution order: `--target`, `LUMALINK_TARGET`, the target set with `lumalink target use`, then the newest installed target. |

All output and help text support the game's 14 languages via `--language`.
