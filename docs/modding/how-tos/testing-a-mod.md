---
title: Testing a mod
shortTitle: Test a mod
intro: Write automated tests that launch Nebula with your mod, drive gameplay on a deterministic frame clock, and assert on facts, logs, screenshots, and audio.
contentType: how-tos
---

## About mod tests

Mod tests automate gameplay verification end to end. Each test initializes a clean save, loads a stage, injects controller inputs on a deterministic frame clock, captures screenshots and audio, and validates assertions against facts, log output, and images. Because tests count simulation frames rather than wall-clock time, results stay deterministic across machines.

Store each test in its own subdirectory under `tests/`:

```text
moon-jump/
  luma.json
  source/main.lum
  tests/
    jump/
      test.json
      refs/after.png
```

For the full schema reference, see [Test files](../reference/test-files.md).

## Prerequisites

* Nebula installed via Nebula Setup (`lumalink test` launches the installed build).
* Windows x64 or Linux x64 (the bundled test kit supports only these platforms).
* LumaLink installed. See [Installing LumaLink](../get-started/installing-lumalink.md).
* Python 3 on your `PATH`, or `LUMALINK_PYTHON` pointing to your Python executable.

## Writing a test

1. Create a test folder under `tests/`, such as `tests/jump`.
1. Create `test.json` inside that folder. This example loads Good Egg Galaxy, holds <kbd>A</kbd> to jump, captures a screenshot, and verifies a mod log line:

   ```json
   {
     "harness": 1,
     "name": "jump",
     "about": "One jump shows 1 in the top left corner",
     "mods": ["../.."],
     "stage": { "name": "EggStarGalaxy", "scenario": 1 },
     "steps": [
       { "at": 30, "hold": ["A"], "frames": 8 },
       { "at": 120, "picture": "after" },
       { "at": 130, "end": true }
     ],
     "expect": [
       { "log": "jump 1" }
     ]
   }
   ```

   * `"mods": ["../.."]` points to your mod directory two levels above `tests/jump`.
   * Frame `0` is the first frame on which the player has control; `at` counts 60 FPS simulation frames from there.
   * Every test must include exactly one `end` step.

## Running tests

Execute all tests in your mod with a single command:

```shell
lumalink test moon-jump
```

LumaLink builds your mod, launches Nebula headless and muted for each test, and prints every assertion result:

```text
jump (d3d12): pass
  pass  the run ended at its end step: found 130
  pass  the mod moon-jump loaded: found true
  pass  log matches jump 1: found ["[    2.104] game: [mod moon-jump] jump 1"]
1 of 1 tests passed; the runs are in moon-jump-tests
```

`lumalink test` exits with code `0` when every test passes, making it ready for CI pipelines.

To run against Vulkan instead of Direct3D 12, pass `--renderer vulkan`. To run a test across multiple backends, specify them in the test's `renderers` array.

## Writing assertions

### Logging custom facts from your mod

Emit structured values from LumaScript using `log fact`:

```lumascript
log fact "jumps" jumps
```

Assert against the emitted value in `test.json` using `mod.ID.NAME` (where `ID` is your mod's ID):

```json
{ "fact": "mod.moon-jump.jumps", "is": 1 }
```

Use `when` to select which emission to evaluate: `last` (default), `first`, `any`, or `all`. Numeric assertions also support `less`, `more`, `at_least`, `at_most`, and `near`.

### Querying game state directly

Use a `call` step to invoke a game function and store its return value, or a `read` step to inspect a field on the player or an actor:

```json
{ "at": 120, "call": "MR::getPlayerPos", "signature": "Vec3f *()", "fact": "pos" },
{ "at": 120, "read": "Mario.mVelocity", "of": "player", "type": "TVec3f", "fact": "speed" }
```

### Comparing screenshots

A `picture` step captures a 1280×720 frame. You can compare it against a golden reference image or check the average RGB color of a bounding box:

```json
{ "picture": "after", "like": "refs/after.png", "within": { "rmse": 6.0 } },
{ "picture": "after", "box": [40, 40, 120, 60], "mean_rgb": [240, 200, 60], "within": 30 }
```

A completely solid-color frame automatically fails the test (catching unrendered frames) unless a `mean_rgb` check explicitly sets `"one_colour": true`.

Reference paths may contain `{renderer}` (for example, `refs/{renderer}/after.png`) to store backend-specific golden images. To generate initial references, run the test once, inspect the screenshots in the run folder, and copy verified images into `refs/`.

### Waiting on events instead of frame numbers

Replace fixed `at` timestamps with `after` to trigger a step once a fact or log entry appears:

```json
{ "after": { "fact": "mod.moon-jump.landed", "is": true }, "timeout": 600, "picture": "landed" }
```

## Configuring initial state

| Goal | Configuration |
| --- | --- |
| Pre-populate spin, stars, or flags | `"save": { "spin": true, "stars": 10, "flags": ["PowerStarGet"] }` |
| Load a stage and scenario | `"stage": { "name": "EggStarGalaxy", "scenario": 1 }` |
| Position the player | `"player": { "position": [0, 1150, 0] }` or `"player": { "at": "Kuribo#0" }` |
| Start in a power-up form | `"player": { "form": "fire" }` |
| Override mod options | `"mods": [{ "path": "../..", "options": { "Speed": 2 } }]` |
| Deny a permission | `"mods": [{ "path": "../..", "permissions": { "net.internet": "deny" } }]` |
| Set display language | `"language": "EuGerman"` |
| Target a specific disc region | `"disc": "RMGJ01"` with `"language": "JpJapanese"` |

The harness reads back every setup option before frame `0`. If any item fails to apply, the test aborts as `setup-failed` rather than producing a false pass.

The default window size is 1280×720. Override it with `"window": [width, height]` (for example, `[1920, 360]` for 48:9 ultrawide).

> [!NOTE]
> Nebula v2 supports verified US, PAL, JP, and KR disc languages (Korean `RMGK01` is experimental). A test that specifies `"disc"` runs only against that disc's `game.pak`. If your installed Nebula uses a different region, import the additional disc and set `LUMA_TEST_PAKS` to semicolon-separated `DISCID=PATH` pairs (such as `RMGJ01=PATH`). Otherwise, the test reports `not-run` and names the required disc.

## Navigating game menus

In native game menus, <kbd>A</kbd> activates whichever button is highlighted or under the pointer. Move the pointer first, then press <kbd>A</kbd>:

```json
{ "at": 60, "hold": ["PLUS"], "frames": 4 },
{ "at": 90, "pointer": [0.371, 0.654], "frames": 40 },
{ "at": 120, "hold": ["A"], "frames": 4 }
```

`pointer` takes normalized screen coordinates from `0` to `1` (left to right, top to bottom). Capture a `picture` of the menu to measure button coordinates. For Nebula's built-in overlay menus, use [menu steps](#working-nebulas-settings-and-questions) instead.

## Working Nebula's settings and questions

Menu steps address Nebula's UI semantically by page, mod, row, or button without relying on frame numbers. Each step executes sequentially as soon as the expected UI appears, including during startup permission prompts:

```json
{ "menu": "mods" },
{ "select": { "mod": "gold-throw" } },
{ "press": "S.DETAILS" },
{ "wait": { "screen": "mod_page" } },
{ "press": "S.BLOCK" },
{ "wait": { "button": "S.UNBLOCK" } },
{ "press": "SettingsBack" },
{ "wait": { "screen": "mods" } },
{ "press": "SettingsApply" }
```

Rows and buttons use text IDs from `localization/NebulaText.tsv`, making tests portable across all languages and operating systems. Each menu step waits up to 4 seconds of real time by default (configurable via `limit_ms` up to 10 seconds). If the expected element never appears, the test fails and prints the active UI state.

For all supported menu steps, see [Menu steps](../reference/test-files.md#menu-steps).

## Testing expected failures and faults

To verify that Nebula rejects an invalid mod with a specific diagnostic, set `"loads": false` and assert on the log output:

```json
"mods": [{ "path": "broken", "loads": false }],
"expect": [{ "log": "broken not started: " }]
```

To verify fault-guard handling for a mod that intentionally crashes, declare it in `faults`: `"faults": [{"mod": "broken"}]`.

## Inspecting test output and verdicts

Each run writes artifacts to `TEST/RENDERER/` inside the work directory (by default, `<mod-folder>-tests` beside your mod):

* `result.json`: Final verdict and per-assertion actual vs. expected values.
* `run.log`: Complete game and mod log output.
* `facts.jsonl`: Every recorded fact with its frame number.
* `pictures/`: Captured screenshots.
* `audio.wav`: Recorded audio output.

| Verdict | Meaning and next step |
| --- | --- |
| `fail` | One or more assertions failed. Inspect `result.json` and `pictures/`. |
| `setup-failed` | Initial state failed to apply (for example, an invalid stage name). Check the reported reason. |
| `not-run` | The test requires a different disc region (`disc`). Configure `LUMA_TEST_PAKS`. |
| `crashed` | Nebula crashed. Inspect the crash dump path and trailing lines of `run.log`. |
| `timeout` | Exceeded `limit_seconds` without advancing a step. |
| `hung` | No step completed for 120 seconds. |
| `not-reached` | Exceeded `limit_seconds` at full speed without hitting the `end` step. Review preceding steps and facts. |
| `too-slow` | Exceeded `limit_seconds` while running below 80% speed due to host contention. Re-run alone or increase `limit_seconds`. |
| `harness-error` | Invalid `test.json` syntax or schema. Check the named key and path. |

## About the test kit

Installed Nebula builds do not ship test binaries. Instead, `lumalink test` uses the test kit installed by LumaLink Setup in the `test` directory beside `lumalink` (identified by `kit.json`). Override the kit path with `LUMA_TEST_KIT`.

The test kit supplies three components:

* The Python test runner (`tools/lumacore/luma_test.py`), overridable via `--runner` or `LUMA_TEST_RUNNER`, and Python executable via `--python` or `LUMALINK_PYTHON`.
* The native test extension loaded by Nebula during test sessions.
* The game-side test harness source (`luma_test.c`), compiled automatically by LumaLink against the installed game's SDK before running tests.

The bundled test kit targets Windows x64 and Linux x64. On other platforms (including Windows on ARM), `lumalink test` exits with:

```text
this LumaLink has no test kit for this system: lumalink test runs on Windows x64 and Linux x64. Reinstall LumaLink with its Setup, or set LUMA_TEST_KIT
```

If `--bin` points to a developer build directory that already includes a test extension, `lumalink test` uses that build's test components directly instead of the kit.

## Further reading

* [Test files](../reference/test-files.md)
* [lumalink test](../reference/lumalink-commands/test.md)
