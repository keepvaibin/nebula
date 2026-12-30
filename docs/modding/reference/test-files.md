---
title: Test files
shortTitle: Test files
intro: Complete schema for test.json files, including setup options, frame-clock steps, menu actions, assertions, and output artifacts.
contentType: reference
---

## About test files

Automated mod tests launch Nebula with your mod installed, configure a deterministic save, stage, and player state, drive scripted inputs on a fixed frame clock, and verify results. Running `lumalink test` executes every `tests/**/test.json` in a mod repository. For a step-by-step guide, see [Testing a mod](../how-tos/testing-a-mod.md).

Each test lives in a directory containing `test.json` and any supporting assets (such as reference screenshots or fixture mods); all paths in `test.json` are relative to that directory. Tests run headless with audio written to a file and isolated saves, settings, and app data, leaving your personal Nebula installation untouched.

```json
{
  "harness": 1,
  "name": "gold-throw",
  "about": "A spin as gold Mario throws one gold ball",
  "mods": ["../.."],
  "save": { "spin": true },
  "stage": { "name": "EggStarGalaxy", "scenario": 1 },
  "player": { "form": "normal" },
  "steps": [
    { "at": 60, "picture": "start" },
    { "at": 120, "shake": 10 },
    { "at": 150, "picture": "after-spin" },
    { "at": 150, "call": "MR::getPlayerPos", "signature": "Vec3f *()", "fact": "player.pos" },
    { "at": 600, "end": true }
  ],
  "expect": [
    { "fact": "mod.gold-throw.balls_thrown", "is": 1 },
    { "picture": "after-spin", "like": "refs/{renderer}/after-spin.png", "within": { "rmse": 6.0 } },
    { "no_log": "not started" }
  ]
}
```

A test suite (`suite.json`) executes multiple test directories sequentially:

```json
{ "harness": 1, "tests": ["first", "more/second"] }
```

Unrecognized keys or mistyped values anywhere in `test.json` abort the test immediately with the offending key and location.

## Top-level keys

| Key | Required | Description |
|---|---|---|
| `harness` | Yes | Harness schema version (`1`). |
| `name` | Yes | Unique test identifier within a suite (`a-z`, `A-Z`, `0-9`, `-`, `_`, `.`). |
| `about` | Yes | Single-line summary of what the test verifies. |
| `steps` | Yes | Ordered actions executed on the test clock (see [Steps](#steps)). Must contain exactly one `end` step. |
| `expect` | Yes | Post-run assertions (see [Checks](#checks)). May be empty if reaching `end` cleanly is sufficient. |
| `proves` | No | List of capability IDs from `capabilities.json` recorded in `result.json` for coverage tracking. |
| `mods` | No | Mods to install in load order, as paths (mod folders or `.luma` files) or objects (see [Mod entries](#mod-entries)). A test in `tests/NAME/` references the parent mod as `"../.."`. |
| `pack` | No | Modpack ID. Installs `mods` as members of that pack in order, each running under `PACK+MOD` (so facts are logged as `mod.PACK+MOD.KEY`). Incompatible with `folder`, `copies`, `remove`, or `import`. |
| `code` | No | Default consent answer for mod code: `allow` (default), `deny`, or `ask` (leaves the prompt visible on screen). |
| `language` | No | Disc language (`UsEnglish`, `UsSpanish`, `UsFrench`, `EuEnglish`, `EuSpanish`, `EuFrench`, `EuGerman`, `EuItalian`, `EuDutch`, or `JpJapanese`). Defaults to the disc's primary language. Region-specific languages also require `disc`. |
| `disc` | No | Required disc region (`RMGE01`, `RMGP01`, `RMGJ01`, or `RMGK01`). Matches the active `game.pak` or resolves via `--pak-for DISC=PATH` / `LUMA_TEST_PAKS` (`DISC=PATH` pairs joined by `;`). Missing discs yield verdict `not-run` (non-passing). |
| `window` | No | Viewport dimensions in pixels as `[width, height]` (`64`–`16384`; default `[1280, 720]`). Determines captured screenshot dimensions. |
| `seed` | No | Deterministic RNG seed (default `0`). |
| `renderers` | No | Backends to run against: any subset of `d3d12`, `vulkan`, and `d3d11` (default `["d3d12"]`). |
| `limit_seconds` | No | Maximum wall-clock runtime in seconds (default `180`). |
| `save` | No | Initial save-file state (see [Save](#save)). |
| `stage` | No | Starting stage (see [Stage](#stage)). Omit to start on the title screen. |
| `player` | No | Initial player position, form, and health (see [Player](#player)). Requires `stage`. |
| `continue_from` | No | Name of an earlier passing test in the same suite whose saves, settings, and installed mods carry over into this test. |
| `device` | No | `keyboard` (default) or `pad`. With `pad`, controller rumble values are recorded as the `input.motor` fact. |
| `faults` | No | Mods expected to fault during the run, as `[{"mod": "ID"}]`. Unexpected mod faults fail the test. |
| `ends` | No | Expected termination mode: `end` (default), `crash` (must crash before `end`), or `crash-at-stop` (must reach `end` and crash during shutdown/mod `stop`). Crash modes require a `log` assertion whose pattern starts with `crash: `. |
| `starts` | No | Expected number of Nebula process launches when steps trigger restarts. |
| `safe_start` | No | Simulates safe-start conditions: `asked` (manual safe start), `crash` (all mods disabled after an unattributed crash), or `crash-code` (all mod code disabled after a code-active crash). To test an attributed crash, follow an `"ends": "crash"` test with `continue_from`. |
| `fresh` | No | `true` clears the shader cache to simulate a first-time launch. |
| `keeps_cache` | No | With `continue_from`: `true` also carries over the shader cache the earlier test left, as the same player's next launch would find it. |
| `time` | No | `steps` (default, deterministic fixed-step) or `real` (wall-clock pacing). See [The test clock](#the-test-clock). |
| `clock` | No | `title` (default) or `start`, for tests without `stage`. See [The test clock](#the-test-clock). |
| `saves` | No | Relative directory of pre-seeded save files matching Nebula's save layout (for example, `RMGE/Nebula.sav`). |
| `invite` | No | Starts Nebula with `--invite` and this text, as an invitation from another player does. A mod reads it with `system.take_launch_payload`. On computers only. |
| `link` | No | Starts Nebula with this `nebula:` link, as a web page's link does. |
| `visible` | No | `true` displays the game window instead of running hidden. Intended for presentation-pacing tests. |
| `settings` | No | List of `"GALAXY_NAME=value"` overrides validated against `tools/verify/settings_args.py` (for example, `"GALAXY_VSYNC_INTERVAL=1"`). Unknown names fail with `harness-error`. |
| `diagnostics` | No | List of `--diagnostics` recorder names (such as `present-stats`, `frame-times`, or `timeline`, which writes `timeline.bin` to the run folder). |
| `bare` | No | `true` runs without the test extension or mods. Only `wait`, `picture`, `key`, `text`, `settings`, `row`, and `end` steps and log/picture/sound checks are permitted. |
| `hide_game_files` | No | Relative paths omitted from the run's copy of the game directory. |
| `systems` | No | Supported platforms (`windows`, `linux`, `macos`, `android`, `ios`). On unlisted platforms, the test reports `not-run`. |

## Mod entries

Entries in `mods` accept either a path string or an object:

```json
{ "path": "mods/broken.luma", "options": { "Speed": 2 }, "code": "allow", "permissions": "allow", "install": "import", "loads": false }
```

| Key | Default | Description |
|---|---|---|
| `path` | Required | Path to a mod directory or `.luma` file. |
| `options` | Mod defaults | Map of option keys to values. Number options accept `{"free_port": "NAME"}` to allocate a shared ephemeral TCP port; text options accept `{"free_port": "NAME", "text": "http://127.0.0.1:{port}"}` so parallel test servers never collide on fixed ports. |
| `code` | Top-level `code` | `allow`, `deny`, or `ask` for this mod. |
| `permissions` | `"allow"` | `"allow"`, `"deny"`, or a per-permission map (for example, `{"net.internet": "deny"}`). Naming an undeclared permission fails the test. |
| `install` | `"placed"` | `"placed"` copies directly into `mods/`; `"import"` routes through the in-game import pipeline and validator UI. |
| `loads` | `true` | Set `false` when the mod is expected to fail loading (pair with a log check such as `{"log": "gold-flower not started: "}`). |
| `enabled` | `true` | `false` installs the mod disabled. With `continue_from`, explicitly toggles a carried-over mod (omit to preserve the prior test's state). |
| `remove` | `false` | `true` removes a mod carried over via `continue_from` (entry must contain only `path` and `remove`). |
| `loose` | `false` | `true` copies a folder without a `luma.json` into `mods/` as it is, the way a player installs a Dolphin texture pack (entry must contain only `path` and `loose`). |
| `folder` | Mod ID | Custom destination folder name (`a-z`, `0-9`, `-`, `.`, up to 64 characters). |

Mod binaries must already be compiled for the host platform (`lumalink test` builds them automatically). Any mod with `"loads": true` that fails to start fails the test.

## Save

Tests begin with an empty save directory, create Save File 1 through the game's normal new-file flow, select it, apply every configured item, and read each value back to verify setup (`setup-failed` if any readback mismatches).

| Item | Default | Description |
|---|---|---|
| `character` | `mario` | `mario` or `luigi`. |
| `spin` | `false` | `true` grants the spin attack and Star Pointer (as after meeting the Luma in the intro). |
| `stars` | `0` | Total Power Stars owned. |
| `grand_stars` | `0` | Grants the first `0`–`7` Grand Stars in progression order before loading the stage (updates Observatory domes and core; never lowers an existing count). Sets Observatory scenarios as follows: `3`–`4` -> scenario `2`, `5`–`6` -> scenario `3`, fewer -> `1` (or `4` immediately after the first); match `stage.scenario` accordingly. |
| `power_stars` | None | Specific Power Stars by galaxy and star index (for example, `{ "EggStarGalaxy": [1, 2] }`). Invalid galaxies or star IDs trigger `setup-failed`. |
| `flags` | None | Game event flags to enable by name (for example, `"PowerStarGet"`). |
| `values` | None | Game event integer values by name (for example, `{ "LibraryOpenNewStarCount": 0 }`). |
| `tico_seeds` | None | Star Bits fed to Hungry Lumas keyed by placement `Obj_arg7` seed ID (for example, `{ "4": 50 }`). |

## Stage

```json
"stage": { "name": "EggStarGalaxy", "scenario": 1 }
```

Nebula loads the stage through the normal galaxy entry sequence. Frame `0` begins once the scene is active, objects are spawned, no cutscene is playing, and player input is unlocked. If readiness times out, the test ends as `setup-failed` reporting the blocking condition (for example, `ready: MarioModule::isInputDisable still true`).

## Player

Applied and verified immediately after the stage becomes ready:

| Item | Description |
|---|---|
| `position` | `[x, y, z]` in game units (1 glTF meter = 100 units). |
| `at` | `"NAME#N"` (0-indexed spawn order of object `NAME`) or `"class:CLASS#N"`. Places the player 150 units above the object against its local gravity vector. |
| `form` | Power-up form: `normal`, `fire`, `ice`, `bee`, `boo`, `spring`, `flying`, `rainbow`, or `tornado`. |
| `life` | Player health (`1` up to maximum health). |

## The test clock

Frame `0` is the first frame after all setup items are verified. By default (`"time": "steps"`), the clock advances one deterministic fixed step per frame regardless of host speed. Without `stage`, frame `0` starts on the first frame of the title screen (or on the very first engine frame if `"clock": "start"` is set, for testing pre-title dialogs).

With `"time": "real"`, the simulation runs on wall-clock time paced by the display. Steps still count game frames, but runs are not frame-exact; use `"time": "real"` exclusively for pacing benchmarks.

## Steps

Every standard step specifies either `at` (frame number) or `after` (condition) and exactly one action. [Menu steps](#menu-steps) omit both. Steps sharing a frame execute in declaration order, and overlapping input steps combine their held buttons.

A step with `systems` (`windows`, `linux`, `macos`, `android`, `ios`) runs only on matching platforms—useful when menu layouts differ (for example, fewer buttons on Android's **Mods** page). Platform-filtered steps must use `at` and cannot be `end` or `picture`.

### Waiting for a condition

`after` pauses execution until a fact or log pattern matches, then runs its action on that frame:

```json
{ "after": { "fact": "mod.gold-throw.ready", "is": true }, "timeout": 600, "picture": "ready" }
{ "after": { "log": "boss defeated" }, "end": true }
```

Fact conditions accept every operator in [Fact checks](#fact-checks) except `far`. Add `"when": "next"` to match only writes occurring after the wait begins. `timeout` defaults to `600` frames; timing out fails the test and identifies the step.

### Actions

| Action | Example | Description |
|---|---|---|
| `hold` | `{"hold": ["A", "B"], "frames": 10}` | Holds Wii inputs for `frames`: `A`, `B`, `Z`, `C`, `PLUS`, `MINUS`, `ONE`, `TWO`, `HOME`, `UP`, `DOWN`, `LEFT`, `RIGHT`. |
| `stick` | `{"stick": [0, 1], "frames": 30}` | Tilts the Nunchuk stick (`-1` to `1` per axis). |
| `shake` | `{"shake": 10}` | Triggers Wii Remote shake (spin) for `N` frames. |
| `pointer` | `{"pointer": [0.5, 0.5], "frames": 30}` | Positions the Star Pointer in normalized screen coordinates (`0`–`1`). |
| `look` | `{"look": [2, 0], "frames": 45}` | Rotates mod first-person look by `[right_deg, up_deg]` per frame (`-90` to `90`, unscaled). |
| `controller` | `{"controller": {"number": 1, "plug": "xbox"}}` | Plugs in a virtual controller (`1`–`4`, `xbox`, `nintendo`, or `playstation`). Use `"unplug": true` to disconnect it, or hold inputs with `"frames"`: `"hold"` (`SOUTH`, `EAST`, `WEST`, `NORTH`, `LB`, `RB`, `LS`, `RS`, `START`, `BACK`, `HOME`, `UP`, `DOWN`, `LEFT`, `RIGHT`), `"left"` and `"right"` sticks (`[x, y]`, up positive), and `"triggers"` (`[left, right]`). A test with any `controller` or `mouse` step ignores the machine's own controllers, mouse, and keyboard, so two players can be tested anywhere. Player 2's rumble is recorded as `input.motor2`. |
| `mouse` | `{"mouse": {"at": [0.5, 0.5], "hold": ["LEFT"], "frames": 8}}` | Moves the virtual mouse (normalized screen coordinates) and holds `LEFT`, `RIGHT`, or `MIDDLE`. Connect it first with `"plug": true`; disconnect it with `"unplug": true`. |
| `key` | `{"key": "enter"}` | Sends a navigation key to Nebula's UI menus (`up`, `down`, `left`, `right`, `enter`, `esc`, `tab`, `space`, `backspace`, `home` to close the HOME Menu, or `f2`, the screenshot key). When a mod text box is focused, `enter`, `esc`, `backspace`, `left`, and `right` edit text. |
| `text` | `{"text": "Gold Mario"}` | Types `1`–`256` characters into an open text input box. |
| `settings` | `{"settings": "mods"}` | Opens Settings directly to `display`, `graphics`, `controls`, `audio`, `general`, `mods`, `system`, or `advanced`. |
| `row` | `{"row": "RUN BENCHMARK"}` | Selects a Settings row by label (prefer this over counting `down` presses when rows vary by hardware). Fails if the row is absent. |
| `picture` | `{"picture": "after-spin"}` | Captures the next presented frame to `pictures/NAME.png` (names must be unique per test). |
| `picture` with `display` | `{"picture": "map", "display": 0}` | Captures the next picture of a second screen or window a mod has opened with [`display`](services/display.md), to `pictures/NAME.png`. `0` is the first one opened. |
| `display_event` | `{"display_event": {"display": 0, "event": "mouse_down", "at": [0.5, 0.5]}}` | One pointer event of a mod's second screen or window, as the system's own pointer there. `event` is `touch_down`, `touch_move`, `touch_up`, `mouse_move`, `mouse_down`, `mouse_up`, `mouse_wheel`, `pen_hover`, `pen_down`, `pen_move` or `pen_up`; `at` is 0 to 1 across and down. `button`, `buttons`, `finger`, `pressure`, `wheel`, `eraser` and `cancelled` as the event has them. |
| `between` | `{"between": "wipe-between"}` | Captures the next picture Nebula draws between two steps of the game, to `pictures/NAME.png`. Needs a frame rate over 60 (`"GALAXY_MAX_FPS=120"` in `settings`). |
| `call` | `{"call": "MR::getPlayerPos", "signature": "Vec3f *()", "args": [], "fact": "pos"}` | Calls a game function and records the return value. See [Calling game functions](#calling-game-functions). |
| `read` | `{"read": "Mario.mVelocity", "of": "player", "type": "TVec3f", "fact": "speed"}` | Reads a field from `"player"` or `"object:NAME#N"` and records it as `fact`. Supported types: `f32`, `s32`, `u32`, `u16`, `s16`, `u8`, `bool`, `TVec3f`, `Vec3f`, `const char *`. |
| `stage` | `{"stage": {"name": "HeavensDoorGalaxy", "scenario": 1}}` | Transitions to another stage and writes `stage.ready` once loaded. |
| `new_file` | `{"new_file": 2}` | Creates and selects save slot `1`, `2`, or `3`; writes `file.created`. |
| `load_file` | `{"load_file": 2}` | Loads save slot `1`–`3`; writes `file.loaded`. |
| `copy_file` | `{"copy_file": [1, 2]}` | Copies save slot `A` to `B`; writes `file.copied`. |
| `erase_file` | `{"erase_file": 2}` | Erases save slot `1`–`3`; writes `file.erased`. |
| `take_out` | `{"take_out": "gold-throw"}` | Unloads a running mod. Waits until unloaded unless `"wait": false`. |
| `reload` | `{"reload": "gold-throw"}` | Hot-reloads a running mod's code from disk (up to 600 frames unless `"wait": false`); writes `reload.MOD-ID`. |
| `forget` | `{"forget": "gold-throw"}` | Triggers **FORGET** on a removed mod entry on the **MODS** page. |
| `wait` | `{"wait": true}` | No-op step used as a target for `after`. |
| `window` | `{"window": [960, 540]}` | Resizes the window client area to `[width, height]` pixels (`1`–`65535`). |
| `freeze` | `{"freeze": true}` | Freezes simulation state (actors, particles, camera) without displaying a menu while frames continue advancing (for multi-frame captures such as `rt-paths`). Resume with `{"freeze": false}`. |
| `camera` | `{"camera": {"eye": [x, y, z], "at": [x, y, z], "fov_y": 60}}` | Overrides the render camera (`fov_y` in `(1, 179)`, optional `"up"`, default `[0, 1, 0]`) while the game camera continues running underneath. Logs `camera.pos`/`camera.watch` one frame later, and `camera.back.pos`/`camera.back.watch` after restoring with `{"camera": false}`. Not allowed in `bare` tests. |
| `lose_device` | `{"lose_device": true}` | Simulates a GPU device reset on the next frame to verify recovery. |
| `end` | `{"end": true}` | Completes the test on this frame. |

### Menu steps

Menu steps drive Nebula's Settings UI and modal prompts semantically by text ID instead of raw key presses. They omit `at`/`after`, execute in sequence as soon as the target UI appears (including before frame `0` for startup prompts), and block subsequent steps until complete.

| Step | Example | Description |
|---|---|---|
| `menu` | `{"menu": "mods"}` | Opens Settings on `display`, `graphics`, `controls`, `audio`, `general`, `mods`, `system`, or `advanced`. |
| `select` | `{"select": {"mod": "gold-throw"}}` | Focuses a mod entry by ID or a row by text ID (`{"select": {"row": "S.CODE_MODS"}}`). |
| `press` | `{"press": "S.DETAILS"}` | Activates a button by text ID (checking the focused row, other rows, then footer buttons; waits until enabled). |
| `choose` | `{"choose": {"row": "Permission.system.clipboard", "value": "Consent.Denied"}}` | Cycles a setting row until it displays `value`. |
| `answer` | `{"answer": "yes"}` | Responds to an active modal prompt: `yes` (Enter), `no` (Escape), or `other` (third button). |
| `wait` | `{"wait": {"screen": "consent"}}` | Waits for a screen/page, row (`{"row": "S.REMOVED_MODS"}`), active button (`{"button": "S.UNBLOCK"}`), or menu dismissal (`{"closed": true}`). |
| `expect` | `{"expect": {"fact": "modscreen.gold-throw", "has": "OFF"}}` | Waits until a fact satisfies a check from [Fact checks](#fact-checks) (except `far`). |

Valid `wait.screen` targets are the eight Settings pages plus `leave`, `joy_con`, `arrange`, `keep_display`, `restart`, `download`, `mod_question`, `benchmark`, `calibration`, `capture`, `text`, `mod_offer`, `mod_install`, `import_result`, `mod_crash`, `mod_common`, `consent`, `mod_log`, `mod_page`, `importing`, `save_ask`, `save_writing`, `mod_stack`, `mod_link` and `mod_download`.

Text IDs come from the first column of `localization/NebulaText.tsv`. Built-in settings labels use `S.` followed by uppercase English words with `_` for spaces and `#` for numbers (for example, `S.REMOVED_MODS`; trailing counts like `(2)` are stripped, so `LOG (2)` is `S.LOG`). Footer buttons are `SettingsBack` and `SettingsApply`. Unknown text IDs abort the test before launch.

`limit_ms` sets the real-time wait limit in milliseconds (`4000` default, `10000` maximum) on the step or nested condition object. Timeouts fail the test and dump the active menu state.

### Calling game functions

`signature` matches the game's C++ signature (such as `bool()` or `void(s32, const char *)`). `args` supplies one value per parameter:

* Numbers and booleans (type-checked against the signature)
* Strings for `const char *`
* `[x, y, z]` for `Vec3f`/`TVec3f` (value, reference, or pointer); position parameters also accept `"object:NAME#N"` or `"class:CLASS#N"`
* `"player"`, `"object:NAME#N"`, or `"class:CLASS#N"` for object pointers

Return values are stored under `fact` (numbers, `bool`, `const char *`, `Vec3f`/`TVec3f`, `void`, or non-null boolean for other pointers). Unsupported types fail before launch. Calls support up to 16 parameters and 1,023 bytes.

## Facts

Facts are frame-stamped JSON events written line by line to `facts.jsonl` (for example, `{"frame": 120, "key": "mod.gold-throw.balls_thrown", "value": 1}`).

| Key | Emitted when |
|---|---|
| `setup.save.ITEM`, `setup.file`, `setup.stage`, `setup.player.ITEM`, `setup.language`, `setup.seed` | Each setup property is read back. |
| `setup.done` | Frame `0` begins. |
| `stage.ready` | A stage finishes loading (`{"name", "scenario", "frame"}`). |
| `mod.ID.loaded` | `true` on load, or the refusal message if rejected. |
| `guard.ID` | Mod `ID` faults. |
| `mod.ID.KEY` | Mod `ID` logs `fact KEY VALUE` with valid JSON `VALUE`. |
| Step `fact` name | A `call` or `read` step runs. |
| `import.FILE` | The import UI displays a finding for `FILE` (`{"line", "text", "code", "file", "at"}`). |
| `modlog` | The mod log renders a line (`{"mod", "file", "line", "text"}`). |
| `modscreen.ID` | The **MODS** page renders a row for `ID`. |
| `modlog.page` | The **LOG** page renders a row (`{"row", "label", "value"}` plus `"place"`). |
| `mods.device_sign` | The active microphone/camera indicator banner appears. |
| `input.motor` | Controller rumble changes (`0`–`255`, when `"device": "pad"`). |
| `file.created`, `file.loaded`, `file.copied`, `file.erased` | A save-file step completes. |

Mods emit custom facts from LumaScript using `log fact`:

```lumascript
log fact "balls_thrown" thrown
```

This writes `mod.ID.balls_thrown`. Logging a `fact ` line whose value is invalid JSON fails the test.

UI facts (`import`, `modlog`, `modscreen`) are recorded directly by the UI rendering code so assertions verify what players actually see.

## Checks

After the run exits, the harness evaluates every rule in `expect` against the recorded output files.

### Fact checks

```json
{ "fact": "KEY", "OP": VALUE, "when": "last", "frames": [100, 200] }
```

| Operator | Passes when the fact value |
|---|---|
| `is` | Equals `VALUE` (JSON equality). |
| `is_not` | Does not equal `VALUE`. |
| `less`, `at_most`, `more`, `at_least` | Satisfies numeric comparison against `VALUE`. |
| `near` | Lies within `within` distance of `VALUE` (number or `[x, y, z]`). |
| `far` | Lies farther than `beyond` from `VALUE` (number or `[x, y, z]`; not allowed in `after`). |
| `has` | Is an object containing every key/value pair in `VALUE`. |
| `exists` | Was written at least once (`VALUE: true`). |
| `absent` | Was never written (`VALUE: true`). |
| `count` | Was written exactly `VALUE` times. |
| `rises_at_most` | Numeric series grew by at most `VALUE`, measured as min(last quarter) minus min(first quarter) (minimum 6 writes, ≥3 per quarter; incompatible with `when` and `after`). |

Non-numeric / non-vector values always fail `near` and `far`.

| Modifier | Description |
|---|---|
| `when` | `last` (default), `first`, `any`, or `all` (not used with `count`). |
| `within`, `beyond` | Distance thresholds paired exclusively with `near` and `far`. |
| `frames` | Inclusive `[start, end]` frame filter. |
| `matching` | Filters writes to objects matching a `has` sub-object. |
| `field` | Extracts a nested field via dotted path (for example, `"at.x"`). |
| `systems` | Restricts evaluation to specified platforms. |
| `scope` | `"installation"` evaluates facts aggregated across all installed mods rather than only test-listed mods. |

### Log checks

| Check | Passes when |
|---|---|
| `{"log": "PATTERN"}` | Any log line matches regex `PATTERN` (add `"times": N` to require an exact match count). |
| `{"no_log": "PATTERN"}` | No log line matches regex `PATTERN`. |

### Save file checks

| Check | Passes when |
|---|---|
| `{"save_file": "RMGE/Nebula.sav", "is": "same"}` | Final file bytes match the initial file from `saves`. |
| `{"save_file": "RMGE/Nebula.sav.1", "is": "absent"}` | File does not exist in the save folder at exit. |

Paths are relative to the run's save directory and use forward slashes.

### Picture checks

| Check | Passes when |
|---|---|
| `{"picture": "NAME", "like": "refs/NAME.png", "within": {"rmse": 6.0}}` | RMSE against the reference image is at most `6.0`. |
| `{"picture": "NAME", "unlike": "refs/NAME.png", "beyond": {"rmse": 6.0}}` | RMSE against the reference image exceeds `6.0`. |
| `{"picture": "NAME", "box": [x, y, w, h], "mean_rgb": [r, g, b], "within": 12}` | Average RGB color inside `[x, y, w, h]` (scaled automatically on HiDPI displays) lies within Euclidean distance `12` of `[r, g, b]`. |

`like` and `unlike` accept an optional `"box": [x, y, w, h]` crop and `{renderer}` path substitution for per-backend references. Dimension mismatches fail the check, and missing reference files abort the test.

### Sound checks

`{"sound": [FIRST_FRAME, LAST_FRAME], "rms": [LOW, HIGH]}` passes when audio loudness over `[FIRST_FRAME, LAST_FRAME]` (in dBFS) falls within `[LOW, HIGH]`.

### Checks every test makes

Every test implicitly enforces the following invariants:

* Execution reached `end` without crashing, hanging, or timing out.
* Nebula exited cleanly with exit code `0` and produced no crash dump.
* Every mod in `mods` loaded (unless `"loads": false`).
* No mod faulted (unless listed in `faults`).
* Every setup property read back accurately.
* The exit `[loss]` summary reports zero lost draws, blank fallback textures, or audio underruns, and `run.log` has no `audio: no room for` line (notes left out of a sound).
* Every refused mod file produced a human-readable message rather than a raw code.

When `"ends": "crash"`, the harness instead requires a pre-`end` crash with a dump and non-zero exit code; when `"ends": "crash-at-stop"`, it requires reaching `end` and crashing during shutdown with a non-zero exit code. The `[loss]` invariant applies only to `"ends": "end"`.

## Results

Each test and renderer writes artifacts to `TEST/RENDERER/` inside the working directory:

| File | Contents |
|---|---|
| `result.json` | Verdict, kind, reason, detailed check results, setup metadata, frame/time totals, and host hardware info. |
| `facts.jsonl` | All recorded facts. |
| `run.log` | Full Nebula log. |
| `pictures/NAME.png` | Captured screenshots. |
| `audio.wav` | Captured audio stream. |
| `test.json` | Resolved test definition as executed. |
| `bin/`, `*.dmp` | Game binaries and minidump (retained only on crash). |

| Verdict | Meaning |
|---|---|
| `pass` | All assertions and implicit invariants passed. |
| `fail` | At least one check failed (reports the first failure and lists all checks). |
| `setup-failed` | A setup step failed verification; the test did not begin. |
| `not-run` | Required `disc` or `systems` was unavailable (non-passing). |
| `crashed` | Nebula crashed unexpectedly (names the dump and tail of `run.log`). |
| `timeout` | Reached `limit_seconds` without completing a single step. |
| `hung` | Process remained alive without completing a step for 120 seconds. |
| `not-reached` | Reached `limit_seconds` while stepping at ≥80% real-time speed (≥48 steps/s) without reaching `end`. |
| `too-slow` | Reached `limit_seconds` while stepping below 80% real-time speed; the gate retries it solo to distinguish host contention from a true failure. |
| `output-missing` | Expected screenshot or `[loss]` summary did not appear within 60 seconds after exit. |
| `no-exit-record` | Android did not report process exit status. |
| `harness-error` | Invalid `test.json` or runner failure (not a mod or game bug). |

`result.json` classifies each verdict under `"kind"`: `pass`, `fail` (game/mod defect: `fail`, `crashed`, `timeout`, `hung`, `not-reached`), `tool` (harness/setup error: `harness-error`, `setup-failed`, `output-missing`, `no-exit-record`), or `env` (environment issue: `not-run`, disconnected device, full disk, `too-slow`).

`lumalink test` prints one summary line per test/renderer and exits `0` only if every verdict is `pass`. The runner exits `3` without writing results if the host environment is locked or unresponsive.

## Further reading

* [Testing a mod](../how-tos/testing-a-mod.md)
* [lumalink test](lumalink-commands/test.md)
* [Reading the mod log](../how-tos/reading-the-mod-log.md)
