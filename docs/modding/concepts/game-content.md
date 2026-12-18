---
title: About game content in mods
shortTitle: Game content
intro: Learn which types of game assets a mod can include, which source formats Nebula accepts, and how Nebula converts them into native game data.
contentType: concepts
---

## About content

Mods ship game assets in standard source formats: glTF models, PNG textures, WAV audio, and JSON definitions. When Nebula starts, it converts each source file into the game's native binary format and caches the result alongside the game files.

Because the engine loads, renders, and plays mod assets through the exact same pipelines as built-in assets, custom models carry no extra rendering overhead and work across every supported renderer.

> [!NOTE]
> Nebula caches prepared assets between launches, so unchanged files are converted only once. If a source file fails conversion, Nebula disables that mod for the session and records the failing file and reason in the mod log in the player's language.

## Supported content types

| Content | Source format | Output | More information |
| --- | --- | --- | --- |
| Models | glTF (`.glb`, `.gltf`) with PNG or KTX2 textures | Native game model with materials and skeleton joints | [Adding models](../how-tos/adding-models.md) |
| Animations | Animation clips inside a glTF model | Native clips for joints, texture transforms, colors, and texture swaps | [Adding animations](../how-tos/adding-animations.md) |
| Materials | HLSL source with a `.shader.json` descriptor | Compiled material shaders for every renderer | [Writing material shaders](../how-tos/writing-material-shaders.md) |
| Particle effects | JSON | Native particle definitions | [Adding particle effects](../how-tos/adding-particle-effects.md) |
| Sounds and music | WAV, FLAC, or Ogg Vorbis with a `.sound.json` descriptor | Sound effects and streaming music | [Adding sounds and music](../how-tos/adding-sounds-and-music.md) |
| Screens and fonts | Layout JSON, PNG, TrueType, and OpenType fonts | Native UI layouts and fonts | [Adding screens and fonts](../how-tos/adding-screens-and-fonts.md) |
| Stages | Placement table patches and collision models | Modified stage placements or new stages | [Placing objects in stages](../how-tos/placing-objects-in-stages.md) |
| Text | Message patches | Localized lines in game message files across supported languages | [Changing Nebula's text](../how-tos/changing-nebulas-text.md) |
| Movies | WebM or MP4 | Full-screen or model-projected video | [A video in a galaxy](../tutorials/a-video-in-a-galaxy.md) |
| Textures | PNG or DDS, matched by game texture name | Replacements for built-in textures | [About mod files and layers](mod-files-and-layers.md) |

## Replacing or adding content

You can either replace existing game assets or introduce new ones depending on where you place files inside a layer:

* **Replace existing content:** Place the file at the matching game path under `files/`, such as `files/ObjectData/Kuribo.arc/Kuribo.glb`. Nebula loads your asset wherever the game requests that path.
* **Add new content:** Place the file under `assets/`. The engine exposes it as `MOD-ID:PATH`, which your scripts and stage placements reference directly.

## Combining content and code

Assets alone can overhaul visuals and audio, and table patches can alter stage layouts and tuning values. To introduce new gameplay behavior—such as a custom enemy using your model—pair your assets with code. LumaKit's `actor`, `item`, and `stage` modules connect your assets to new game objects. For more information, see [About LumaKit](lumakit.md).

## Further reading

* [About mod files and layers](mod-files-and-layers.md)
* [A new galaxy](../tutorials/a-new-galaxy.md)
