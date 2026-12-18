---
title: Making a small tweak
shortTitle: A small tweak
intro: Override a named game constant so Mario starts every level with six health instead of three.
contentType: tutorials
example: a-small-tweak
---

## Introduction

In this tutorial, you will build a minimal code mod that changes a single constant in the game: Mario's starting health. When the mod starts, it raises Mario's health and life meter capacity from 3 to 6. When you disable or remove the mod, Nebula automatically restores the original value.

This is the smallest type of Nebula code mod. It requires no content assets and no LumaKit dependencies.

You will learn how to:

* Scaffold a new mod folder with `lumalink new`.
* Override a named game constant in `on start` with `set_number`.
* Build, validate, and run automated tests against your mod.
* Pack a `.luma` file and verify it in Nebula.

## Prerequisites

* Nebula, installed with Nebula Setup.
* LumaLink installed and available on your `PATH`. For more information, see [Installing LumaLink](../get-started/installing-lumalink.md).

## Step 1: Create the mod project

Create a new mod folder named `six-health` with its manifest metadata:

```sh
lumalink new six-health --id six-health --name "Six Health" --summary "Mario starts each level with six health." --author YOUR-NAME
```

Replace `YOUR-NAME` with your name or handle. LumaLink creates the `six-health/` directory containing `luma.json` and a starter `source/` folder.

## Step 2: Override Mario's starting health

Open or create `six-health/source/main.lum` and add the following code:

```lumascript
on start {
    set_number("Game/System/GameRules.cpp#cPlayerHealth", 6)
}
```

Here is what this script does:

* `on start` runs once when the mod loads.
* `set_number` updates a named game constant. The string identifier combines the defining source path (`Game/System/GameRules.cpp`), `#`, and the constant name (`cPlayerHealth`).
* `cPlayerHealth` controls both Mario's starting health when entering a level and the maximum size of his life meter.

> [!NOTE]
> Nebula records the original value of every constant before applying your override. When the mod stops or is removed, Nebula restores `cPlayerHealth` to `3` automatically—you do not need to write cleanup code in `on stop`.

## Step 3: Build and validate the mod

Compile the mod and run LumaLink's validator:

```sh
lumalink build six-health
lumalink check six-health
```

Confirm that the last line of `lumalink check` prints:

```text
Errors: 0
```

> [!WARNING]
> If you misspell a constant name, `lumalink build` still compiles the string, but the mod refuses to start in Nebula and logs the missing constant name in the mod log.

## Step 4: Run the automated tests

The downloadable finished mod includes two automated tests in its `tests/` folder:

| Test | What it verifies |
|---|---|
| `tests/six` | Enters Good Egg Galaxy, reads `MarioActor.mHealth` and `mMaxHealth`, and captures a screenshot. Passes when both values are `6` and the life meter displays the six-health color. |
| `tests/taken-out` | Reads `6`, unloads the mod while the game is running, re-enters Good Egg Galaxy, and reads `3`. Passes when the mod log confirms that the overridden numbers were restored. |

To run the tests against your project, copy the `tests/` folder from the finished mod into `six-health/`, then run:

```sh
lumalink test six-health
```

Each test launches Nebula hidden and muted, runs its checks, and prints `pass` or `fail` along with the path to its run folder.

## Step 5: Pack and play the mod

1. Package the mod into a distributable `.luma` archive:

   ```sh
   lumalink pack six-health
   ```

   LumaLink writes the `.luma` file beside the `six-health/` folder.

1. Drag the `.luma` file onto the Nebula window, open the **Mods** page, and enable **Six Health**.
1. Enter any galaxy. Confirm that Mario's life meter displays **6** health wedges.
1. Return to the **Mods** page, disable **Six Health**, and re-enter a galaxy. Confirm that Mario's starting health returns to **3**.

## Quick check

What happens to `cPlayerHealth` if a player disables **Six Health** while the game is running?

- **A.** It stays at `6` until the player restarts Nebula.
- **B.** Nebula restores `cPlayerHealth` to `3` automatically when the mod stops.
- **C.** The mod crashes unless you manually call `set_number` in an `on stop` block.

<details><summary>Check your answer</summary>

**Answer: B.** Nebula records the original value before `set_number` modifies it and automatically restores that value whenever the mod is disabled or removed.

</details>

### Try it yourself

Change the override from `6` to `1` for a one-hit challenge mode, rebuild with `lumalink build six-health`, and re-run `lumalink pack six-health` to verify that Mario starts every level with a single health wedge.

## Next steps

* [Hiding the HUD](hide-the-hud.md)
* [About LumaScript](../concepts/lumascript.md)
* [Testing a mod](../how-tos/testing-a-mod.md)
