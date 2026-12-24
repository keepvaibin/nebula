---
title: Customizing ray tracing
shortTitle: Customize ray tracing
intro: Understand how HD texture packs and custom glTF PBR models interact with Nebula's ray tracing pipeline, and override materials, emissive lights, water optics, and celestial lighting with TSV tables.
contentType: how-tos
---

## About ray tracing in mods

Nebula's ray tracing (RT) pipeline shades every surface in the game using physical material properties, real area and celestial light sources, and physically modeled water optics. Most asset mods work in ray tracing automatically, and mods can fine-tune RT behavior further by shipping tab-separated override tables under `merge/NebulaData/`.

How each kind of mod interacts with ray tracing:

* **HD texture packs:** Automatically replace base color (albedo) textures in both rasterized and ray-traced rendering.
* **Custom glTF 2.0 models:** Automatically bring PBR properties (`baseColorFactor`, `metallicFactor`, `roughnessFactor`, `normalTexture`, `emissiveFactor`, and supported glTF extensions) straight into the ray tracer.
* **A mod's own material shaders (`shaders/`):** Drawn in the Original and Enhanced looks only. The Ray Traced look does not run a mod's `surface()` function: the model is traced with its glTF material instead. Give that material the colors, maps, metalness, and roughness you want players to see with ray tracing on.
* **RT override tables (`merge/NebulaData/*.tsv`):** Override surface substances, emissive glow emitters, water optics, and stage sky/celestial lighting on a per-row basis without conflicting with other mods.

## Prerequisites

* LumaLink and an installed copy of Nebula. For more information, see [Installing LumaLink](../get-started/installing-lumalink.md).
* An existing mod folder. For more information, see [Creating a mod](creating-a-mod.md).

## How HD texture packs work in ray tracing

Whether you package textures inside a `.luma` mod under `layers/<layer>/textures/` or convert a Dolphin texture pack with `lumalink convert`, replacement `.png` and `.dds` files work automatically when ray tracing is enabled:

* **Base color (albedo) replacement:** Nebula swaps the diffuse/albedo texture sampled at ray hits using your mod's higher-resolution PNG or DDS texture (whether named with Nebula `<model>/<texture>` paths or Dolphin `tex1_...` hashes). Custom mipmaps (`_mip1`, `_mip2`, and `_arb`) are preserved.
* **Physical shading stays intact:** Roughness, metalness, clear coat, subsurface scattering, and emission continue to come from Nebula's physical substance table for that surface, so an HD coin texture still reflects like gold and an HD grass texture still shades like foliage.
* **Dolphin PBR companion maps are not loaded:** Nebula loads color/albedo textures only from `textures/`. Companion maps commonly shipped in Dolphin packs—such as `_nrm`, `_spec`, `_rough`, `_metal`, and `_emis`—along with external material description files are skipped (and listed in the conversion report by `lumalink convert`).

> [!TIP]
> To change how a retextured game surface responds to ray-traced lighting (for example, adjusting roughness, switching a surface to a different metal, or adding a clear coat), add a row to `merge/NebulaData/Materials.tsv`. To supply custom per-pixel normal, metallic-roughness, or emissive maps, author a glTF 2.0 model replacement instead.

## How custom glTF 2.0 models work in ray tracing

When you add or replace a model using a glTF 2.0 file (`.glb` or `.gltf`), Nebula reads its PBR material properties directly during cooking and converts them into ray-tracing surface records—no manual RT table entry is required.

| glTF property or extension | Effect in ray tracing |
|---|---|
| `baseColorFactor` & `baseColorTexture` | Multiplied together at ray hit for surface albedo |
| `metallicFactor` & `metallicRoughnessTexture` (B channel) | Controls conductor vs. dielectric reflectance (`metallic >= 0.5` classifies as metal; factor is multiplied by the texture's mean) |
| `roughnessFactor` & `metallicRoughnessTexture` (G channel) | Controls specular lobe spread (multiplied by the texture's mean, clamped to `0.0`–`0.94` so rough dielectrics retain physical Fresnel) |
| `normalTexture` (and `scale`) | Supplies tangent-space normal detail for ray-traced lighting and reflections |
| `emissiveFactor`, `emissiveTexture`, & `KHR_materials_emissive_strength` | Emits self-illumination; dominant emission classifies the surface as emissive |
| `KHR_materials_unlit` | Treats base color as unlit emission |
| `KHR_materials_ior` & `KHR_materials_transmission` | Drives refractive index and glass/transmissive ray transport (`BLEND` + transmission classifies as glass) |
| `alphaMode` & `doubleSided` | Configures `OPAQUE`, `MASK` (alpha cutout), `BLEND` (translucent), and two-sided ray hits |

> [!NOTE]
> If you add a new native `.bdl` or `.bmd` model directly in `files/` without an entry in `merge/NebulaData/Materials.tsv`, `lumalink check` logs Note `L317` and Nebula assigns default surface properties inferred from its textures.

## Overriding ray tracing with `merge/NebulaData/` tables

To customize how specific game surfaces, glowing objects, water bodies, or stage skies behave in ray tracing, place tab-separated value (`.tsv`) files inside your layer's `merge/NebulaData/` directory:

```text
layers/base/merge/NebulaData/
  Materials.tsv
  Glow.tsv
  Water.tsv
  Celestial.tsv
```

### Common TSV rules

All four tables share the same strict parser used by both `lumalink check` and Nebula's cook step:

* **Encoding and size:** UTF-8 text (optional BOM allowed), maximum **8 MiB** per file.
* **Delimiters and comments:** Columns are separated by tab characters (`\t`). Blank lines and lines starting with `#` are ignored. Rows may omit trailing empty cells.
* **Header names:** Column names are case-insensitive and treat spaces and underscores identically (`seen on` and `seen_on` are equivalent).
* **No silent fallbacks:** Out-of-range values, invalid enums, unknown columns, or duplicate keys fail validation (`L311`–`L315`) with exact line and column numbers.

### Overriding surface materials (`Materials.tsv`)

`merge/NebulaData/Materials.tsv` assigns physical substances and per-property tweaks to game surfaces.

#### `Materials.tsv` columns

| Column | Required | Format | Description |
|---|---|---|---|
| `signature` | Optional* | 16 hex digits | Material signature hash matching all copies of a material across models |
| `only` | Header required* | `model` or `model/material` | Restricts the row to one model stem or one `model/material` pair |
| `substance` | Required | Substance name | One of the 77 built-in physical substances listed below |
| `set` | Optional | Space-separated `key=value` | Fine-tunes individual parameters on top of the chosen substance |
| `state` | Optional | `proposed` \| `verified` | Review status metadata |
| `reason` | Optional | Text | Documentation note explaining why the override exists |
| `seen on` | Optional | Text | Reference `model/material` examples |

\* Every row must fill at least one of `signature` or `only`, plus `substance`.

#### `Materials.tsv` example

```tsv
only	substance	set	reason
kuribo/KuriboBody	fur	rough=0.85	softer Goomba fur
coin/CoinMat	gold	rough=0.12	polished gold coin
```

#### Allowed substance names

Every `substance` cell must be one of these **77 exact names**:

| Category | Substances |
|---|---|
| Foliage & flora *(soft)* | `grass`, `leaf`, `leaf-waxy`, `petal` |
| Terrain, stone & wood | `earth`, `sand`, `mud-wet`, `rock`, `rock-wet`, `brick`, `tile`, `marble`, `wood`, `wood-varnished` |
| Metals *(metal)* | `chrome`, `steel`, `steel-brushed`, `iron`, `gold`, `silver`, `brass`, `copper` |
| Paints, plastic & rubber | `painted-metal`, `lacquer`, `paint-matte`, `plastic`, `rubber` |
| Cloth & paper *(soft)* | `cotton`, `felt`, `satin`, `leather`, `paper` |
| Organic, skin & creatures | `skin` *(soft)*, `skin-smooth` *(soft)*, `hair` *(soft)*, `fur` *(soft)*, `feather` *(soft)*, `chitin`, `bone`, `eye`, `membrane` *(soft)*, `wing-scales` *(soft)*, `ghost` *(soft, 0–6 cd/m²)* |
| Food *(soft)* | `fruit-skin`, `fruit-flesh`, `cake`, `cream` |
| Glass, gems & ice | `glass` *(solid)*, `glass-pane`, `glass-frosted`, `gem` *(solid, 0–80 cd/m²)*, `topaz` *(solid, 0–80 cd/m²)*, `jade`, `ice` *(solid)*, `ice-frosted`, `snow` |
| Liquids, water & clouds | `honey` *(0–10 cd/m²)*, `slime` *(0–30 cd/m²)*, `bubble`, `water` *(solid)*, `foam`, `cloud`, `jelly` *(0–30 cd/m²)*, `air` *(0–50 cd/m²)* |
| Lava, stars & emitters | `lava` *(300–3000 cd/m²)*, `lava-crust` *(0–300 cd/m²)*, `ember` *(50–1500 cd/m²)*, `star` *(80–400 cd/m²)*, `luma` *(5–40 cd/m²)*, `lamp` *(200–5000 cd/m²)*, `panel` *(5–400 cd/m²)*, `energy` *(50–3000 cd/m²)*, `glow-card` *(5–400 cd/m²)*, `mark` *(100 cd/m²)*, `sky` *(0–50000 cd/m²)* |
| Special | `dark-matter` *(soft, 0–30 cd/m²)*, `not-drawn` |

> [!WARNING]
> **Physical nature constraint (`L313`):** You cannot reassign a base game surface whose nature is *soft* (foliage, wings, cloth, skin, hair, fur, food, or ghost) to a *metal* or *solid* (glass, gem, topaz, ice, water) substance, nor apply `f0=art` to a *soft* substance.

#### Allowed `set` overrides

Separate multiple overrides with spaces (for example, `rough=0.25 coat=0.8 coat_rough=0.1`):

| Key | Accepted value | Notes |
|---|---|---|
| `rough` | `0.0`–`1.0` | Perceptual surface roughness |
| `aniso` | `-1.0`–`1.0` | Anisotropic highlight direction |
| `brush` | `0.0`–`1.0` | Brushed anisotropy strength |
| `coat` | `0.0`–`1.0` | Clear coat weight |
| `coat_rough` | `0.0`–`1.0` | Clear coat roughness |
| `spread` | `0.0`–`1.0` | Thin-sheet transmission scatter spread |
| `film` | `0.0`–`4000.0` | Thin-film interference thickness in nanometers |
| `depth` | `0.0`–`4095.0` | Volumetric absorption distance in game units (cm) |
| `emission` | Number (`cd/m²`) | Must fall within the substance's emission range shown above (non-emissive substances allow `0` only; upper bound `65408.0`; out-of-range triggers `L312`) |
| `albedo` | `r,g,b` (`0.0`–`1.0`) | Linear albedo override; rejected with `L312` if all channels `< 0.02` or any channel `> 0.9` |
| `through` | `r,g,b` (`0.0`–`1.0`) | Transmitted color tint |
| `f0` | `art` | Valid only on *metal* substances to tint metal reflectance from the texture (`L313` on *soft*, `L312` on other non-metals or numeric values) |
| `wet` | `mask` | Enables wetness mask modulation |
| `proxy` | `tube` \| `ring` \| `spot` \| `quad` | Analytical light proxy geometry |

### Overriding emissive lights (`Glow.tsv`)

`merge/NebulaData/Glow.tsv` turns models into real ray-traced light emitters that cast light onto nearby geometry.

#### `Glow.tsv` columns

| Column | Required | Format | Description |
|---|---|---|---|
| `only` | Required | Model file stem (lowercase) | Target model (for example, `coin`, `powerstar`, `grandstar`) |
| `colour` | Required | `own` \| `r g b` (`>= 0`) | Light color; `own` derives the color from the material's bright art |
| `candela` | Required | Number (`>= 0`) | Luminous intensity in candela (reference scale: coin glint `50`, Power Star `1000`, Grand Star `2500`) |
| `spot` | Optional | `inner outer` (`0 < inner <= outer <= 90`) | Spotlight cone half-angles in degrees; omit for an omnidirectional light |
| `note` | Optional | Text | Documentation note |

#### `Glow.tsv` example

```tsv
only	colour	candela	spot	note
coin	1.0 0.80 0.25	75		brighter gold coin glint
powerstar	1.0 0.90 0.40	1200		stronger Power Star glow
```

### Overriding water optics (`Water.tsv`)

`merge/NebulaData/Water.tsv` tunes the visual medium and wave intensity of existing water bodies in a stage.

#### `Water.tsv` columns

| Column | Required | Format | Description |
|---|---|---|---|
| `stage` | Required | Stage name | Target galaxy or stage name (for example, `HeavenlyBeachGalaxy`) |
| `body` | Required | `Kind` or `Kind:label` | Water body ID from the stage's `FluidBodies.tsv` (for example, `Bowl`, `River:main`, `Pool:Spring`) |
| `fluid` | Optional | `water` | If specified, must be `water` (`L314` rejects non-water fluids such as lava or honey) |
| `medium` | Optional | `sea` \| `pool` \| `spring` \| `river` \| `globe` | Optical medium preset controlling clarity and color absorption |
| `waves` | Optional | `0.0`–`1.0` | Wave amplitude multiplier relative to open sea |
| `note` | Optional | Text | Documentation note |

#### `Water.tsv` example

```tsv
stage	body	fluid	medium	waves	note
HeavenlyBeachGalaxy	Bowl	water	sea	0.35	calmer lagoon waves
```

> [!NOTE]
> `Water.tsv` modifies existing water bodies only. Naming a `body` that does not exist in the stage's `FluidBodies.tsv`—or targeting a non-water fluid—fails validation with `L314`.

### Overriding sky and celestial lighting (`Celestial.tsv`)

`merge/NebulaData/Celestial.tsv` defines stage exposure, sky dome orientation, suns, moons, glowing planets, interior window portals, and lighting phase multipliers.

#### `Celestial.tsv` columns

| Column | Required | Format | Description |
|---|---|---|---|
| `stage` | Required | Stage name (`< 32` chars) | Galaxy or stage name |
| `row` | Required | Row type | `stage`, `interior`, `sun`, `moon`, `lava-sun`, `planet-shine`, `galaxy-core`, `sky-sun`, `portal`, or `phase` |
| `toward` | Bodies & portals | Unit `x y z` \| `mesh` | Unit vector toward the light (length within `1.0 ± 0.002`), or `mesh` for a painted sky body |
| `radius` | Bodies & portals | `0.1`–`89.0` (strictly `> 0`) | Angular radius in degrees controlling disc size and shadow softness |
| `light` | Bodies, portals & phases | `r g b` (`>= 0`) | Linear RGB illuminance in lux (`314` on white = `100 cd/m²`), or multiplier for `phase` |
| `of` | Context-dependent | Text | `stage`/`interior`: space-separated sky model names; body: `sky_model/material`; `phase`: phase ID (`1`–`4`) |
| `turn` | Optional | `x y z` degrees | Sky dome Euler rotation about X, Y, then Z |
| `exposure` | Required on `stage`/`interior` | `low high` (`1.0`–`10000.0`, `low <= high`) | Auto-exposure luminance bounds in `cd/m²` |
| `sky` | Optional | `0.0`–`10000.0` (`0.0`–`100.0` on `phase`) | Sky white luminance in `cd/m²` (or multiplier on `phase`) |
| `note` | Optional | Text | Documentation note |

#### Stage structure and limits

Each stage must open with a `stage` (outdoor) or `interior` (enclosed room) row immediately followed by its child rows:

* **Outdoor (`stage`):** Allows up to **4 celestial bodies** (`sun`, `moon`, `lava-sun`, `planet-shine`, `galaxy-core`, `sky-sun`) and **at most 1** `sun` or `sky-sun` (a second triggers `L315`). Cannot contain `portal` rows.
* **Interior (`interior`):** Allows up to **8 `portal` rows** (light openings such as windows). Cannot contain outdoor celestial bodies.
* **Phases (`phase`):** Up to **4 unique phases** (`of` set to positive integers `1`–`4`) per stage.
* **Painted sky bodies:** Setting `toward` to `mesh` requires `of` to reference `<sky_model>/<material>`, where `<sky_model>` is listed in the parent `stage` row's `of` column.

#### `Celestial.tsv` example

```tsv
stage	row	toward	radius	light	of	turn	exposure	sky	note
EggStarGalaxy	stage				vrorbit	30 43.3123 0	50 120		Good Egg lighting
EggStarGalaxy	sun	-0.5963 0.4898 -0.636	1	314 305 290	vrorbit/Sun_Mat_v				warm orbital sun
```

### Backward-compatible legacy `Rt*.tsv` filenames

Mods authored for earlier Nebula 2.0 ray-tracing releases may still ship legacy table names under `merge/NebulaData/`:

| Legacy filename | Current equivalent | Compatibility behavior |
|---|---|---|
| `NebulaData/RtMaterials.tsv` | `NebulaData/Materials.tsv` | `model`/`material` map to `only`, `class`/`kind` map to `substance`, `roughness` maps to `set rough=`, `thickness` maps to `set depth=`, and `note` maps to `reason`. Obsolete columns (`metal`, `ior`, `emission`, `debake`, and others) are ignored with Note `L316`. |
| `NebulaData/RtGlow.tsv` | `NebulaData/Glow.tsv` | Headerless 4-column table (`model`, `colour`, `candela`, `spot`; `own` is case-sensitive in legacy files). Positive non-prefixed rows convert to `Glow.tsv`. |
| `NebulaData/RtWater.tsv` | `NebulaData/Water.tsv` | `model`/`material` map to `body`, `wave scale` maps to `waves`, and `twin backface` is ignored with Note `L316`. |
| `NebulaData/RtStages.tsv` | `NebulaData/Celestial.tsv` | `stage`, `exposure low`, `exposure high`, and `note` convert; removed atmosphere/sun-gain columns emit Note `L316`. |
| `NebulaData/RtEffects.tsv` | *(Removed)* | Still parsed for backward compatibility; obsolete columns emit Note `L316`. |

Legacy files remain valid and do not block loading, but new mods should author `Materials.tsv`, `Glow.tsv`, `Water.tsv`, and `Celestial.tsv` directly.

## Validation rules and load-order priority

Run `lumalink check my-mod` to validate all RT tables against Nebula's exact rules:

| Code | Level | Meaning |
|---|---|---|
| `L311` | Error | Structural or syntax error: non-UTF-8 text, file over 8 MiB, missing/unknown/duplicate column, extra cells, malformed value, duplicate row key, child row before its stage opener, or exceeding celestial body/portal/phase limits. |
| `L312` | Error | Out-of-range physical value: `albedo` outside `0.02`–`0.9`, `emission` outside the substance's allowed range, or disallowed `f0` value. |
| `L313` | Error | Invalid material nature: changing a *soft* game surface (leaf, wing, cloth, skin, hair, fur, food, ghost) to a *metal* or *solid* substance, or setting `f0=art` on a *soft* surface. |
| `L314` | Error | Invalid water target: `Water.tsv` names a `body` not found in the stage's `FluidBodies.tsv`, or targets a non-water fluid. |
| `L315` | Error | Invalid celestial light: `toward` is not a valid unit vector (length outside `1.0 ± 0.002`), or a stage defines more than one `sun`/`sky-sun`. |
| `L316` | Note | Legacy `Rt*.tsv` column mapped to a current column or skipped because it is no longer used. The mod still works. |
| `L317` | Note | A new native model in `files/` has no matching row in `Materials.tsv`; Nebula assigns default surface properties from its textures. |
| `L318` | Note | Two enabled mods define the same table row key; the mod higher in the load order wins. |

### How load-order priority resolves conflicts

RT tables merge **row by row** rather than replacing entire files, so multiple mods can customize different surfaces, glowing models, water bodies, or stages at the same time. Each table matches rows case-insensitively by key:

| Table | Row key |
|---|---|
| `Materials.tsv` | `(signature, only)` |
| `Glow.tsv` | `only` |
| `Water.tsv` | `(stage, body)` |
| `Celestial.tsv` | `stage` |

When multiple layers or mods override the same row key:

1. **Base game tables** load first as defaults.
1. **Later layers** within a single mod override earlier layers in that mod.
1. **Higher-priority mods** in the player's load order override lower-priority mods (and Nebula logs an `L318` note naming both mods and the winner).

Rows from legacy `RtMaterials.tsv` and `RtGlow.tsv` participate in the same row-key conflict resolution as `Materials.tsv` and `Glow.tsv`.

## Further reading

* [Adding models](adding-models.md)
* [Converting existing mods](converting-existing-mods.md)
* [Validator rules](../reference/validator-rules.md)
* [About mod files and layers](../concepts/mod-files-and-layers.md)
