---
title: Sharing code between mods
shortTitle: Sharing code
intro: Write a library mod with functions for other mods, and a mod that uses it.
contentType: tutorials
example: sharing-code
---

## Introduction

In this tutorial, you make two mods. The first, Tally, is a library: it adds nothing to the game by itself, and gives functions to other mods. The second, Jump Tally, uses one of them to write Mario's jumps in words: "1 jump", "2 jumps".

LumaKit works the same way. Every `use kit.<module>` line uses a library mod.

You learn how to:

* Make a library mod and give its functions to other mods with `pub`.
* Use another mod's functions with `needs` and `use`.
* Build two mods that depend on each other.
* Test a mod together with the library it needs.

## Prerequisites

* Nebula, installed with Nebula Setup.
* LumaLink. For more information, see [Installing LumaLink](../get-started/installing-lumalink.md).
* We recommend that you complete [Hiding the HUD](hide-the-hud.md) first.

## Making the library

Make both mods in the same folder, so that LumaLink finds the library beside the mod that uses it. Start the library from LumaLink's library template:

```sh
mkdir sharing-code
cd sharing-code
lumalink new tally --id tally --name "Tally" --summary "Words for counts, for other mods to use." --author YOUR-NAME --template library
```

The template sets `"library": true` in `tally/luma.json`. A library runs only while a mod that is on needs it, so a player who installs Tally alone sees no change in the game.

The template's code is in `tally/source/tools.lum`. Replace it with:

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

`pub` makes a function visible to the mods that use the module. A function without it stays private to the library.

The module's name is its file's name, `tools`. Another mod uses it as `tally.tools`: the library's id, then the module.

Build the library:

```sh
lumalink build tally
```

Besides the code, the build writes `tally/code/tally.lumi`. It describes the library's `pub` functions, and LumaLink reads it when it builds a mod that uses them.

## Making the mod that uses it

Create the second mod beside the first, and add Tally to its needs:

```sh
lumalink new jump-tally --id jump-tally --name "Jump Tally" --summary "Logs Mario's jumps in words, with the Tally library." --author YOUR-NAME
lumalink add need tally jump-tally --version ">=0.1.0"
```

`--version ">=0.1.0"` says which versions of Tally the mod works with: 0.1.0 or newer. These are the parts of `jump-tally/luma.json` that matter here:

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

* `use tally.tools` brings in the library's module. After it, the module is called by its last part, `tools`.
* `tools.count(...)` runs Tally's code. It is called like a function of your own mod, and LumaLink checks its arguments against the library's `pub fn` the same way.

## Building and checking the mods

Build the library first, then the mod that uses it:

```sh
lumalink build tally
lumalink build jump-tally
lumalink check jump-tally
```

The last line of the `check` output is `Errors: 0`.

LumaLink looks for a needed mod in a folder named after its id beside the mod, then in the installed game's mods. When you change the library, build it again before you build the mods that use it.

## Testing the mods

The finished mod includes one test, `jump-tally/tests/jumps`. It installs both mods, Tally first, enters Good Egg Galaxy and jumps twice. It passes when the mod log has `so far: 1 jump` and `so far: 2 jumps`. Its `mods` list names both folders:

```json
"mods": ["../../../tally", "../.."]
```

To run the test, copy the `tests` folder from the finished mod into `jump-tally`, then run:

```sh
lumalink test jump-tally
```

## Sharing the mods

Pack each mod:

```sh
lumalink pack tally
lumalink pack jump-tally
```

Players need both files. A mod whose needs are missing or off stays off, and the **Mods** page gives the reason. To hand players one file with both mods in it, pack a modpack. For more information, see [Packing and sharing a mod](../how-tos/packing-and-sharing-a-mod.md#packing-a-modpack).

## Troubleshooting

* **`use tally.tools`: there is no such module**: LumaLink found no built Tally. Check that the folder is named `tally` and sits beside `jump-tally`, and build Tally first.
* **`count` is not in the module `tally.tools`**: the function is missing, misspelled, or not marked `pub`. Build the library again after you fix it.

## Next steps

* [Modules and library mods](../reference/lumascript/modules.md)
* [About LumaKit](../concepts/lumakit.md)
* [Making a game mode: Balloon World](balloon-world.md)
