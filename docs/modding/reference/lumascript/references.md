---
title: References to game objects
shortTitle: References to game objects
intro: How Nebula validates and resolves named content references, substitutes placeholders for missing assets, and logs codes 620–699.
contentType: reference
---

## About references to game objects

Mods reference models, textures, particle effects, sounds, messages, files, and actor classes by name. This page explains how Nebula checks and resolves those references, what placeholders appear when an asset is missing, and the mod log codes `620`–`699`.

## What a reference is, and the one rule

A **reference** is any name in a mod that must resolve to a target in the base game files, the mod's bundled files, a declared dependency under `needs`, or a class registered by mod code at startup.

**Core rule:** An unresolved reference never crashes or halts the game. The mod stays active, Nebula substitutes a typed placeholder where one exists, and the mod log records a single `Error` entry identifying the mod, file, line (or JSON pointer), asset kind, requested name, and search scope. Text keys have no placeholder substitution.

Unbuildable mod assets—such as a model referencing a missing image or a corrupt texture file—are treated separately: `lumalink check` and `lumalink pack` reject the mod with `L804` and the cooker's error message. At runtime startup, the cooker skips the broken file, logs the `L804` error under source `COOK`, applies all remaining valid files in the mod, and lets downstream references to the skipped asset fall back to the appropriate missing-asset placeholder (such as code `621` for a missing model).

## The kinds, and who resolves each

| Kind | Where it is written | Resolves against | Checked by |
|---|---|---|---|
| Model texture | glTF image references (embedded or relative URI in the mod) | Mod files | Validator (`L600`–`L619`) |
| Material texture or shader program | Material source or shader name | Mod files, game shader programs, and mod shaders | Validator (`L620`–`L649`) |
| Particle texture or effect particle | Effect source | Mod files and game particle textures by name | Validator (`L650`–`L669`) |
| Joint | Effect/socket joint binding or character joint mapping | Target model (game or mod) | Validator (`L600`–`L619` and `L650`–`L669`) |
| Animation | Actor animation name | Model archive | Validator (`L670`–`L679`) |
| Sound | Sound identifier | Game sound table and mod sounds | Validator (`L680`–`L689`) |
| Text | Message ID (placement message or layout text) | Game message tables (per language) and mod message entries | Validator (`L690`–`L699`) |
| Object class | Placement row class name | Game actor factory (metadata) and mod-defined classes | Validator (`after_start` entry for non-game classes), then Nebula after mod startup |
| File | Whole-file replacement or patch target (`luma.json`) | Game archive store | Validator (`L302`) |
| Runtime-computed name | `assets`, `draw`, `audio`, and LumaKit API calls accepting names | Target matching the asset kind | Runtime call itself, plus validator for compiler-lifted literal names |

Every reference rule emits findings carrying `kind`, `found` (the unresolved name), and `expected` (where Nebula searched) as structured parameters so the placeholder resolver can act directly on the stored report without re-running validation.

## When the game resolves

- **At import and startup:** The validator runs all reference rules against the game store, game metadata, and installed mods. Game metadata is loaded from the `luma` folder beside the Nebula executable (`versions/<v>/luma` for installed builds), matching `lumalink --names`: function tables, `luma_types.json`, `luma_services.json`, and `smg_game.luma-placement.json` (`LumaValidateInput`: `names`, `types`, `services`, `placement`). If that folder is absent (such as in a bare dev build), metadata-dependent rules are skipped; invalid metadata is reported on `stderr` and treated as absent. Findings appear in the mod log under source `VALIDATOR` on the title summary. Startup reuses cached results for archive-internal rules while re-running rules that inspect the game store or sibling mods so game updates or removed dependencies are caught immediately.
- **After mod startup (object classes):** Every stage placement row (`jmp/Placement/<layer>/` or `jmp/MapParts/<layer>/`, excluding `StageObjInfo`, whether from patch `add`/`rows`/`set`/`select` or a full table in `files/`) specifies an actor class name. Any class absent from both the game factory list (`factory` in placement metadata) and the planet table—and not instantiated by shape (`ShapeModelNo != -1`)—may be registered dynamically by mod code. The validator records it in the report as an `after_start` entry (recording class name, file, and line or 1-based row number) and marks it deferred (`L403`, `Missing.AfterStart`; or `Missing.Classes` if no factory list was provided). Once all mods finish `start` and before any scene loads, the host invokes `luma_refs_check_after_start` (`luma_refs.h`) once to query the live factory (including all mod-defined classes). Planet names are resolved directly by the validator from the merged planet table (`PlanetName` rows across full tables and patches). Any unresolved class logs `Content.MissingClass`, and placements of that class spawn the placeholder object.
- **Eager resolution:** Content references are never resolved lazily during gameplay. By the time the title screen appears, every enabled mod's content reference is either resolved or assigned a placeholder, and stages read those precomputed decisions directly.

## Placeholders

The placeholder actor loads `ObjectData/NebulaPlaceholder.arc` (`NebulaPlaceholder`) from the cooked game store.

| Kind | Placeholder | Provided by |
|---|---|---|
| New model (not replacing a game object) | `nebula:placeholder/model`: 100-unit cube with a magenta-and-black checker pattern and a white `?` on each face | Nebula when `content.model` receives an unknown name (unreadable mod model files are rejected with `L804` instead) |
| Replacement model (overriding a game object) | Original base game model | Cooker retains the original game asset and omits the broken mod file while keeping the mod's other files active |
| Texture | `nebula:placeholder/texture`: opaque 64×64 magenta-and-black 8-pixel checker | `draw` service for unknown texture names (missing glTF images are rejected at cook time with `Cook.Material.MissingTexture`, `L804`) |
| Material program | Default lit shader using the material's base color (never an empty/missing pass) | Nebula when the requested program is unavailable at load (startup fails if the shader compiler itself is missing) |
| Particle effect | `nebula:placeholder/effect`: slow 50-unit ring of 8 white and magenta sparks at the binding point | Nebula when an effect name fails to resolve |
| Particle texture | Texture placeholder | Cooker |
| Joint | Model root joint | Nebula at bind time |
| Animation | Bind pose (new mod actor) or base game animation of the same name (replacement) | Nebula when the animation starts |
| Sound | `nebula:placeholder/sound`: soft 120 ms two-note chime (`NebulaData/PlaceholderSound.nsfx`, cooked from `data/placeholder/sound.wav`) on the requested position and bus (plays once if used as music) | `audio` service for unknown names passed to `play`, `play_at`, or `music` (unknown built-in sound table entries in `game_play` return `LUMA_E_NOT_FOUND`) |
| Text | None (missing message IDs are not substituted) | |
| Object class | Placeholder object displaying `nebula:placeholder/model` | Nebula after mod startup |

- Placeholder sources live under `data/placeholder/` in Nebula and are cooked into the store during import. Missing placeholder assets abort startup so a placeholder itself can never be missing.
- Placeholders render and play through the same pipelines as real assets with equivalent cost.
- Each placeholder corresponds to a specific reference and logs its diagnostic entry. The test harness captures `placeholder {"mod", "kind", "found", "file", "line"}` facts on first use.

## The call

When `content.model`, `content.fx`, `draw` texture lookups, or `audio` calls (`play`, `play_at`, `music`) receive an unknown name, they:

- Return the placeholder handle with `LUMA_OK` so execution continues uninterrupted and the placeholder renders or plays.
- Report the corresponding content diagnostic code via `report`, including the caller's `file` and `line` (supplied automatically by LumaScript, or via `__FILE__` and `__LINE__` in C mods), deduplicated per `(mod, file, line, code)`.

## Mod log codes 620 to 699

| Code | Row | English | Args |
|---|---|---|---|
| 620 | `Content.MissingClass` | `{mod}: {file} places "{found}", which no mod made; a placeholder stands there.` | file, found |
| 621 | `Content.MissingModel` | `{mod}: there is no model "{found}"; a placeholder is drawn instead.` | found |
| 622 | `Content.MissingTexture` | `{mod}: there is no texture "{found}"; a checker is drawn instead.` | found |
| 623 | `Content.MissingEffect` | `{mod}: there is no effect "{found}"; placeholder sparks are shown instead.` | found |
| 624 | `Content.MissingSound` | `{mod}: there is no sound "{found}"; a chime plays instead.` | found |
| 625 | `Content.MissingText` | `{mod}: there is no text "{found}".` | found |
| 626 | `Content.MissingJoint` | `{mod}: {model} has no joint "{found}"; its root is used.` | model, found |
| 627 | `Content.MissingAnimation` | `{mod}: {model} has no animation "{found}".` | model, found |
| 628 | `Content.MissingProgram` | `{mod}: the material "{found}" has no program for {renderer}; it is drawn plainly.` | found, renderer |
| 629 | `Content.MissingMaterial` | `{mod}: {model} has no material "{found}".` | model, found |
| 640-669 | Effects | See [Adding particle effects](../../how-tos/adding-particle-effects.md). | |
| 670 | `Content.EventPastEnd` | `{mod}: the event "{found}" of {clip} is at frame {frame}, after its last frame {last}, so it never plays.` | found, clip, frame, last |
| 671 | `Content.MissingParam` | `{mod}: the material "{material}" of {model} has no shader parameter "{found}".` | model, found, material |
| 672 | `Content.MissingFont` | `{mod}: the font {found} is not there or cannot be read; the message font is used instead.` | found |
| 673 | `Content.MissingMovie` | `{mod}: there is no movie "{found}"; nothing is played.` | found |
| 674 | `Movie.NoScene` | `{mod} called {where} while no stage with a movie player was running; it did nothing.` | where |
| 675 | `Movie.NotMovie` | `{mod}: {where} was given "{found}", which is not a cooked movie; nothing is played.` | where, found |
| 676-699 | Reserved | Reserved for future content subsystems (3.2–3.13). | |

## No mod, no cost

When no mods are enabled, Nebula reads no reference reports, loads no placeholder assets (placeholders stay dormant in the store until needed), and skips `luma_refs_check_after_start`.

## Further reading

* [LumaScript reference](index.md)
