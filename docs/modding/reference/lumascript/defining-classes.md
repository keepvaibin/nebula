---
title: Defining classes
shortTitle: Defining classes
intro: Low-level `define_class`, `make`, `alias_class`, placement lookup, and custom gravity APIs in LumaCore.
contentType: reference
---

## About defining classes

Mods can define custom subclasses that the game's actor factory constructs and executes alongside built-in classes. This page documents `define_class` and the related LumaCore functions underlying LumaScript `class` declarations and LumaKit actor kinds.

## What a mod does

Call `define_class(mod, &def)` on the game thread (typically during `start`). The `LumaClassDef` structure specifies:

- `name`: the class name used to place instances in stages.
- `base`: the game base class to inherit from.
- `maker`: the factory entry that constructs the base class (defaults to `base`; `LumaObj` creates a bare `LiveActor`, while `LumaAreaCube`, `LumaAreaSphere`, and `LumaAreaCylinder` create bare `AreaObj` instances ignored by built-in game systems).
- `replaces` (optional): an existing stage placement name whose instances should be constructed as this class instead.
- Per-instance auxiliary data size and alignment.
- `made` (and optionally `gone`) lifecycle callbacks.
- Virtual method overrides, each identifying a base virtual by name and signature together with a wrap hook.

| Call | Behavior | Error codes |
|---|---|---|
| `define_class` | Reserves override slots in a dedicated vtable copy (see below) and redirects `NameObjFactory` lookups for `name` (and optional `replaces`) to the kernel creator. Returns a class ID at or above the game's built-in type count, and logs the registered class, base, factory creator, replacement target, data size, and override count. | `-1`: incomplete or invalid definition (`NULL` pointer, `size` smaller than `luma.h`, empty or >63-byte name, non-polymorphic base or base without `NameObj` at offset 0, `data_align` not a power of two up to 4096, or class table full). `-2`: name collides with a game class, factory entry, or live mod class, or `replaces` is already replaced. `-3`: called off the game thread. `-4`: invalid override (unknown virtual, not on `base` or ambiguous on `base`, declared on a non-factory class, non-zero base offset, missing hook, returns a type with a destructor or no default constructor, duplicate slot, or missing vtable layout metadata such as a template instantiation). `-5`: `maker` or `replaces` does not match a factory entry. Failures log `define_class <name>: <why>` and leave no partial state. |
| `class_data` | Returns the per-instance auxiliary data pointer for an object (or any subobject) belonging to that class, or `NULL` otherwise. Safe to call from any thread. | |
| `class_of`, `own_class`, `as_class`, `is_a` | Runtime type queries: `class_of(name)` returns the class ID (built-in game names take precedence and cannot be shadowed); `own_class` returns the custom class ID for an instance; `as_class(object, class)` returns the complete object pointer; `is_a` returns true for the custom class and every ancestor of its base class. | |

## How an object is made

When a stage requests a creator via `NameObjFactory::getCreator(name)`, a kernel `after` hook substitutes the kernel creator for any live custom class `name` or `replaces` target. The kernel creator:

1. Invokes the base factory entry (`maker`) using its original name and verifies the resulting object's concrete type matches `base` (if not, logs a one-time warning and returns the unmodified base object).
2. Allocates zero-initialized auxiliary data from the mod's allocator (if allocation fails, logs an error and leaves the object as a plain base instance).
3. Registers the instance, installs the custom vtable when overrides are present, and invokes `made(object, data, user)` on the stage-loading thread before the stage runs the actor's `init`.

Auxiliary data is always zero-filled before `made` or any override runs.

## What an override is

Each override replaces one slot in a per-class copy of the base vtable. At build time, `gen_types.py` generates a typed trampoline (`slot_code`) for every virtual method on factory-creatable classes (including inline virtuals) and extracts vtable layout metadata (`-fdump-vtable-layouts`, recorded in `TypeRow::vtablePrefix` and `vtableCount`).

When the first instance of a custom class is created, the kernel copies the entire base vtable—including its prefix and RTTI pointer, so `typeid` and base-class checks keep recognizing the base—and patches each overridden slot with its trampoline. Every subsequent instance receives that patched vtable before `made`.

Invoking an overridden virtual dispatches the mod's wrap hook (`function` identifies the virtual's name and signature; `args[0]` is the receiver). Calling `core->proceed(call)` invokes the original function pointer from the base vtable, preserving hooks installed by other mods. If a hook faults or its mod is disabled before proceeding, the kernel automatically calls `proceed`. Because only instances of the custom class use the patched vtable, non-overridden instances incur zero overhead. Virtuals on secondary bases (non-zero offset) are not currently supported, and the game's original vtables are never mutated.

## When objects and classes end

- **Normal destruction:** A kernel `before` hook on `NameObj::~NameObj` unregisters the instance and frees its auxiliary data. On scene teardown, `GameSystemSceneController::destroyScene` calls `luma::classes::sceneGone` to release any remaining scene records.
- **Mod unload or disable:** After the mod's hooks detach, all classes registered by the mod end and their live instances revert to the base vtable (any in-flight override call proceeds to the base implementation). Nebula logs the count of ended classes and reverted objects, then frees the mod's auxiliary data memory after the grace period (tracked in `takeout.<id>`).
- **Cross-thread safety:** An override already executing on another thread when the mod unloads finishes safely by proceeding to the base implementation, and the mod's shared library unloads only after the grace period elapses.
- **Game-thread creation:** Custom objects must be constructed on the game thread (game heap allocators are not thread-safe). Calling a custom class creator from another thread creates nothing and logs a one-time warning.
- **Class ID recycling:** Class IDs are never reused within a session. Once a mod ends, its table slot becomes available again at the start of the next scene, allowing Dev Mode hot-reloads to re-register classes with fresh IDs.
- **`gone` callback:** The final `LumaClassDef` field (`void (*gone)(void* object, void* data, void* user)`) runs once per tracked object (whose `made` ran) through the mod fault guard immediately before auxiliary data is freed. It runs in three situations: inside `NameObj::~NameObj` (`object` points to the object with only its `NameObj` base intact; read `data`), at scene teardown (`object` is `NULL` because scene memory is already released), and when a new object is allocated at an address previously tracked without observing its destructor (`object` is `NULL`). It does not run when the entire mod unloads. Definitions whose `size` ends before `offsetof(LumaClassDef, gone)` remain valid with `gone = NULL`.

## make

`int32_t (*make)(const LumaMod* mod, const char* name, uint32_t count, const LumaPlace* place, uint32_t flags, void objects)` (the final field of `LumaCore`) dynamically spawns `count` (`1` to `29826104`) objects by factory name, following the same lifecycle as `PlacementInfoOrdered`:

1. Looks up `NameObjFactory::getCreator` (matching game actors, custom mod classes, or replaced names), passing the custom or Japanese actor name to the creator.
2. Builds a temporary placement table in scene memory with one row per object containing `name`, `pos_x`/`y`/`z`, `dir_x`/`y`/`z` (degrees), `scale_x`/`y`/`z`, and `Obj_arg0`–`Obj_arg7` from `place[i]` (`LumaPlace { size, pos[3], rot[3], scale[3], args[8] }`, strided by `place[0].size`; passing `NULL` defaults to origin, zero rotation, scale `1`, and `-1` for all args). Omitted columns behave as absent (no switches, links, rails, or view groups).
3. Runs `initStep` to completion in zone `0` (preserving and restoring the caller's active placement zone) and attaches legacy `object_classes`.

`make` may be called either during stage placement (`isInitializeStatePlacementSomething`, after `initPlacementMario`) or during active gameplay (`isInitializeStateEnd`, where the kernel activates the scene arena, runs `initAfterPlacement` on each spawned object, and registers objects with `NameObjExecuteHolder` and `DrawBufferExecuter`). Calling `make` when no scene exists, during the intermediate after-placement phase, or off the game thread returns `-3` and logs the reason.

- **Clipping:** When no active placement has pending clipping info, spawned objects receive none; when called inside another placement's `init`, they inherit that placement's clipping info.
- **Flags:** `LUMA_MAKE_DEAD` calls `makeActorDead` immediately after `init` (for `LiveActor` instances; non-actors remain alive and log a notice).
- **Return values:** Returns the number of created objects (fewer if a creator returns null, logged), or a negative error code: `-1` (unknown factory name), `-2` (required game files missing per `NebulaMods::isMissingFiles`), `-3` (invalid scene phase or wrong thread), or `-4` (invalid count, short `LumaPlace`, non-finite float, unknown flag, or out of scene memory).

## alias

`int32_t (*alias_class)(const LumaMod* mod, const char* name, const char* class_name, const int32_t args[8])` (following `make`) registers an alternate factory name `name` for any live custom mod class `class_name`.

When a stage placement or `make` call constructs `name`, the factory invokes `class_name`'s creator. During initialization (`PlacementInfoOrdered::initStep` and `make`), `PlacementUtil::getPlacementArgNoInit` substitutes `args[N]` for any `Obj_argN` where `args[N] != -1`, leaving the placement row's original value whenever `args[N] == -1`. Overrides are thread-local and scoped per placement row (supporting nested placements) without mutating potentially read-only stage tables.

Aliases belong to the registering mod and expire when either the registering mod or target class ends; calling `alias_class` again from the same mod updates the alias.

- **Return values:** `0` on success; `-1` (null pointer, empty or >63-byte name, null `args`, or out of memory); `-2` (`name` collides with a game class, factory entry, mod class, or another mod's alias); `-3` (wrong thread); `-5` (`class_name` is not a live mod class). Failures log `alias_class <name>: <why>`, and active aliases log their target class and argument overrides.

## placement

`LumaPlacement { size, stage, zone, layer, index }` uniquely identifies a stage placement across machines with the same game and mod set:

- `stage`: the scene's main stage name.
- `zone`: the zone stage name (or main stage name for the root zone).
- `layer`: `"Common"` or `"LayerA"` through `"LayerAE"`.
- `index`: zero-based index across that zone and layer's `Placement` files followed by `MapParts` files in archive and row order.

Two lookup functions operate on `LumaPlacement`:

- `placement_of(mod, object, out)`: populates `*out` (string pointers remain valid for the lifetime of the scene) and returns `0`. Returns `-1` if no scene exists or the object was created procedurally (including via `make`), `-3` off the game thread, or `-4` if `object`/`out` is null or `out->size` is too small.
- `placed_at(mod, place)`: returns the live object created from `place` (`stage` may be `NULL` or the main stage name), or `NULL` if no matching object exists yet, the scene does not match, or the call is off the game thread (invalid `place` structs are logged).

Internally, each `PlacementInfoOrdered::Index` stores a pointer to its created object, and keys are computed lazily from each zone's active layer masks.

## gravity

A class whose `base` is `"PlanetGravity"` defines a custom gravity field (`maker` and `replaces` must be `NULL`, otherwise `define_class` returns `-1`). Gravity classes cannot be placed in stages or aliased (`-5`).

Call `void* (*make_gravity)(const LumaMod* mod, const char* class_name, const LumaGravityPlace* place)` (following `placed_at`) to instantiate one:

1. Allocates a `PlanetGravity` and applies `place`'s `mRange` (negative means infinite range), `mPriority`, `mGravityType` bitmask (`1` normal, `2` shadow, `4` magnet, `8` launcher; `0` defaults to `1`), and `mIsInverse`.
2. Zeroes auxiliary data, installs the class's overridden vtable, invokes `made`, and registers the field via `MR::registerGravity`.
3. Whenever the gravity manager queries a point, it calls `calcOwnGravityVector` (`pDest` receives the direction vector and `pScalar` receives the falloff distance used in `4000000 / distance²`). Highest priority wins; equal priorities sum. The engine does not pre-filter by range—overrides that want range clamping should call `isInRangeDistance`, matching built-in gravity fields.

Gravity instances live until scene teardown (`gone` runs with `object = NULL` when the scene ends). If the defining mod unloads early, the instance reverts to the base vtable and stops contributing gravity. `make_gravity` returns `NULL` off the game thread or logs `make_gravity <class>: <why>` on error (unknown class, base not `PlanetGravity`, no active gravity scene, out of memory, invalid `place`, NaN range, or type bits above `8`). `gen_types.py` generates `PlanetGravity` vtable metadata and trampolines using the same pipeline as `NameObj`.

## Costs

Defining no custom classes incurs zero runtime cost. Once a mod defines a class, overhead is limited to factory name lookup during stage load, a single load in `NameObj::~NameObj` when no custom instances exist, and one vtable indirection per overridden virtual call (with a locked table lookup only for instances of the base class).

## Further reading

* [LumaScript reference](index.md)
