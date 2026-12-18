---
title: Files and modules
shortTitle: Files and modules
intro: How LumaScript source files, modules, `use` imports, and library mods work.
contentType: reference
---

## About files and modules

Each `.lum` file inside a mod's `source/` directory defines one LumaScript module. This page covers module naming, `use` declarations, visibility rules, and library mods.

- Source files are UTF-8 text files ending in `.lum`. A module's path is its relative path under `source/` without the `.lum` extension, using `/` separators (for example, `source/ball/fly.lum` has the module path `ball/fly`).
- `use` imports symbols from another module, service, library, or C header:

  | Form | Description |
  |---|---|
  | `use ./ball/fly` | Another module in the same mod (relative to `source/`). |
  | `use kit.actor` | A LumaKit module, or a module from any library mod (`use <mod id>.<module>`). The library must be listed under `needs` in `luma.json`. |
  | `use svc.net.local` | An SDK service, bringing its functions and events into scope. |
  | `use c "helpers.h"` | C declarations from headers in the mod's `source/` directory. |

  Game symbols are always in scope and do not require `use`. You can alias an import with `use x as y` or import specific symbols with `use x.{a, b}`.
- Declarations marked `pub` are visible to other modules that import this module; all other declarations are private to the defining file.
- The mod entry point is `main` (`source/main.lum`). Top-level `on start` handlers, hooks, and state machines in `main` apply to the mod, and top-level hooks declared in any other module are active across the mod as well (hooks are never file-private).

## Library mods

A library mod exposes reusable modules to other mods. Consumer mods import a library module with `use <mod id>.<module>` and declare the library under `needs` in `luma.json`. LumaKit is a standard library mod whose modules are imported as `use kit.<module>`.

* Declarations marked `pub` in a library module are visible to consumer mods.
* A library's `pub task` is exported across the module boundary. The caller receives a task handle, and awaiting it copies the return value into the caller's memory.
* Service calls made inside a library export execute under the library's context, and asynchronous responses are delivered back to the library.
* Function values (callbacks) passed from a consumer mod to a library execute across an isolation boundary belonging to the consumer mod. If the callback faults, the consumer mod is disabled, the call returns the zero/empty value for its return type, and the library continues running.
* `on mods.cut(name)` (with parameter untyped or `text`) runs in the library if a fault in a caller mod aborts a call into one of the library's exports while the library remains active. `name` holds the aborted export name (or `""`). Use this handler to roll back partial state changes. See [When a mod fails](../../concepts/when-a-mod-fails.md).
* `on mods.stopped(gone)` (with parameter untyped or `u64`) runs in the library when a consumer mod that called its exports stops, allowing the library to clean up resources created for that mod. To handle the `mods` service's `STOPPED` event instead, write `on mods.stopped(e: mods.StoppedEvent)`.
* A library that reads consumer data files (`kit/<module>/<name>.json`, accessed via `mods.kit_names` and `mods.kit_read`) provides its JSON schema at `code/<library id>.kit/<module>/<version>.json`. The validator checks each consumer mod's data against the schema version specified in `luma.json` under `kit`. See [luma.json](../luma-json.md).

## Further reading

* [LumaScript reference](index.md)
