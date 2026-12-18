---
title: Sharing code between mods
shortTitle: Sharing code
intro: Build a reusable library mod that exports public LumaScript functions, and call them from a dependent mod.
contentType: tutorials
example: sharing-code
---

## Introduction

In this tutorial, you will build two mods that work together:

* **Tally** (`tally`): A library mod that makes no changes to the game on its own, but exports reusable helper functions for formatting counts and tracking maximum values.
* **Jump Tally** (`jump-tally`): A gameplay mod that depends on Tally and uses its `count` helper to log Mario's jumps in natural language (`"1 jump"`, `"2 jumps"`).

LumaKit uses this exact same mechanism—every `use kit.<module>` statement imports a module from the LumaKit library mod.

You will learn how to:

* Create a library mod from the `library` template and export functions with `pub fn`.
* Declare a versioned mod dependency with `lumalink add need` and import it with `use`.
* Build dependent mods in the right order using generated `.lumi` interface files.
* Run automated tests that load both a library mod and its consumer.

## Prerequisites

* Nebula, installed with Nebula Setup.
* LumaLink installed and available on your `PATH`. For more information, see [Installing LumaLink](../get-started/installing-lumalink.md).
* Completion of [Hiding the HUD](hide-the-hud.md) is recommended.

## Step 1: Create the library mod

Place both mods inside the same parent directory so LumaLink can discover the library next to any mod that depends on it. Create the workspace folder and scaffold `tally` using the `library` template:

```sh
mkdir sharing-code
cd sharing-code
lumalink new tally --id tally --name "Tally" --summary "Words for counts, for other mods to use." --author YOUR-NAME --template library
```

Replace `YOUR-NAME` with your name or handle.

The `library` template sets `"library": true` in `tally/luma.json`. Nebula activates a library mod only while at least one enabled mod lists it in `needs`, so installing Tally by itself does not affect the game.

## Step 2: Export public functions from Tally

Replace the starter code in `tally/source/tools.lum` with:

```lumascript
// "1 jump", "2 jumps": the count, then the word that fits it.
pub fn count(n: i64, one: text, many: text) -> text {
    if n == 1 {
        return "{n} {one}"
    }
    return "{n} {many}"
}

// The larger of two counts, for a mod that keeps a best.
pub fn best(a: i64, b: i64) -> i64 {
    if a > b {
        return a
    }
    return b
}
```

Here is how visibility and module naming work:

* `pub fn` exports a function to dependent mods. Functions without `pub` remain private to the library.
* A module's name comes from its filename (`tools.lum` becomes `tools`). Dependent mods import it as `<library-id>.<module>`—here, `tally.tools`.

Build the library now:

```sh
lumalink build tally
```

Along with the compiled binary, LumaLink writes `tally/code/tally.lumi`, an interface descriptor listing every `pub` declaration so downstream mods can type-check calls against Tally.

## Step 3: Create the dependent mod

Create `jump-tally` beside `tally` and add Tally as a versioned dependency:

```sh
lumalink new jump-tally --id jump-tally --name "Jump Tally" --summary "Logs Mario's jumps in words, with the Tally library." --author YOUR-NAME
lumalink add need tally jump-tally --version ">=0.1.0"
```

The `--version ">=0.1.0"` constraint accepts Tally `0.1.0` or newer. The key manifest fields in `jump-tally/luma.json` look like this:

<!-- sample file: luma.json -->
```json
{
  "format": "1.0",
  "id": "jump-tally",
  "version": "0.1.0",
  "name": "Jump Tally",
  "summary": "Logs Mario's jumps in words, with the Tally library.",
  "authors": ["YOUR-NAME"],
  "needs": [{ "id": "tally", "version": ">=0.1.0" }]
}
```

## Step 4: Call Tally from `jump-tally`

Create `jump-tally/source/main.lum`:

```lumascript
use tally.tools

var jumps: i64 = 0

hook before Mario::tryJump() {
    jumps += 1
    let said = tools.count(jumps, "jump", "jumps")
    log "so far: {said}"
}
```

* `use tally.tools` imports the `tools` module from the `tally` library, binding it locally as `tools`.
* `tools.count(jumps, "jump", "jumps")` calls into Tally with full compile-time type checking against `tally/code/tally.lumi`.

## Step 5: Build and validate both mods

Always build the library before building any mod that imports it:

```sh
lumalink build tally
lumalink build jump-tally
lumalink check jump-tally
```

Confirm that `lumalink check jump-tally` ends with `Errors: 0`.

> [!NOTE]
> LumaLink resolves each entry in `needs` first by looking for a sibling folder matching the dependency's ID (such as `../tally`), and then by checking installed mods in Nebula. Whenever you modify Tally's `pub` API, rebuild `tally` before rebuilding `jump-tally`.

## Step 6: Run the automated test

The finished mod includes `jump-tally/tests/jumps`, which installs Tally first and Jump Tally second, enters Good Egg Galaxy, performs two jumps, and verifies that the mod log contains `so far: 1 jump` and `so far: 2 jumps`. Its `test.json` loads both mods via relative paths:

```json
"mods": ["../../../tally", "../.."]
```

Copy the `tests/` folder from the finished mod into `jump-tally/`, then run:

```sh
lumalink test jump-tally
```

Confirm that `tests/jumps` reports `pass`.

## Step 7: Pack and distribute both mods

Package each mod into its own `.luma` file:

```sh
lumalink pack tally
lumalink pack jump-tally
```

Players need both `.luma` files installed. If a required dependency is missing or disabled, Nebula keeps `jump-tally` disabled and explains which dependency is missing on the **Mods** page.

> [!TIP]
> To distribute both mods together as a single download, bundle them into a modpack. See [Packing and sharing a mod](../how-tos/packing-and-sharing-a-mod.md#packing-a-modpack).

## Troubleshooting

* **`use tally.tools`: there is no such module**: LumaLink could not locate a built `tally` library. Verify that the sibling directory is named `tally` beside `jump-tally` and run `lumalink build tally` first.
* **`count` is not in the module `tally.tools`**: The function name is misspelled or missing the `pub` keyword in `tally/source/tools.lum`. Fix the declaration and rebuild `tally`.

## Quick check

What file does `lumalink build tally` generate so `jump-tally` can type-check calls to `tools.count`?

- **A.** `tally/source/tools.h`
- **B.** `tally/code/tally.lumi`
- **C.** `jump-tally/luma.lock`

<details><summary>Check your answer</summary>

**Answer: B.** Building a library mod writes `code/<id>.lumi`, which records the library's exported `pub` declarations for downstream mods to check against at compile time.

</details>

### Try it yourself

Track the highest number of jumps reached in a single stage inside `jump-tally/source/main.lum` using `tools.best`, and log the updated best whenever Mario jumps.

## Next steps

* [Modules and library mods](../reference/lumascript/modules.md)
* [About LumaKit](../concepts/lumakit.md)
* [Making a game mode: Balloon World](balloon-world.md)
