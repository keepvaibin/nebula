---
title: Adding models
shortTitle: Add models
intro: Replace an existing game model or add a custom 3D model from a glTF 2.0 file exported by Blender or another 3D editor.
contentType: how-tos
---

## About models in a mod

Nebula imports custom models from glTF 2.0 files (`.glb`, or `.gltf` alongside its external buffers and textures). When Nebula loads your mod, it cooks each glTF file into the native model format used by the game, so custom models render identically across all graphics backends with no runtime overhead.

You can use models in two ways:

* **Replace a game model:** Place your model at the target game model's path. Everywhere the game renders that model, it renders yours instead.
* **Add a new model:** Place your model in the mod's `assets/` directory, then reference it from your code or custom object definitions.

Running `lumalink check` cooks every model locally, catching invalid geometry, missing joints, or unsupported extensions before you distribute your mod.

## Prerequisites

* LumaLink and an installed copy of Nebula. For more information, see [Installing LumaLink](../get-started/installing-lumalink.md).
* An existing mod folder. For more information, see [Creating a mod](creating-a-mod.md).
* A 3D authoring tool that exports glTF 2.0, such as Blender.

## Exporting from your 3D tool

Configure your glTF 2.0 exporter with the following settings:

| Setting | Requirement |
|---|---|
| Format | glTF Binary (`.glb`) or glTF Separate (`.gltf` with accompanying `.bin` and texture files) |
| Coordinate system | `+Y` up, facing `+Z` (standard glTF defaults) |
| Scale | 1 meter equals 100 game units (a 1 m cube is 100 units on each side) |
| Geometry | Triangles only. Triangle strips and fans are triangulated automatically; points and lines are rejected. |
| Skin weights | Maximum of 4 joint influences per vertex |
| Textures | PNG or JPEG |

> [!NOTE]
> Keep the default glTF axis orientation and triangle winding order. Nebula converts them to the game's coordinate space automatically during cooking.

## Replacing a game model

1. Find the target model's archive and filename. For example, to list all game models whose paths contain `Kuribo`:

   ```shell
   lumalink list models Kuribo
   ```

   Each line shows a model path and its animation count, such as `ObjectData/Kuribo.arc/Kuribo.bdl: animations: 12`.

1. Add your `.glb` file at the same archive path, replacing the `.bdl` or `.bmd` extension with `.glb`:

   ```shell
   lumalink add file Kuribo.glb my-mod --at ObjectData/Kuribo.arc/Kuribo.glb
   ```

   LumaLink copies the file to `layers/base/files/ObjectData/Kuribo.arc/Kuribo.glb`.

1. Validate the mod:

   ```shell
   lumalink check my-mod
   ```

Your replacement overrides only the model file. All other files in the archive—animations, collision meshes, and sibling models—remain untouched.

> [!TIP]
> If an archive contains both `NAME.bdl` and `NAME.bmd`, name your file `NAME.bdl.glb` or `NAME.bmd.glb` to specify which model to replace.

### Keeping the game's joints

Game animations and gameplay code drive model skeletons by joint index and joint name. When you replace a game model, Nebula matches your skeleton's joints to the original model by name so every joint keeps its original index.

* **Required joints:** Every joint present in the original game model must exist in your model with the exact same name. Missing joints cause a validation error listing each missing name.
* **Extra joints:** You can include additional joints. They inherit transforms from their parent joints and are unaffected by original game animations.
* **Single-joint models:** If the original game model has only one joint (typical for static props and map parts), Nebula maps your model's root joint to it regardless of name.

> [!TIP]
> To replace Mario or Luigi, use `lumalink add character`, which handles joint matching automatically. For more information, see [lumalink add](../reference/lumalink-commands/add.md).

### Hiding a game model

To hide a game model without replacing its geometry, place a `NAME.model.json` file at the model's path containing:

```json
{ "hide": true }
```

The game preserves the model's skeleton—so animations, hitboxes, and gameplay logic continue working—while skipping rendering.

## Adding a new model

1. Copy the model into your mod's `assets/` directory:

   ```shell
   lumalink add asset Keeper.glb my-mod
   ```

   LumaLink copies the file to `layers/base/assets/Keeper.glb`. Pass `--at characters/Keeper.glb` to place it in a subdirectory.

1. Reference the model in LumaScript using `model "PATH"` (relative to `assets/`, without the file extension). The compiler verifies at build time that the asset exists. The following example uses LumaKit, so add it as a dependency first with `lumalink add need lumakit my-mod`:

   ```lumascript
   use kit.actor

   on start {
       actor.define(actor.Kind {
           name: "LumaKeeper"
           look: model "Keeper"
           idle_action: "Wait"
       })
   }
   ```

   The `name` field defines the object class name used in stage placement tables. For more information, see [Placing objects in stages](placing-objects-in-stages.md).

Nebula namespaces custom models as `MOD-ID:PATH`, preventing naming collisions with base game models or other mods.

### Attaching a model to an object

To render a custom model on an existing in-game actor, attach it to one of the actor's joints with LumaKit. First, add LumaKit to your mod's dependencies:

```shell
lumalink add need lumakit my-mod
```

For example, to attach a lantern model to Mario's right hand in Good Egg Galaxy:

```lumascript
use kit.actor

on stage "EggStarGalaxy" {
    if let mario = MarioAccess::getPlayerActor() {
        let held = actor.attach(mario, model "Lantern", "HandR")
    }
}
```

The attached model tracks the joint every frame and hides automatically whenever the parent actor is hidden. Pass a fourth offset argument to shift the model relative to the joint. The attachment persists until you call `held.remove()` or the parent actor is destroyed.

If the requested model does not exist in your mod or the base game, nothing is attached and Nebula logs a warning in the mod log.

## Changing an attached model while the game runs

With [`content.model`](../reference/services/content-model.md) 1.2 a script can move an attached model, hide one of its materials, put a picture on it and tint it. Keep the handle that `attach` gives you. It ends with its actor, so attach again in the next scene.

```lumascript
use svc.content.model as model
use svc.draw

var lamp: model.Model? = none

on frame {
    guard let player = MarioAccess::getPlayerActor() else { return }
    if lamp == none {
        lamp = model.attach(player, model "lamp", model.Follow.Actor, none, none)
        if let m = lamp {
            // Moved, turned and scaled, in the space the model follows.
            model.set_place(m, model.Pose { pos: vec3(150.0, 0.0, 0.0), rot: vec3(0.0, 45.0, 0.0), scale: vec3(1.5, 1.5, 1.5) })
            model.set_material_visible(m, "shade", false)
            // A picture in place of the one in the material's first texture slot.
            var pixels = b""
            for v in [255, 0, 0, 255, 0, 0, 255, 255, 0, 0, 255, 255, 255, 0, 0, 255] {
                pixels.push(v as u8)
            }
            if let picture = draw.texture_from_pixels(2, 2, pixels, 0) {
                model.set_texture(m, "paint", 0, picture)
            }
            // A glTF material's own colors.
            model.set_param(m, "paint", "base_color", vec4(0.2, 1.0, 0.2, 1.0))
        }
    }
}
```

For a glTF model, `set_param` takes these names:

| Name | Values read | Needs |
|---|---|---|
| `base_color` | red, green, blue | Any glTF material |
| `alpha` | the first value, 0 to 1 | A material with `alphaMode` `BLEND` or `MASK` |
| `emissive` | red, green, blue | A material exported with an `emissiveFactor` above 0, or an emissive texture |

To find where a joint of an actor is, ask `model.joint_pose(actor, "HandR")`. It gives the joint's position, turn and size in the world as the actor was last animated.

A library that hands a model to another mod calls `model.share(m)`, so the other mod can change its look. Only the mod that attached it can detach it.

## Levels of detail

The game swaps certain objects to simplified low-detail meshes when they are far from the camera. Low-detail models end with the exact uppercase suffix `Low`:

* **Replacing a game LOD model:** Replace `ObjectData/NAMELow.arc/NAMELow.glb` just like any other model replacement.
* **Adding a LOD model for a custom asset:** Place `assets/PATHLow.glb` alongside `assets/PATH.glb`. Nebula switches between the base and low-detail meshes automatically in stage zones that use distance LODs.

> [!WARNING]
> Including a `*Low.glb` asset without a matching base model in your mod fails validation.

## Sockets

A socket is a named attachment point on a model for spawning particle effects or attaching secondary models. To define a socket, create an empty node (a node with no mesh) named `socket:NAME` parented under the joint it should follow. Nebula cooks it into a joint named `NAME`.

Each socket name must be unique and must not match any existing joint name on the model.

## Billboards

A billboard node rotates automatically to face the camera. To mark a node as a billboard, add a custom property in its glTF `extras` object:

```json
"extras": { "nebula": { "billboard": "y" } }
```

* `"y"` rotates the node around its vertical axis only (cylindrical billboard).
* `"xy"` rotates the node on both axes to face the camera directly (spherical billboard).

## Special drawing passes

Some game objects re-render their models with custom override materials—for example, player lighting, reflections, and fade effects, flexible sphere deformation, or searchlight cones. Custom models opt into these passes by declaring them in the glTF file's top-level `extras`:

```json
"extras": { "nebula": { "passes": ["player"] } }
```

Supported pass names:

| Pass | Behavior |
|---|---|
| `"player"` | Enables player-specific lighting, reflection, and fade passes |
| `"flexible"` | Enables flexible sphere mesh deformation |
| `"search_light"` | Renders the model's first material as a searchlight cone |

Replacement models that keep the original game model's name inherit its drawing passes automatically and do not need this declaration. Unknown pass names are rejected by `lumalink check`.

## Materials

Nebula converts each glTF material into a native game material with PBR lighting support:

* **Base color:** `baseColorFactor` and `baseColorTexture`.
* **PBR maps:** Metallic-roughness, normal, emissive, and ambient occlusion maps, lit by Nebula's renderer (including ray tracing). For details on how glTF PBR properties map to ray tracing, see [Customizing ray tracing](customizing-ray-tracing.md).
* **Alpha modes:** `OPAQUE`, `MASK` (with `alphaCutoff`), and `BLEND`.
* **Face culling:** `doubleSided`.
* **UV transforms:** `KHR_texture_transform` on the base color texture with uniform X/Y scale (animatable via `KHR_animation_pointer`).
* **Material extensions:** `KHR_materials_unlit`, `KHR_materials_emissive_strength`, `KHR_materials_ior`, and `KHR_materials_transmission`.

Nebula supports `KHR_texture_transform`, `KHR_animation_pointer`, `KHR_mesh_quantization`, and the material extensions listed above. Models that list any other extension in `extensionsRequired` are rejected—disable unsupported extensions before exporting.

To drive material appearance with custom shader logic, see [Writing material shaders](writing-material-shaders.md).

## Animations

Every animation clip stored inside a model's `.glb` or `.gltf` file is cooked alongside the model. When replacing a game model, any clip sharing a name with an original game animation overrides that animation while leaving all other game animations intact. For more information, see [Adding animations](adding-animations.md).

## Collision

A glTF file named `NAME.kcl.glb` defines solid collision geometry rather than a rendered mesh. Place it beside the corresponding visual model in the same archive or in `assets/`.

Each material on the collision mesh defines a surface type via its glTF `extras`:

```json
"extras": { "Floor_code": 0, "Wall_code": 0, "Sound_code": 1, "Camera_id": -1, "Camera_through": 0 }
```

## Troubleshooting

`lumalink check` reports the exact file along with the offending mesh, joint, node, or material name:

| Error or note | Resolution |
|---|---|
| `The game's model has the joint "NAME", which this model lacks` | Add a joint named `NAME` to your skeleton, or rename an existing joint to match. |
| `ARCHIVE has no game model of this name` | You placed a file in `files/` where no base game model exists. Verify the path with `lumalink list models`, or move new models to `assets/`. |
| `ARCHIVE has both NAME.bdl and NAME.bmd` | Rename your file to `NAME.bdl.glb` or `NAME.bmd.glb` to specify which model to replace. |
| `The mesh weighs vertices on more than four joints` | Limit skinning weights to 4 joints per vertex in your 3D tool and re-export. |
| `The mesh has no normals` | Informational note: Nebula generates flat per-triangle normals. Export vertex normals for smooth shading. |
| `The file requires an extension Nebula does not read` | Disable the unsupported glTF extension in your exporter and re-export. |
| `A joint or material name has a letter the game's models cannot hold` | Rename joints and materials using ASCII letters, digits, and standard punctuation only. |

## Further reading

* [Adding animations](adding-animations.md)
* [Writing material shaders](writing-material-shaders.md)
* [Customizing ray tracing](customizing-ray-tracing.md)
* [Placing objects in stages](placing-objects-in-stages.md)
* [About mod files and layers](../concepts/mod-files-and-layers.md)
