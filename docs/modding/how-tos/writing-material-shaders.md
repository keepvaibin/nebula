---
title: Writing material shaders
shortTitle: Write material shaders
intro: Write a custom HLSL surface function for a model material with runtime-tunable parameters that compiles across Direct3D 12, Vulkan, and Metal.
contentType: how-tos
---

## About material shaders

Most custom models do not need custom shader code—standard glTF PBR properties and textures are sufficient. For more information, see [Adding models](adding-models.md#materials).

Write a material shader when a surface needs procedural or dynamic behavior driven by time, world position, or view angle—such as scrolling stripes, Fresnel edge glow, or animated surface patterns. You author a single HLSL `surface` function that outputs albedo, normal, roughness, metalness, emission, and alpha. Nebula integrates your output into its lighting, shadow, and fog pipelines automatically.

You write the shader once, and LumaLink compiles it for all Nebula graphics backends: Direct3D 12, Vulkan, and Metal.

> [!NOTE]
> The shader runs in the Original and Enhanced looks. The Ray Traced look does not run it: the model is traced with its glTF material, so give that material the colors, maps, metalness, and roughness players should see with ray tracing on. For more information, see [Customizing ray tracing](customizing-ray-tracing.md).

## Prerequisites

* LumaLink and an installed copy of Nebula. For more information, see [Installing LumaLink](../get-started/installing-lumalink.md).
* A mod containing a glTF model. For more information, see [Adding models](adding-models.md).

## Writing the shader

Each material shader consists of two files with matching base names under `assets/`:

```text
layers/base/assets/shaders/Stripes.shader.json
layers/base/assets/shaders/Stripes.hlsl
```

1. Declare the shader's parameters, texture slots, and required inputs in `.shader.json`:

   ```json
   {
     "stage": "material",
     "params": [
       { "name": "speed", "type": "float", "default": 0.5 },
       { "name": "tint", "type": "float4", "default": [1.0, 0.2, 0.1, 1.0] }
     ],
     "textures": [ { "slot": 0, "name": "paint" } ],
     "reads": [ "time" ]
   }
   ```

1. Implement `surface` in the companion `.hlsl` file:

   ```hlsl
   void surface(in SurfaceIn i, inout Surface s) {
       const float band = frac(i.uv0.x * 8.0 + i.time * speed);
       s.base = band < 0.5 ? tint.rgb : s.base * paint(i.uv0).rgb;
       s.roughness = 0.3;
   }
   ```

### The shader's description

| Field | Description |
|---|---|
| `stage` | Must be `"material"` |
| `params` | Array of shader parameters, each defining `name`, `type` (`float` or `float4`), and `default` |
| `textures` | Up to 8 texture bindings, each specifying `slot` (`0`–`7`) and `name` |
| `reads` | Optional extra inputs required by the shader: `normal`, `world_position`, `view`, and `time` |

### What the function reads

`SurfaceIn i` provides the following per-pixel inputs:

| Field | Description |
|---|---|
| `uv0`, `uv1` | Primary and secondary texture coordinates (`0` if absent on the mesh) |
| `color` | Interpolated vertex color |
| `normal` | Unit-length surface normal in view space (available only when `reads` includes `"normal"`) |
| `world_position` | Surface position in world space, in game units (available only when `reads` includes `"world_position"`) |
| `view` | Unit-length direction toward the camera in view space (available only when `reads` includes `"view"`) |
| `time` | Elapsed time in seconds (available only when `reads` includes `"time"`) |

Each entry in `params` is exposed as a global variable of its declared type (for example, `float speed` and `float4 tint`). Each entry in `textures` generates two sampling helpers: `NAME(uv)` for standard sampling and `NAME_level(uv, level)` for explicit mip-level sampling.

### What the function sets

`Surface s` arrives pre-populated from the host glTF material so you only need to modify the fields your shader overrides:

| Field | Initial value |
|---|---|
| `base` | `baseColorFactor` multiplied by vertex color (if present) |
| `alpha` | Alpha component of `baseColorFactor` |
| `normal` | Surface normal perturbed by the material's normal map (if present) |
| `roughness`, `metal` | Material factors multiplied by the metallic-roughness map |
| `emission` | `emissiveFactor` (unlit self-illumination) |

Colors use the `[0, 1]` range in Nebula's working color space.

> [!NOTE]
> When a material uses a custom shader, Nebula does not sample the glTF `baseColorTexture` or `emissiveTexture` automatically. Bind and sample any textures you need through the shader's `textures` list.

### What a shader can't do

To keep shaders portable across backends and prevent GPU hangs, `lumalink check` enforces strict resource and loop-bounding rules before compilation.

#### File size and disallowed keywords

A shader file is limited to **64 KB** and may only define `surface` and helper functions. Because Nebula manages all resource bindings, the validator rejects the following keywords, directives, and tokens with their exact line number:

* **Resource declarations:** `register`, `cbuffer`, `tbuffer`, `ConstantBuffer`, and any texture, sampler, or buffer types
* **Compute/memory qualifiers:** `groupshared`, `globallycoherent`
* **Preprocessor directives & attributes:** `#include`, `#pragma`, `#line`, `[[`
* **Token-pasting & digraphs:** `##`, `%:`, `<%`, and `%>` (rejected anywhere so the static loop analyzer can parse all tokens reliably)

#### Bounded loop rules

Because pixel shaders execute for every fragment, an unbounded loop can freeze the GPU. `lumalink check` statically counts loop iterations before compiling and enforces the following constraints:

| Rule | Requirement |
|---|---|
| Loop construct | Only `for` loops are allowed. `while` and `do` loops are rejected. |
| Counter bounds & step | The loop header must initialize its counter to an integer literal, compare it against an integer literal (`<`, `<=`, `>`, `>=`), and update it by a constant step (`++`, `--`, `+= k`, `-= k`). Example: `for (int i = 0; i < 16; i++)`. |
| Counter immutability | The loop body must never reassign the counter or pass it alone to an `out` or `inout` parameter. |
| Counter range safety | The counter's type must represent every value through one step past termination. Underflowing unsigned loops (such as `for (uint i = 3; i >= 0; i--)`) and pre-declared counters exceeding `2048` (where `half` loses integer precision) are rejected. |
| Macros | Loops inside `#define` macros—and `#define` identifiers inside a loop header or body—are rejected. |
| Iteration budget | Maximum **256 iterations** per individual loop, and **1,024 total iterations** per pixel across all loops (including nested loops and helper function calls). |

> [!TIP]
> You cannot bound a `for` loop directly by a shader `param`. Instead, loop up to a fixed compile-time maximum and exit early or skip extra iterations with an `if` check against your parameter.

## Using the shader on a material

Bind your shader to a glTF material via its custom properties (`extras`). Reference the shader by its path under `assets/` without the extension, provide parameter overrides, and map each shader texture name to a glTF texture index:

```json
"extras": {
  "nebula": {
    "shader": "shaders/Stripes",
    "params": { "speed": 1.0, "tint": [0.1, 0.4, 1.0, 1.0] },
    "textures": { "paint": 0 }
  }
}
```

* Omitted `params` use their defaults from `.shader.json`.
* Every texture declared in `.shader.json` must be mapped in `textures`.
* Materials using `KHR_materials_unlit` cannot use a material shader.

Validate and compile the shader across all backends:

```shell
lumalink check my-mod
```

LumaLink compiles the shader for Direct3D 12 (`dxc`) and for Vulkan and Metal (`glslang`), reporting any errors with the file, line number, and target backend. Shaders must compile cleanly on all backends—avoid Direct3D-only HLSL extensions such as templates.

## Changing a value while the game runs

Update shader parameters dynamically on an attached model using the `svc.content.model` service. Updated values persist until you call `set_param` again or a material color animation overrides that slot.

```lumascript
use svc.content.model as cm

on stage "EggStarGalaxy" {
    guard let mario = MarioAccess::getPlayerActor() else {
        return
    }
    let panel = cm.attach(mario, model "Panel", cm.Follow.Joint, "HandR", none)
    cm.set_param(panel, "Stripes", "speed", vec4(2, 0, 0, 0))
}
```

`cm.set_param` takes the model handle, material name, parameter name, and a `vec4` value (`float` parameters read the `.x` component). Targeting an unknown material or parameter logs `Content.MissingParam` in the mod log.

### Where a value is kept

Material parameters are stored in the material's 7 available float4 parameter slots (fewer if base material color registers already occupy slots). Values are stored at full floating-point precision without quantization. Exceeding the available slots fails validation and lists the overflowing parameters by name.

## Troubleshooting

| Error or note | Resolution |
|---|---|
| `Line LINE does not compile for RENDERER` | Fix the HLSL error reported by that backend's compiler at the indicated line. |
| `The shader was not compiled for RENDERER: no compiler was found` | Informational note: install Nebula via Nebula Setup so both `dxc` and `glslang` are available. |
| `A word the shader may not use` | Remove the disallowed HLSL keyword or directive; pass data via `params` and `textures`. |
| `The shader has no surface()` | Define `void surface(in SurfaceIn i, inout Surface s)`. |
| `A loop must be a for that counts its own counter` | Rewrite the loop as a constant-bounded `for` loop. If driven by a `param`, loop to a fixed cap and guard with `if`. |
| `A shader may not write ##` | Write identifiers out explicitly instead of using macro token pasting. |
| `The loop turns too many times` | Reduce sample counts or increase step size to stay within 256 iterations per loop and 1,024 per pixel. |
| `The material and the shader disagree` | Ensure every texture in `.shader.json` is bound and every material `params`/`textures` key matches the shader declaration. |
| `More parameters than fit` | Remove unused parameters or pack multiple scalar values into a single `float4`. |

## Further reading

* [Adding models](adding-models.md)
* [Services](../concepts/services.md)
* [Reading the mod log](reading-the-mod-log.md)
