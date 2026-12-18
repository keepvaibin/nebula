---
title: Services, events and LumaKit
shortTitle: Services and LumaKit
intro: Importing SDK services, handling permissions and asynchronous events, and using LumaKit modules in LumaScript.
contentType: reference
---

## Using a service

Import an SDK service at the top of a module with `use svc.<name>`. By default, the service is referenced by the final segment of its name, or by an alias specified with `as`:

```lumascript
use svc.time
use svc.save.game            // called as game.
use svc.net.local as lan     // called as lan.
```

If a required service is unavailable in the running version of Nebula or on the current platform, Nebula refuses to load the mod and reports the missing service.

## Optional services

Use `use optional svc.<name>` when a service may be absent on some platforms or denied by the player. The binding evaluates to `none` when unavailable and must be guarded before calling any function on it—using `if x != none`, `guard x != none else { return }`, or `if x == none { return }`. Calling an unguarded optional service is a compile error.

## Permissions

Every permission required by a service must be declared in `luma.json`. Importing a service without declaring its required permission fails compilation and names the missing permission. See [Permissions](../../concepts/permissions.md).

Certain individual functions require an additional permission beyond their service's baseline—for example, `inspect.set_grand_stars` requires `inspect.progress` outside Dev Mode. Calling such a function without declaring that permission emits build note [S0164](build-codes.md): compilation succeeds, but Nebula rejects the call at runtime.

## Events and waiting

Asynchronous service operations deliver their results as events at the beginning of a frame. Handle them by passing a callback closure or by awaiting the returned handle inside a `task`:

```lumascript
use svc.fs

task load_best() -> u64 {
    if let data = wait fs.read("best.bin") {
        return data.read_u64(0, big: false)
    }
    return 0
}
```

Mod-wide service lifecycle callbacks are declared with `on` rather than called directly—for example, `on frame` and `on step` register handlers for `time`'s frame and step events. See [Lifecycle, options, frames and content](lifecycle.md) and [Tasks](tasks.md).

## Library mods

Service calls made within a library mod's exported functions and the tasks they spawn belong to the library mod's context, so asynchronous responses are delivered back to the library.

## LumaKit

LumaKit modules are standard modules provided by the `lumakit` library mod (for example, `use kit.player.form`). They use the same import and compilation rules as any other library mod.

## Further reading

* [Calling services](../services/calling-services.md)
* [Services reference](../services/index.md)
* [LumaKit reference](../lumakit/index.md)
