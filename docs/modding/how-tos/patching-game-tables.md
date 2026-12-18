---
title: Patching game tables
shortTitle: Patch game tables
intro: Modify, add, or remove individual rows in game tables, stage placements, and other tabular files without replacing the entire file.
contentType: how-tos
---

## About table patches

Many Super Mario Galaxy data files are structured tables with named columns—including stage placements, scenario metadata, camera definitions, lighting parameters, animation lists, and message IDs.

Instead of replacing an entire table, Nebula mods apply row-level patches that modify, add, or remove specific entries while leaving untouched rows intact. Because patches operate per row, multiple mods can safely edit the same table. If two mods modify the same cell, the mod higher in load order wins, and the **Mods** page flags both mods.

## Inspecting a table and its rows

1. Search for the table's disc path in your imported game. For example, to find tables matching `EggStar`:

   ```shell
   lumalink list tables EggStar
   ```

1. Extract the table so you can inspect its columns and values:

   ```shell
   lumalink extract StageData/EggStarGalaxy.arc/jmp/placement/common/objinfo --output game-files
   ```

   LumaLink writes both the binary table and a human-readable `.json` export beside it.

1. Identify the table's key column (the column that uniquely identifies each row). For example, stage placement tables use `l_id`. For all table key rules, see [Table keys](../reference/table-keys.md).

## Writing a patch file

Save each patch as a JSON file at `layers/LAYER/patches/GAME-PATH.json`. For the `objinfo` table above in the `base` layer:

```text
layers/base/patches/StageData/EggStarGalaxy.arc/jmp/placement/common/objinfo.json
```

To scaffold a patch pre-populated with the correct table key, run `lumalink add patch` from your mod directory:

```shell
lumalink add patch StageData/EggStarGalaxy.arc/jmp/placement/common/objinfo
```

This creates the patch file with `"key": ["l_id"]` and an empty `set` array without overwriting existing patches. You can also generate starter patches from **Explore the game** in the LumaLink window. See [The LumaLink window](../reference/lumalink-commands/window.md#exploring-your-game).

A patch specifies its key column(s) and one or more operations:

```json
{
  "patch": 1,
  "key": ["l_id"],
  "set": [
    { "where": { "l_id": 12 }, "values": { "scale_x": 2.0, "scale_y": 2.0, "scale_z": 2.0 } }
  ],
  "add": [
    {
      "name": "Kuribo", "l_id": 9411,
      "pos_x": -3439.8, "pos_y": -13081.3, "pos_z": -15575.5,
      "dir_x": 0.0, "dir_y": 0.0, "dir_z": 0.0
    }
  ]
}
```

### Patch operations

Every operation field takes an array:

| Field | Behavior |
| --- | --- |
| `set` | Updates cells in a matching row. `where` identifies the row by key, and `values` sets the updated columns. |
| `add` | Inserts a new row whose key does not already exist. Omitted columns default to the table's typical value (such as `-1` for object arguments and `1` for scale). |
| `remove` | Deletes rows matching the specified keys. |
| `select` | Updates every row matching a column predicate (`equals`, `prefix`, or `glob`, such as `{ "name": { "glob": "Kuribo*" } }`). |
| `rows` | Replaces the entire table. Allowed only for keyless tables. |

Within a single mod, Nebula applies operations in strict order: `rows`, `remove`, `set`, `add`, `select`.

## Patching keyless tables

Some tables—such as keyframes, cutscene steps, and rail points—have no unique key column and are read sequentially. Address rows in these tables by zero-based index using `"#"`:

```json
{
  "patch": 1,
  "key": ["#"],
  "set": [ { "where": { "#": 3 }, "values": { "Speed": 12.0 } } ]
}
```

On keyless tables, `add` appends rows after the base game's entries, and `remove` is prohibited because deleting a row would shift indices for other mods' patches. Use `rows` when you need to replace the entire keyless table.

## Patching another mod's table

To patch a table introduced by another mod:

1. Add the target mod as a dependency:

   ```shell
   lumalink add need MOD-ID MOD-FOLDER
   ```

1. Place your patch at `layers/LAYER/patches/@MOD-ID/MOD-PATH.json`.

## Validating patches

Run `lumalink check MOD-FOLDER` to validate every patch against your imported game. LumaLink reports:

* Key columns that do not match the table's expected key.
* Unknown column names or mismatched value types.
* `set` or `remove` entries targeting a row that does not exist in the game.
* `add` entries whose key already exists.

For diagnostic codes, see [Validator rules](../reference/validator-rules.md).

At runtime, Nebula logs how many rows each `select` predicate matched. A `select` that matches zero rows records a note in the mod log.

## Further reading

* [Table keys](../reference/table-keys.md)
* [Placing objects in stages](placing-objects-in-stages.md)
* [About mod files and layers](../concepts/mod-files-and-layers.md)
