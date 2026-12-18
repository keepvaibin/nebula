---
title: LumaCore C API
shortTitle: LumaCore C API
intro: Reference for the LumaCore C ABI and function table used by native mods to bind game symbols, install hooks, inspect fields, define classes, and access services.
contentType: reference
---

## About the LumaCore C API

Native C and C++ mods include `native/include/luma.h`. At load time, Nebula passes a `LumaCore` function table that your mod uses to look up and hook game functions, inspect struct layouts, register custom actor and gravity classes, persist state across hot reloads, and call host services. Compiled LumaScript mods target the exact same ABI. For a practical walkthrough, see [Writing code in C](../how-tos/writing-code-in-c.md).

> [!NOTE]
> Native mod entry libraries do not link against system or game libraries. Instead, they export a single `luma_mod` symbol (via `LUMA_MOD`) listing required game symbols by name and exact signature. Nebula resolves every slot before executing your mod's `start` callback. Any unresolved non-optional symbol prevents the mod from loading and names the missing symbol on the **Mods** page; slots flagged with `LUMA_OPTIONAL` remain null.

## Constants

| Name | Value | Description |
|---|---|---|
| `LUMA_API` | `1` | ABI layout version. Sized structs (`size` field) only grow by appending fields, and both sides read only the common prefix. Unsized structs (`LumaFunction`, `LumaCall`, `LumaImport`, `LumaExport`, `LumaOverride`, `LumaTable`), enum values, and `LumaCore` field order remain stable for all `api == 1` mods. |
| `LUMA_OPTIONAL` | `1` | Import flag allowing an unresolved symbol to remain null instead of failing load. |
| `LUMA_MAKE_DEAD` | `1` | Flag for `make`: spawns actors in the dead state (`makeActorDead`) until activated. |
| `LUMA_REPORT_OUT_OF_MEMORY` | `1` | Report code for `Hook.OutOfMemory` (`args[0]` holds requested size); `luma.h`'s `operator new` traps so the fault guard disables only the mod. |
| `LUMA_EXPORT` | `__declspec(dllexport)` | Export attribute on Windows. |
| `LUMA_EXPORT` | `__attribute__((visibility("default")))` | Export attribute on non-Windows targets. |
| `LUMA_C_EXTERN` | `extern "C"` | C linkage macro in C++. |
| `LUMA_C_EXTERN` | `extern` | Linkage macro in C. |
| `LUMA_OWN` | `__attribute__((visibility("hidden")))` | Internal hidden visibility macro for mod-local runtime helpers. |
| `LUMA_ZERO_NAME` | `__bzero` | Zero-fill symbol name on Apple targets. |
| `LUMA_ZERO_NAME` | `bzero` | Zero-fill symbol name on other POSIX targets. |
| `LUMA_ZERO` | `\` | Internal macro defining zero-fill helper. |
| `LUMA_MEMORY` | `\` | Internal macro providing freestanding `memcpy`/`memset`. |
| `LUMA_STACK_PROBE` | `\` | Internal macro providing Windows stack-probe helpers (`__chkstk`). |
| `LUMA_CTORS` | `\` | Internal macro managing custom global constructor/destructor sections. |
| `LUMA_LIFE` | `\` | Internal macro wiring `begin`/`finish` lifecycle hooks. |
| `LUMA_RUNTIME` | `\` | Internal macro combining freestanding runtime helpers. |
| `LUMA_NEW` | `\` | Internal macro routing C++ `new`/`delete` through `LumaCore.alloc`/`free`. Off Windows, `luma_mod.map` exports only `luma_mod` and `-Bsymbolic` binds internal calls locally. |

## Types

| Name | Declaration | Description |
|---|---|---|
| `LumaHook` | `typedef int32_t (*LumaHook)(LumaCall* call, void* user);` | Callback signature for function hooks and class method overrides. |
| `LumaCtor` | `typedef void (*LumaCtor)(void);` | Global constructor/destructor function pointer. Because mod libraries run without OS CRT initialization, `luma.h` invokes global constructors inside `begin` (after `LumaCore` is bound) and runs `atexit`/`__cxa_atexit` callbacks in reverse order followed by static terminators inside `finish`: on Windows via `.CRT$XCA`–`.CRT$XCZ` and `.CRT$XTA`–`.CRT$XTZ`; on Linux/Android via `luma_ctors`/`luma_dtors` sections placed by `luma_ctors.ld` with `-fno-use-init-array`; on Apple via `__DATA,luma_ctors` and `__DATA,luma_dtors` (`S_REGULAR`) rewritten by `macho_ctors.py`. Constructors run in ascending priority order (101 first) and terminators in reverse. |

## Enumerations

### Hook kinds

| Name | Description |
|---|---|
| `LUMA_BEFORE = 0` | Runs before the target function. Return non-zero to skip the original function (populate `call->result` first if non-void). |
| `LUMA_AFTER = 1` | Runs after the target function (most recently added runs first); may inspect or modify `call->result`. |
| `LUMA_WRAP = 2` | Wraps the target function; call `core->proceed(call)` to invoke remaining wrappers and the original function. |
| `LUMA_REPLACE = 3` | Exclusive wrapper; only one enabled mod can replace a given function (a second mod fails with a conflict). |

### Import kinds

| Name | Description |
|---|---|
| `LUMA_IMPORT_FUNCTION = 0` | Game function. Slot type: `const LumaFunction**`. |
| `LUMA_IMPORT_FIELD = 1` | Field offset (`"Type.field"`, including inherited fields and anonymous nested members such as `"StarPiece.mFlags.isGettable"`; chain two imports for named nested structs). `signature` is the field type (`"f32"`), or `"<type> : <width>"` for bit-fields (slot receives bit position for `LUMA_BITS_GET`/`LUMA_BITS_SET`). Slot type: `int32_t*`. |
| `LUMA_IMPORT_SIZE = 2` | Record size in bytes (`"Class"`, `"Vec3<f32>"`). Slot type: `int32_t*`. |
| `LUMA_IMPORT_CLASS = 3` | Class ID for `is_a`/`as_class`. Slot type: `int32_t*`. |
| `LUMA_IMPORT_HOOK = 4` | Installs `hook` (`hook_kind`, `user`) on function `name` matching `signature`. |
| `LUMA_IMPORT_SERVICE = 5` | Host service: `name`, `signature` as `"major.minor"`. Slot type: `const void**`. |
| `LUMA_IMPORT_MOD_FUNCTION = 6` | Exported function from a library mod listed in `needs`: `name` is `"<mod id>/<export name>"`, `signature` is `"lumi1:<16 hex digits>"` (see [The compiled form](lumascript/compiled-form.md)). Slot type: `const void**`. |
| `LUMA_IMPORT_GLOBAL = 7` | Qualified game global variable (types 1.2, e.g. `"SoundEngine::sEngine"`), `signature` is its type. Slot type: `void**` (or `const void**` for const globals). |
| `LUMA_IMPORT_METHOD = 8` | Virtual method dispatcher (`"DeclaringClass::method"`), same signature format as kind `0`. Slot type: `const LumaFunction**`. |

## Structures

### `LumaFunction`

Descriptor for a callable game function. Calling `invoke(args, result)` executes the function with active hooks: `args[0]` is `this` (or null for free/static functions), `args[1..]` point to each argument value, and `result` receives the return value. For reference parameters (`const Vec3f &`), `args[n]` is the referenced object's address; for pointer parameters, `args[n]` points to the pointer variable.

Some game functions assume global singletons or scene objects exist (`UserFile`, `CometScheduler`, `MarioActor`, etc., tracked in `luma_functions.json` under `needs`). When a mod calls `invoke` while a required dependency is absent (such as during boot or on the title screen), LumaCore skips execution, initializes `result` to an empty default (zero, null, default-constructed record, or zeroed storage; never a null reference), and logs `Call.NotNow` (code `8`) once per function/dependency pair. Direct calls made by the game itself are not intercepted.

| Field | Description |
|---|---|
| `const char* name` | Qualified name (`"Kuribo::exeWander"`) or file-static name (`"Game/Enemy/Kuribo.cpp#name"`). |
| `const char* signature` | C++ signature (`"void(f32, const Vec3f &)"`). |
| `void (*invoke)(void** args, void* result)` | Invocation thunk. |
| `unsigned char* hooked` | Internal hook state pointer (null for virtual method dispatchers). |

### `LumaCall`

Invocation context passed to a `LumaHook`.

| Field | Description |
|---|---|
| `const LumaFunction* function` | Target function descriptor. |
| `void** args` | Argument pointer array matching `LumaFunction::invoke`; hooks may mutate target values. Copy any `const char*` marked `in` if you retain it past the call. |
| `void* result` | Return-value storage (null for constructors/destructors). Pre-initialized to zero/default until written by a hook or the original function. |
| `uint32_t next` | Internal kernel state. |
| `uint32_t ran` | Internal kernel state tracking whether the target executed and wrap depth. |
| `const void* chain` | Internal kernel state holding the snapshot hook chain for this invocation. |

### `LumaImport`

Single entry in a mod's static import table.

| Field | Description |
|---|---|
| `uint32_t kind` | One of `LUMA_IMPORT_*`. |
| `uint32_t flags` | `0` or `LUMA_OPTIONAL`. |
| `const char* name` | Symbol, field, class, or service name. |
| `const char* signature` | Type, function signature, or `"major.minor"` service version. |
| `void* slot` | Destination pointer populated by Nebula before `start`. |
| `LumaHook hook` | Hook callback (for `LUMA_IMPORT_HOOK`). |
| `uint32_t hook_kind` | One of `LUMA_BEFORE`, `LUMA_AFTER`, `LUMA_WRAP`, `LUMA_REPLACE`. |
| `void* user` | Opaque context pointer passed to `hook`. |

### `LumaOverride`

Virtual method override for a mod-defined class derived from a game class.

| Field | Description |
|---|---|
| `const char* name` | Virtual method name (for example, `"JetTurtle::control"` or declaring class `"LiveActor::control"`). |
| `const char* signature` | Method signature (for example, `"void()"`). |
| `LumaHook hook` | Wrap-style override invoked only for instances of this class; call `core->proceed(call)` to invoke the base implementation. |
| `void* user` | Opaque user context pointer. |

### `LumaClassDef`

Definition passed to `define_class`.

| Field | Description |
|---|---|
| `uint32_t size` | `sizeof(LumaClassDef)`. |
| `const char* name` | Unique class name (`1`–`63` bytes, compared ASCII case-insensitively against game classes, factory entries, and other mod classes). |
| `const char* base` | Polymorphic game base class (such as `"JetTurtle"`), or `"PlanetGravity"` for custom gravities created exclusively via `make_gravity` (`maker` and `replaces` must be null). |
| `const char* maker` | Factory entry constructing the base class (null defaults to `base`). |
| `const char* replaces` | Optional existing stage placement name whose instances are created as this class instead. |
| `uint32_t data_size` | Per-instance custom data size in bytes (zero-initialized before `made`; `0` for none). |
| `uint32_t data_align` | Power-of-two alignment up to `4096` (`0` defaults to `16`). |
| `void (*made)(void* object, void* data, void* user)` | Optional callback invoked after construction and before actor `init` on the spawning thread. |
| `void* user` | Opaque user context passed to `made` and `gone`. |
| `const LumaOverride* overrides` | Array of virtual overrides. |
| `uint32_t override_count` | Number of entries in `overrides`. |
| `void (*gone)(void* object, void* data, void* user)` | Optional cleanup callback invoked once per instance before freeing `data`: on destruction (`object` points to the already-destructed address—read only `data`), when the scene arena is torn down (`object == NULL`), or when an address is reused. Not called when the mod is unloaded wholesale. |

### `LumaMakePlace`

Placement transform and arguments passed to `make`.

| Field | Description |
|---|---|
| `uint32_t size` | `sizeof(LumaMakePlace)` (determines array stride when spawning multiple objects). |
| `float pos[3]` | World position in the main stage (`pos_x`, `pos_y`, `pos_z`). |
| `float rot[3]` | Rotation in degrees (`dir_x`, `dir_y`, `dir_z`). |
| `float scale[3]` | Scale (`scale_x`, `scale_y`, `scale_z`). |
| `int32_t args[8]` | `Obj_arg0` through `Obj_arg7` (`-1` means unset). |

### `LumaPlacement`

Deterministic identity of a stage-placed object across runs and platforms.

| Field | Description |
|---|---|
| `uint32_t size` | `sizeof(LumaPlacement)`. |
| `const char* stage` | Main stage name (valid for the scene lifetime in `placement_of`; optional in `placed_at`). |
| `const char* zone` | Zone name (equals `stage` for main-stage objects). |
| `const char* layer` | Placement layer (`"Common"`, `"LayerA"`–`"LayerAE"`). |
| `uint32_t index` | 0-based index across the zone/layer's `Placement` files followed by `MapParts` files. |

### `LumaGravityPlace`

Configuration for custom `PlanetGravity` instances created by `make_gravity`.

| Field | Description |
|---|---|
| `uint32_t size` | `sizeof(LumaGravityPlace)`. |
| `float range` | `mRange`: negative for infinite range, otherwise maximum distance tested by `PlanetGravity::isInRangeDistance`. |
| `int32_t priority` | `mPriority`: highest active priority wins; equal priorities sum. |
| `uint32_t types` | `mGravityType` bitmask: `1` normal, `2` shadow, `4` magnet, `8` launcher (`0` defaults to `1`). |
| `uint32_t inverse` | Non-zero sets `mIsInverse` to invert pull direction. |

### `LumaTable`

Descriptor returned by `table` for a static game data array or struct.

| Field | Description |
|---|---|
| `const void* data` | Read-only pointer to live table data (modify only through `set_table`). |
| `const char* type` | Compiler spelling of the element type (for example, `"unsigned int"`, `"const char *"`, `"MR::ActorMoveParam"`). |
| `uint32_t size` | Total table size in bytes. |
| `uint32_t count` | Innermost element count (`1` for a single struct). |

### `LumaExport`

Exported function entry provided by a library mod (sorted by `name`). Format details for `"<module>.<fn>"` names and signatures are documented in [The compiled form](lumascript/compiled-form.md).

> [!NOTE]
> Reserved LumaCore internal report codes (emitted by the runtime, not passed to `report`): `2` (`Hook.NoResult`), `3` (`Hook.SkipRefused`), `4` (`Hook.ServiceNotGranted`), `5` (`Object.NoRow`), `6` (`Object.NotReadable`), `7` (`Object.Ambiguous`), and `8` (`Call.NotNow`).

| Field | Description |
|---|---|
| `const char* name` | Exported symbol name. |
| `const char* signature` | Type-hash signature (`"lumi1:..."`). |
| `const void* address` | Function pointer. |

### `LumaModInfo`

Root descriptor exported as `luma_mod`.

| Field | Description |
|---|---|
| `uint32_t size` | `sizeof(LumaModInfo)`. |
| `uint32_t api` | `LUMA_API`. |
| `const LumaImport* imports` | Static import table. |
| `uint32_t import_count` | Number of entries in `imports`. |
| `int32_t (*start)(const LumaCore* core, const LumaMod* mod)` | Optional startup callback invoked after imports resolve. Return non-zero to abort loading. |
| `void (*stop)(void)` | Optional unload callback invoked after hooks are detached. Because other threads may still be exiting in-flight calls until the grace period finishes, do not free shared data here (`alloc` memory, globals, and the library unload after the grace period). Registration calls (`hook`, `define_class`, `alias_class`, `set_number`, `set_table`, `make_gravity`) are rejected during `stop`/`finish` or after a failed `start`. |
| `void (*begin)(const LumaCore* core, const LumaMod* mod)` | Filled by `LUMA_MOD`: binds `core` for `new` and invokes global C++ constructors before `start`. |
| `void (*finish)(void)` | Filled by `LUMA_MOD`: runs `atexit` destructors in reverse order after the grace period, before freeing mod memory and unloading the binary. |
| `const LumaExport* exports` | Functions exported by a library mod for `LUMA_IMPORT_MOD_FUNCTION` consumers. |
| `uint32_t export_count` | Number of entries in `exports`. |
| `void (*dependent_gone)(const LumaMod* dependent)` | Optional library-mod callback invoked on the game thread after `dependent`'s `stop` and before its grace period so the library can drop stored callbacks pointing into `dependent`. |
| `int64_t (*layers)(const LumaCore* core, const LumaMod* mod, char* buf, uint64_t size)` | Optional callback choosing active `"when": {"code": true}` layers once per launch on the game thread (after `begin`, before `start`; skipped on hot reload). Writes NUL-terminated layer names into `buf` and returns required byte count (probed first with `buf == NULL, size == 0`). If the chosen layers differ from cooked assets, Nebula restarts once to recook before loading content. |
| `uint32_t runtime_layout` | LumaScript inter-mod ABI layout version stamped by LumaLink (`0` if non-LumaScript or older build). Incompatible non-zero layout versions reject kind-6 cross-mod imports (optional imports stay null). |
| `void (*cut)(const LumaCut* cut)` | Optional recovery callback invoked immediately on the faulting thread when a fault in another mod unwinds through this mod's frames, allowing you to restore in-progress invariants. Register via `LUMA_MOD_CUT` or `LUMA_LIBRARY_MOD_CUT`. See [When a mod fails](../concepts/when-a-mod-fails.md). |

### `LumaCut`

Context passed to a mod's `cut` callback when another mod's fault unwinds frames below `stack` on the current thread. String pointers remain valid until `cut` returns.

| Field | Description |
|---|---|
| `uint32_t size` | `sizeof(LumaCut)` provided by the runtime. |
| `uint32_t boundary` | Guard boundary type (`LumaGuardBoundary` in `luma_guard.h`, `0`–`8`). |
| `const char* where` | Boundary target name (for example, `MR::getRandom`). |
| `uintptr_t stack` | Stack pointer at the unwound boundary. |
| `const char* function` | Innermost cut exported function name in this mod, or `""`. |
| `const char* place` | Module-relative location (for example, `my-lib/mod.dll+0x1a2b`). |
| `const LumaMod* caller` | Mod that called into this mod (null if called directly by the game). |
| `const char* caller_id` | Caller mod ID, or `""`. |
| `const char* off` | ID of the mod disabled due to the fault. |
| `const char* faulted` | ID of the mod whose code faulted. |

## LumaCore functions

The `LumaCore` struct begins with two metadata fields followed by the API function pointers:

* `uint32_t size;`
* `uint32_t api;`

### `log`

```c
void log(const LumaMod* mod, const char* text);
```

Writes a line to the mod log attributed to `mod`.

### `function`

```c
const LumaFunction* function(const char* name, const char* signature);
```

Looks up a game function dynamically by name and signature (`signature` may be null if `name` is unambiguous). Returns null if not found.

### `function_at`

```c
const LumaFunction* function_at(uint32_t index);
```

Iterates over all game functions sorted by name (`index` starting at `0` until null is returned).

### `hook`

```c
int32_t hook(const LumaMod* mod, const LumaFunction* function, uint32_t kind, LumaHook hook, void* user);
```

Installs a hook dynamically on the game thread. Returns:

* `0`: Hook added.
* `-1`: Refused (constructors/destructors accept only `LUMA_BEFORE`/`LUMA_AFTER`; non-default-constructible return types cannot use skipping hooks; virtual dispatchers from `method` cannot be hooked directly—hook concrete implementations returned by `overrider` instead).
* `-2`: Another mod already holds `LUMA_REPLACE` on `function`.
* `-3`: Called off the game thread (no change).

In-flight calls keep their original hook chain. Registering the same `(function, kind, hook, user)` tuple twice installs two hooks; each `unhook` removes one.

### `proceed`

```c
void proceed(LumaCall* call);
```

Invokes the next wrapper in the chain (and ultimately the original function) from inside a `LUMA_WRAP` or `LUMA_REPLACE` hook.

### `field`

```c
int32_t field(const char* class_name, const char* field, const char* type);
```

Returns the byte offset (or bit offset for bit-fields) of `field` inside `class_name` (supporting aliases and base classes), or `-1` if not found. If `type` is non-null, it must match the field's exact type text.

### `size_of`

```c
int32_t size_of(const char* class_name);
```

Returns the size in bytes of any game record, or `-1` if unknown.

### `class_of`

```c
int32_t class_of(const char* class_name);
```

Returns the class ID (index among record rows sorted in byte order, matching `LUMA_IMPORT_CLASS`), or `-1` if unknown.

### `is_a`

```c
int32_t is_a(const void* object, int32_t class_number);
```

Returns `1` if `object`'s runtime class equals or unambiguously derives from `class_number`, or `0` otherwise (emits no log reports).

### `service`

```c
const void* service(const LumaMod* mod, const char* name, uint32_t major, uint32_t minor);
```

Requests a host service table by name (such as `"fs"`, `"net"`, `"draw"`) and version. Returns null (and logs the reason) if unavailable, older than `minor`, or missing player-granted permission. Each `major` version is an independent table; higher `minor` versions only append fields.

### `game_thread`

```c
int32_t game_thread(void);
```

Returns `1` when executing on the main game thread, or `0` otherwise. Note that hooks run on whichever thread invokes the hooked function.

### `unhook`

```c
int32_t unhook(const LumaMod* mod, const LumaFunction* function, uint32_t kind, LumaHook hook, void* user);
```

Removes a hook previously installed by `mod` (static or dynamic) matching `(function, kind, hook, user)`. Returns `0` on success, `-1` if not found, or `-3` if called off the game thread.

### `alloc`

```c
void* alloc(const LumaMod* mod, uint64_t size, uint64_t align);
```

Allocates `size` bytes aligned to `align` (power of two up to `65536`), tracked on the **Mods** page and automatically reclaimed on unload. Thread-safe. Returns null on exhaustion. Guard bytes detect buffer underflows/overflows on `free` or unload, disabling the offending mod (`Memory.WrittenBefore` / `Memory.WrittenAfter`) without crashing the game.

### `free`

```c
void free(const LumaMod* mod, void* p);
```

Frees a block returned by `alloc` (null is a no-op).

### `report`

```c
void report(const LumaMod* mod, const char* file, uint32_t line, uint32_t code, const char* const* args, uint32_t arg_count);
```

Logs a localized runtime diagnostic at `file:line`. Codes `900`–`9999` map to LumaScript runtime errors (`Script.S0901+`) formatting `{0}`, `{1}`, ... from `args` (UTF-8, copied, up to 8 args); codes `1`–`99` map to `LUMA_REPORT_*`. Deduplicated with repeat counts. Thread-safe.

### `own_class`

```c
int32_t own_class(const LumaMod* mod, const void* object);
```

Returns the most-derived class ID of `object` (or any polymorphic subobject), or: `-1` (null), `-2` (unregistered class, logged once), `-3` (unreadable/dangling pointer or misaligned vtable, logged once). Thread-safe.

### `as_class`

```c
const void* as_class(const LumaMod* mod, const void* object, int32_t class_number);
```

Casts `object` to the `class_number` subobject address, or returns null if unrelated or ambiguous (ambiguous bases are logged). Thread-safe.

### `method`

```c
const LumaFunction* method(const char* name, const char* signature);
```

Returns a virtual method dispatcher (`"LiveActor::control"`, `"void()"`) matching `LUMA_IMPORT_METHOD`. Call `invoke` with `args[0]` adjusted to the declaring class (via `as_class`) to dispatch to the runtime override and its hooks. Returns null if unknown.

### `overrider`

```c
const LumaFunction* overrider(const LumaMod* mod, const void* object, const char* name, const char* signature);
```

Returns the concrete `LumaFunction` executed by `object`'s runtime class for virtual method `name`/`signature`, or null if inlined/implicit, unknown, unreadable (`-2`/`-3`), or ambiguous (logged). Thread-safe.

### `call_method`

```c
int32_t call_method(const LumaMod* mod, const void* object, const char* name, const char* signature, void** args, void* result);
```

Adjusts `object` to the declaring class and dispatches virtual method `name`/`signature` (`args` may be null for parameterless methods; `result` may be null for `void`). Returns `0` on success, `-1` (unknown method or missing `args`/`result`), `-2` (wrong or ambiguous class), or `-3` (unreadable object). Must run on a thread safe for the target method.

### `keep`

```c
int32_t keep(const LumaMod* mod, const void* bytes, uint32_t size);
```

Preserves up to 1 MiB of state across a hot reload within the current session. Callable only inside `stop` on the game thread (the last call wins; `size == 0` clears saved state). Returns `0`, `-1` (invalid call/size/OOM), or `-3` (wrong thread).

### `kept`

```c
const void* kept(const LumaMod* mod, uint32_t* size);
```

Retrieves the byte buffer saved by `keep` from the previous load, writing its length to `*size` (or returns null with `*size = 0`). Callable only inside `start`; the buffer is valid until `start` returns and is consumed on read.

### `define_class`

```c
int32_t define_class(const LumaMod* mod, const LumaClassDef* def);
```

Registers a mod-defined class (see [Defining classes](lumascript/defining-classes.md)). Returns the new class ID (`>= 0`), or: `-1` (invalid definition), `-2` (`name` or `replaces` already taken), `-3` (off game thread), `-4` (invalid/inlined/refused override), or `-5` (unknown `maker` or `replaces`). Errors are logged and leave no partial registration. When the mod unloads, its overrides detach and surviving instances revert to plain base-class objects.

### `class_data`

```c
void* class_data(const LumaMod* mod, const void* object, int32_t class_number);
```

Returns the per-instance custom data buffer for `object` if it is an instance of `class_number`, or null otherwise. Thread-safe.

### `number`

```c
void* number(const LumaMod* mod, const char* name, const char* signature, uint32_t place, uint32_t* kind);
```

Returns a pointer to a runtime numeric constant in game code (`luma_numbers.json`), identified by function `name`, `signature` (null if unambiguous), and 1-based source-order `place` (or file constant with `signature == ""` and `place == 0`). Writes the type tag to `*kind` (`1` f32, `2` f64, `3` s8, `4` u8, `5` s16, `6` u16, `7` s32, `8` u32, `9` s64, `10` u64, `11` bool), or returns null with `*kind = 0` on error (logged). Thread-safe.

### `set_number`

```c
int32_t set_number(const LumaMod* mod, const char* name, const char* signature, uint32_t place, double value);
```

Overrides a numeric constant on the game thread with automatic restoration when `mod` unloads (direct writes through `number()` are not restored). Returns `0`, `-1` (not found/ambiguous/OOM), `-2` (type/range mismatch), or `-3` (wrong thread).

### `table`

```c
int32_t table(const LumaMod* mod, const char* name, LumaTable* out);
```

Populates `*out` with metadata for a static game data table (`luma_numbers.json` `"tables"`, using `File.cpp#name` for file-static tables). Returns `0` or `-1` (unknown/OOM, logged). Thread-safe.

### `set_table`

```c
int32_t set_table(const LumaMod* mod, const char* name, uint32_t offset, const void* bytes, uint32_t size);
```

Patches `size` bytes at `offset` in static table `name` on the game thread, automatically reverting to remaining mods or original data on unload. Returns `0`, `-1` (unknown/OOM), `-2` (out of bounds or empty), or `-3` (wrong thread).

### `make`

```c
int32_t make(const LumaMod* mod, const char* name, uint32_t count, const LumaMakePlace* place, uint32_t flags, void** objects);
```

Spawns `count` instances of factory object `name` in the main stage (applying active replacements and overrides) using transforms in `place[i]` (or default origin/scale 1/args `-1` if null) and optional `LUMA_MAKE_DEAD`. Callable on the game thread during stage placement (after `StageDataHolder::initPlacementMario`) or live gameplay; objects live for the scene lifetime and inherit the enclosing view group when spawned inside another object's `init`. Stores pointers in `objects` (if non-null) and returns spawned count, or `-1` (unknown factory name), `-2` (missing assets), `-3` (wrong thread or invalid scene state), or `-4` (invalid arguments/OOM).

### `alias_class`

```c
int32_t alias_class(const LumaMod* mod, const char* name, const char* class_name, const int32_t args[8]);
```

Registers or updates stage-placement alias `name` pointing to live mod class `class_name`, overriding `Obj_arg0`–`7` with non-`-1` values in `args` during initialization. Cleans up automatically when `mod` or `class_name` unloads. Returns `0`, `-1` (invalid arguments), `-2` (`name` taken), `-3` (wrong thread), or `-5` (`class_name` not a live mod class).

### `placement_of`

```c
int32_t placement_of(const LumaMod* mod, const void* object, LumaPlacement* out);
```

Populates `*out` with the stage placement record that spawned `object`. Returns `0`, `-1` (not stage-placed or no active scene), `-3` (wrong thread), or `-4` (invalid arguments).

### `placed_at`

```c
void* placed_at(const LumaMod* mod, const LumaPlacement* place);
```

Returns the actor created from `place` (case-insensitive `zone`/`layer`, matching `index`), or null if uncreated, absent, off the game thread, or invalid.

### `make_gravity`

```c
void* make_gravity(const LumaMod* mod, const char* class_name, const LumaGravityPlace* place);
```

Instantiates a custom `PlanetGravity` mod class with fields from `place`, invokes `made`, and registers it with the scene gravity manager (calling your `calcOwnGravityVector` override during gravity queries). Active for the scene lifetime (or until `mod` unloads). Returns null on error or off the game thread.

### `call_mod`

```c
int32_t call_mod(const LumaMod* mod, const void* fn, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t* result);
```

Invokes a callback `fn(a0, a1, a2, a3)` registered by another mod inside an isolated fault boundary so a crash disables only the callback's mod and lets the library continue processing other mods in the same frame. Calls to `mod`'s own code or its declared `needs` run directly. Stores return value in `*result` (if non-null). Thread-safe.

| Return value | Meaning |
|---|---|
| `0` | Callback returned normally. |
| `-1` | Callback faulted; its mod is disabled until restart (`*result = 0`). |
| `-2` | Skipped; callback's mod is already disabled or unloading (`*result = 0`). |
| `-4` | `fn` does not belong to any running mod or `mod` is null (logged; not called). |

### `can_call`

```c
int32_t can_call(const LumaFunction* function);
```

Returns `1` if all `luma_functions.json` dependencies (`needs`) for `function` are currently available on the game thread (backing LumaScript's `if can(F)`), or `0` if any dependency is missing, called off the game thread, or `function` is invalid. Emits no logs.

### `holds`

```c
int32_t holds(const char* set);
```

Tests whether a named guarantee set holds on the game thread (`"system"`, `"stage"`, or `"player"`). Returns `1` if active, `0` if inactive or off the game thread, or `-1` for an unrecognized or null name. See [Lifecycle](lumascript/lifecycle.md).

### `weak`

```c
uint64_t weak(const LumaMod* mod, const void* object);
```

Creates a weak handle for the `NameObj` containing `object` (backing LumaScript `ref<C>`). All mods receive the same handle while the object lives; LumaCore invalidates handles automatically upon destruction or arena teardown without adding hooks. Returns `0` if `object` is null, not a `NameObj`, or out of memory (logged). Thread-safe.

### `weak_get`

```c
const void* weak_get(uint64_t handle);
```

Resolves a `weak` handle to its live `NameObj` pointer, or returns null if the object has been destroyed or the handle is `0`/invalid. Thread-safe.

## Further reading

* [When a mod fails](../concepts/when-a-mod-fails.md)
* [Writing code in C](../how-tos/writing-code-in-c.md)
* [Calling services](services/calling-services.md)
* [Defining classes](lumascript/defining-classes.md)
