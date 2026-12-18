---
title: Reading the mod log
shortTitle: Read the mod log
intro: Diagnose mod startup failures, runtime errors, and load-order warnings using in-game notices, the mod log screen, and the game log file.
contentType: how-tos
---

## About the mod log

Nebula maintains a per-session mod log recording every validation, preparation, and runtime diagnostic. Each entry identifies the mod, describes the issue in the player's language, and points to a source file and line or a game function.

Entries have two severity levels:

* **Error:** Something the mod intended failed—for example, Nebula rejected or disabled the mod, substituted a placeholder for a missing asset, or skipped an invalid call.
* **Note:** No functionality broke, but the event is worth knowing—for example, two mods modified the same file and load order decided the winner.

Nebula tags every entry with one of six origins:

| Origin | Label in the mod log |
| --- | --- |
| Mod validation | `"Found when checking the mod"` |
| Code initialization | `"Found when starting the mod's code"` |
| Asset cooking/preparation | `"Found when preparing the mod's files"` |
| Mod code or a service call | `"Reported by the mod's code"` |
| Runtime gameplay check | `"Found while playing"` |
| Fault guard recovery | `"The mod's code failed and was stopped"` |

## In-game notices

When a new error occurs during gameplay, Nebula displays a single-line notice in the bottom-left corner for 6 seconds showing the mod ID and summary. Up to three notices appear simultaneously without pausing the game or capturing input.

Startup diagnostics do not appear individually; instead, Nebula displays a single summary count when the title screen loads.

## Viewing the mod log in Nebula

1. Open **Settings** and select **Mods**.
1. Select **Log**, then **Open** to view entries grouped by mod.
1. Highlight an entry to see its origin, diagnostic code, and summary at the bottom of the screen.
1. Press <kbd>A</kbd> or <kbd>Space</kbd> to expand the full entry (useful for long diagnostics such as candidate game function signatures).

You can also view a single mod's entries directly below its options on its detail screen in **Mods**.

Repeated entries collapse with a counter (such as `"×12"`). Nebula retains up to 256 entries per mod per session; if a mod exceeds that limit, the final line reports how many entries were dropped.

## Reading the game log file

Nebula mirrors every mod log entry in English to the main game log alongside engine diagnostics. Output from your mod's `log` statements also appears there prefixed with `[mod MOD-ID] TEXT`.

* **Windows (launched from Start menu):** Written to `logs\latest.log` inside Nebula's settings directory, with the prior session saved as `logs\previous.log`.
* **Launched from a terminal:** Printed directly to the terminal output.
* **Automated tests:** Saved as `run.log` inside each test run's output directory. See [Testing a mod](testing-a-mod.md).

## Writing to the log from LumaScript

Use `log` to write diagnostic lines to the game log:

```lumascript
on start {
    log "started"
}
```

Use `log fact NAME VALUE` to record structured values that automated tests can assert against. For more information, see [Testing a mod](testing-a-mod.md).

## Looking up validator codes

Validation diagnostics include a code such as `L505`. Run `lumalink explain` to read the detailed explanation and fix guidance:

```shell
lumalink explain L505
```

For the full reference of diagnostic codes, see [Validator rules](../reference/validator-rules.md).

## Further reading

* [When a mod fails](../concepts/when-a-mod-fails.md)
* [How Nebula loads mods](../concepts/how-nebula-loads-mods.md)
