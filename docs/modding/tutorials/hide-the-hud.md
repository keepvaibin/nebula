---
title: Hiding the HUD
shortTitle: Hide the HUD
intro: Hide the star, coin, and life counters along with the life meter, and add a live option to show them again.
contentType: tutorials
example: hide-the-hud
---

## Introduction

In this tutorial, you will build a mod that hides the game's HUD—the star counter, coin counter, life counter, and life meter—during gameplay. You will also add a toggle option to the **Mods** page so players can show or hide the HUD at any time without restarting the game.

You will learn how to:

* Declare a toggle option in `luma.json` and read it in LumaScript.
* Guard game function calls with `holds("stage")` and `holds("player")`.
* Intercept and cancel a game function using `hook before` and `skip`.
* Respond immediately to option changes with `on option`.

## Prerequisites

* Nebula, installed with Nebula Setup.
* LumaLink installed and available on your `PATH`. For more information, see [Installing LumaLink](../get-started/installing-lumalink.md).
* Completion of the [Quickstart for Nebula mods](../get-started/quickstart.md) is recommended.

## Step 1: Create the mod and add a toggle option

Create the mod folder and register a boolean option named `hide`:

```sh
lumalink new hide-the-hud --id hide-the-hud --name "Hide the HUD" --summary "Takes the counters and the life meter off the screen." --author YOUR-NAME
lumalink add option hide hide-the-hud --kind toggle --default true --name "Hide the HUD"
```

Replace `YOUR-NAME` with your name or handle. The second command adds a **Hide the HUD** toggle to the mod's entry on the **Mods** page, enabled (`true`) by default.

## Step 2: Hide the HUD when a level loads

When Mario enters a stage, the game activates the default HUD layout. Start by writing a script that hides the HUD on the first frame it appears.

Create `hide-the-hud/source/main.lum` with this initial version:

```lumascript
option hide: bool

// The game shows the HUD when a level starts. Put it away on the first frame it is up.
on frame {
    if hide and holds("stage") and MR::isExistSceneObj(SceneObj_GameSceneLayoutHolder as i32) and MR::isActiveDefaultGameLayout() {
        MR::deactivateDefaultGameLayout()
    }
}
```

Here is why each check in the `if` condition matters:

* `option hide: bool` binds the `hide` option from `luma.json` so you can read it like a boolean variable.
* `on frame` runs every frame, including on menus and loading screens where no stage is loaded.
* `holds("stage")` verifies that a stage is active. Because the HUD functions require an active stage, LumaLink rejects unguarded calls to them at build time (diagnostic `S0154`).
* `MR::isExistSceneObj(SceneObj_GameSceneLayoutHolder as i32)` confirms that the layout holder exists before querying `MR::isActiveDefaultGameLayout()`.
* `MR::deactivateDefaultGameLayout()` hides all default HUD counters and the life meter.

## Step 3: Block cutscene restores and handle live toggles

The script from Step 2 hides the HUD when a level loads, but two edge cases remain:

1. After every cutscene, the game calls `GameSceneLayoutHolder::activateDefaultGameLayout()` to bring the HUD back, causing a brief one-frame flash before `on frame` hides it again.
2. When a player turns **Hide the HUD** off on the **Mods** page mid-level, nothing brings the HUD back on screen.

Update `hide-the-hud/source/main.lum` to handle both cases:

```lumascript
option hide: bool

// The game shows the HUD when a level starts. Put it away on the first frame it is up.
on frame {
    if hide and holds("stage") and MR::isExistSceneObj(SceneObj_GameSceneLayoutHolder as i32) and MR::isActiveDefaultGameLayout() {
        MR::deactivateDefaultGameLayout()
    }
}

// The game brings the HUD back after each cutscene through this function.
hook before GameSceneLayoutHolder::activateDefaultGameLayout() {
    if hide {
        skip
    }
}

// The option turned off during play: the HUD comes back at once.
on option hide {
    if not hide and holds("player") and MR::isExistSceneObj(SceneObj_GameSceneLayoutHolder as i32) and not MR::isDemoActive() {
        MR::activateDefaultGameLayout()
    }
}
```

Here is how the two new blocks work:

* `hook before GameSceneLayoutHolder::activateDefaultGameLayout()` intercepts every call that attempts to show the HUD. When `hide` is `true`, `skip` cancels the call before the HUD can appear.
* `on option hide` runs whenever the player changes the **Hide the HUD** toggle. Because players can open **Mods** from anywhere—including the title screen—the handler checks `holds("player")` and `not MR::isDemoActive()` before calling `MR::activateDefaultGameLayout()`.

> [!TIP]
> Checking `not MR::isDemoActive()` prevents the HUD from popping up in the middle of a cutscene if the player flips the option off while a cutscene is playing.

## Step 4: Build and validate the mod

Build the mod and verify there are no diagnostics or missing proofs:

```sh
lumalink build hide-the-hud
lumalink check hide-the-hud
```

Confirm that the last line of `lumalink check` prints:

```text
Errors: 0
```

## Step 5: Run the automated tests

The finished mod includes two automated tests:

| Test | Option state | What it verifies |
|---|---|---|
| `tests/hidden` | `hide = true` | Enters Good Egg Galaxy, checks that `MR::isActiveDefaultGameLayout()` returns `false`, and captures a screenshot confirming the corners show the sky instead of the HUD. |
| `tests/shown` | `hide = false` | Enters Good Egg Galaxy with the option disabled and confirms that the HUD and life meter are drawn. |

Copy the `tests/` folder from the finished mod into `hide-the-hud/`, then run:

```sh
lumalink test hide-the-hud
```

Confirm that both tests report `pass`.

## Step 6: Pack and play the mod

1. Pack the mod into a `.luma` archive:

   ```sh
   lumalink pack hide-the-hud
   ```

1. Drag the `.luma` file onto the Nebula window and enable **Hide the HUD** on the **Mods** page.
1. Enter any galaxy. Confirm that the star, coin, and life counters and the life meter are hidden.
1. Open the **Mods** page while still in the level, turn **Hide the HUD** off, and return to the game. Confirm that the HUD reappears immediately without restarting.

## Quick check

Why does `source/main.lum` check `holds("stage")` inside `on frame`?

- **A.** To skip frames when the game is running below 60 FPS.
- **B.** Because `on frame` runs even outside levels, and LumaLink requires proof that a stage is loaded before allowing stage-only game functions (`S0154`).
- **C.** Because `option hide` can only be read inside a stage.

<details><summary>Check your answer</summary>

**Answer: B.** `on frame` executes on menus and loading screens as well as in levels. Calling stage-dependent functions like `MR::deactivateDefaultGameLayout()` without guarding them with `holds("stage")` triggers compiler error `S0154`.

</details>

### Try it yourself

Open `hide-the-hud/luma.json` and change the `hide` option's `"default"` from `true` to `false`, then run `lumalink check hide-the-hud`. Now the HUD starts visible by default and only disappears when the player enables the toggle.

## Next steps

* [Adding a new character to talk to](a-new-npc.md)
* [Hooks](../reference/lumascript/hooks.md)
* [Lifecycle, options, frames and content](../reference/lumascript/lifecycle.md)
