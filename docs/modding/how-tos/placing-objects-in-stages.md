---
title: Placing objects in stages
shortTitle: Place objects in stages
intro: Add base game or custom objects to a stage, move or remove existing placements, and configure object arguments by name.
contentType: how-tos
---

## About stage placements

Every actor in a stage—coins, enemies, planets, fans, and gravity areas—is defined as a row in one of the stage's placement tables. Each row specifies the object class name, position, rotation, scale, and behavior arguments.

Mods modify placement tables through JSON patches rather than replacing entire tables. Because patches list only the rows you add, modify, or remove, multiple mods can safely edit the same stage. For more information on the patch format, see [Patching game tables](patching-game-tables.md).

## Prerequisites

* LumaLink and an installed copy of Nebula. For more information, see [Installing LumaLink](../get-started/installing-lumalink.md).
* An existing mod folder. For more information, see [Creating a mod](creating-a-mod.md).

## Finding the stage's table

Each stage lives in an archive under `StageData/`, such as `StageData/EggStarGalaxy.arc` for Good Egg Galaxy. Standard actors are stored in `jmp/placement/LAYER/objinfo`:

* `common` contains objects loaded in every mission of the galaxy.
* `layera`, `layerb`, and subsequent layers contain mission-specific objects.

Sibling tables beside `objinfo` define specialized placements:

* `mapparts`: Moving map geometry and platforms
* `planetobjinfo`: Planets and planetoids
* `areaobjinfo`: Volume triggers such as gravity fields and water areas

1. List all placement tables in a stage:

   ```shell
   lumalink list tables EggStarGalaxy
   ```

1. Extract the table you want to inspect:

   ```shell
   lumalink extract StageData/EggStarGalaxy.arc/jmp/placement/common/objinfo --output game-files
   ```

   LumaLink writes both the binary table and a readable `.json` export listing every object's `name`, `l_id`, transform, and arguments.

## Adding an object

Create a patch file under `patches/` at the table's path with `.json` appended:

```text
layers/base/patches/StageData/EggStarGalaxy.arc/jmp/placement/common/objinfo.json
```

```json
{
  "patch": 1,
  "key": ["l_id"],
  "add": [
    { "name": "Coin", "l_id": 9501,
      "pos_x": -3439.8, "pos_y": -12981.3, "pos_z": -15575.5,
      "dir_x": 0.0, "dir_y": 0.0, "dir_z": 0.0 }
  ]
}
```

Required fields for each added row:

| Column | Description |
|---|---|
| `name` | Object class name (`Coin`, `Kuribo`, and so on), or `MOD-ID/NAME` for a custom mod actor |
| `l_id` | Unique integer row identifier not already present in the stage table |
| `pos_x`, `pos_y`, `pos_z` | World coordinates in game units (100 units = 1 meter) |
| `dir_x`, `dir_y`, `dir_z` | Euler rotation in degrees |

Omitted columns fall back to standard defaults: `1` for `scale_x`, `scale_y`, and `scale_z`, and `-1` (unset) for `Obj_arg0`–`Obj_arg7`.

> [!TIP]
> To find accurate placement coordinates, copy `pos_x`, `pos_y`, and `pos_z` from a nearby object in the extracted `.json` table and offset from there.

### Your own objects

To place a custom object class registered by your mod's code, qualify its `name` as `MOD-ID/NAME`. For example, to place `LumaKeeper` from the mod `luma-keeper`:

```json
{ "name": "luma-keeper/LumaKeeper", "l_id": 9412, "pos_x": -3439.8, "pos_y": -13081.3, "pos_z": -15575.5 }
```

For details on defining custom actor classes, see [Adding models](adding-models.md#adding-a-new-model).

## Setting an object's arguments by name

Many objects read configuration parameters—such as wind distance or platform speed—from integer columns `Obj_arg0` through `Obj_arg7`. Instead of memorizing numeric slots, you can pass named parameters in an `args` object:

```json
{ "name": "BigFan", "l_id": 9502,
  "pos_x": -3000.0, "pos_y": -13081.3, "pos_z": -15575.5,
  "args": { "WindLength": 3000, "WindSpeed": 30 } }
```

Argument names are derived directly from the game's actor classes. To discover the valid names for any object, pass a placeholder name and run `lumalink check`; the error prints every supported argument:

```text
BigFan has no argument "Nonsense"; its arguments are WindLength, WindSpeed, Arg0-Arg7.
```

Rules for `args`:

* `Arg0`–`Arg7` always work as generic aliases for any object.
* Values must be integers (`true` maps to `1`; `false` and `null` map to `-1`, meaning unset).
* Any omitted argument defaults to `-1`.
* In a `set` operation, `args` updates only the named slots without overwriting other arguments on the row:

  ```json
  "set": [ { "where": { "l_id": 40 }, "values": { "args": { "WindSpeed": 45 } } } ]
  ```

## Moving or removing the game's objects

* **Update specific objects** with `set`, matching by `l_id`:

  ```json
  "set": [ { "where": { "l_id": 12 }, "values": { "pos_y": -12900.0, "scale_x": 2.0, "scale_y": 2.0, "scale_z": 2.0 } } ]
  ```

* **Delete objects** with `remove`:

  ```json
  "remove": [ { "l_id": 12 }, { "l_id": 13 } ]
  ```

* **Batch-update matching rows** with `select` (for example, scaling every Goomba in the table):

  ```json
  "select": [ { "match": { "name": { "equals": "Kuribo" } }, "values": { "scale_x": 1.5, "scale_y": 1.5, "scale_z": 1.5 } } ]
  ```

## Checking the patch

Validate all patches against the installed game tables:

```shell
lumalink check my-mod
```

LumaLink applies each patch and reports errors for:

* Unrecognized object class names
* Invalid or duplicate argument names
* Missing target rows in `set` or `remove`
* Duplicate `l_id` values in `add`

> [!NOTE]
> If a patch fails at runtime, Nebula skips that patch file, loads the stage without it, and explains why on the **Mods** page. Patches from other mods continue applying normally.

## Making a new galaxy

To build an entirely new galaxy, place full stage tables inside a new stage archive under `files/` (rather than `patches/`), then register the galaxy on the dome with LumaKit's `stage` module. For a complete walkthrough, see the "A new galaxy" guide bundled with LumaLink.

## Further reading

* [Patching game tables](patching-game-tables.md)
* [Table keys](../reference/table-keys.md)
* [Adding models](adding-models.md)
