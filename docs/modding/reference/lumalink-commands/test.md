---
title: lumalink test
shortTitle: test
intro: Build a mod and run its LumaScript test blocks and `tests/**/test.json` suites headlessly in Nebula.
contentType: reference
---

## About lumalink test

`lumalink test` compiles a mod, executes its LumaScript `test` blocks and every `tests/**/test.json` suite in a hidden, muted Nebula instance, and prints the pass/fail result and observed output for each check.

## Example

```shell
lumalink test moon-jump
```

## Usage

```text
lumalink test [OPTIONS] <FOLDER>
```

## Arguments

| Argument | Description |
|---|---|
| `<FOLDER>` | Path to the mod folder. |

## The test kit

Standard Nebula installations do not include test harness components. Instead, `lumalink test` uses the test kit that LumaLink Setup installs in the `test` directory alongside the `lumalink` executable (identified by its `kit.json` manifest). Set `LUMA_TEST_KIT` to point to a kit in another directory.

From the test kit, `lumalink test` loads:

* Nebula's test runner (`tools/lumacore/luma_test.py`), executed with Python. Override the runner with `--runner` or `LUMA_TEST_RUNNER`, and override the Python interpreter with `--python` or `LUMALINK_PYTHON`.
* The host test extension loaded by Nebula for each test run.
* The game-side harness source (`luma_test.c`), which LumaLink compiles against the installed Nebula SDK before running tests.

The bundled test kit targets Windows x64 and Linux x64. On unsupported platforms (including Windows on ARM), `lumalink test` exits with the following message:

```text
this LumaLink has no test kit for this system: lumalink test runs on Windows x64 and Linux x64. Reinstall LumaLink with its Setup, or set LUMA_TEST_KIT
```

If `--bin` points to a Nebula build directory that includes a built-in test extension, `lumalink test` uses that build's harness components directly instead of an external kit.

## Options

| Option | Description |
|---|---|
| `--bin <FOLDER>` | Nebula build directory containing test harness components (host extension and game-side harness). Resolution order: `--bin`, `LUMA_TEST_BIN`, then the installed Nebula's version directory. |
| `--runner <FILE>` | Path to the test runner script (`luma_test.py`). Resolution order: `--runner`, `LUMA_TEST_RUNNER`, then the kit's `tools/lumacore/luma_test.py`. When `--bin` points to a build directory with integrated test components, searches `<bin>/luma/test` followed by `tools/lumacore/luma_test.py` above it. |
| `--python <FILE>` | Python executable used to invoke the test runner. Resolution order: `--python`, `LUMALINK_PYTHON`, then `python`. |
| `--work <FOLDER>` | Directory for test run artifacts and logs. Default: `<folder>-tests` alongside `<FOLDER>`. |
| `--lock <FILE>` | Lock file used to serialize concurrent test runs. Resolution order: `--lock`, `LUMA_TEST_LOCK`, then `run.lock` inside the work directory. |
| `--renderer <RENDERER>` | Graphics backend to use: `d3d12`, `d3d11`, `vulkan`, or `metal`. Default: each test's configured renderer list on Windows, `vulkan` on Linux, and `metal` on macOS. |
| `--game <FILE>` | Path to your imported game archive (`game.pak`) used during test runs. Default: the `game.pak` belonging to the `--bin` installation, then the installed Nebula's `game.pak`. |
| `-h, --help` | Print help information. |
| `--language <LANGUAGE>` | Language for LumaLink and validator messages. Accepts any of the game's 14 language names (`UsEnglish`, `EuGerman`, `JpJapanese`, and so on). Default: `UsEnglish`. |
| `--target <TARGET>` | Target Nebula release, specified by ID (`nebula-2.0`), short ID (`2.0`), or name. Resolution order: `--target`, `LUMALINK_TARGET`, the target set with `lumalink target use`, then the newest installed target. |

All output and help text support the game's 14 languages via `--language`.

## Further reading

* [Testing a mod](../../how-tos/testing-a-mod.md)
* [Test files](../test-files.md)
