---
title: Adding sounds and music
shortTitle: Add sounds and music
intro: Add custom sound effects and music to your mod, replace game sounds, voices, and music tracks, and control audio playback from code.
contentType: how-tos
---

## About sounds in a mod

Nebula imports standard audio files—WAV, FLAC, or Ogg Vorbis—paired with a `.sound.json` descriptor file that defines playback settings. Nebula cooks all mod audio for the native game mixer, so mod sounds respect the player's volume sliders automatically.

Nebula supports four audio kinds:

| Kind | Use case | Maximum length |
|---|---|---|
| `effect` | Custom sound effects, short music loops, or replacements for game sound effects | 60 seconds |
| `voice` | Replacements for game voice lines on the `voice` bus | 60 seconds |
| `stream` | Long music tracks played from disk or replacing game music streams | 20 minutes |
| `sequence` | Standard MIDI files played with the game's native instrument banks | Unlimited |

## Prerequisites

* LumaLink and an installed copy of Nebula. For more information, see [Installing LumaLink](../get-started/installing-lumalink.md).
* An existing mod folder. For more information, see [Creating a mod](creating-a-mod.md).

## Adding a sound effect

1. Place your audio file in your mod's `assets/` directory, for example `layers/base/assets/Ding.wav`.
1. Create a matching `Ding.sound.json` descriptor file alongside it:

   ```json
   { "kind": "effect", "file": "Ding.wav", "volume": 0.8, "pitch": [0.95, 1.05], "positioned": false }
   ```

1. Validate the mod:

   ```shell
   lumalink check my-mod
   ```

The sound's identifier is its path relative to `assets/` without `.sound.json`—in this example, `Ding`.

### The sound's description

Configure `.sound.json` with these fields:

| Field | Description | Default |
|---|---|---|
| `kind` | Audio type: `effect`, `voice`, `stream`, or `sequence` | Required |
| `file` | Audio filename in the same directory | Required |
| `volume` | Gain multiplier from `0` to `4` (`1` preserves the source level) | `1` |
| `pitch` | Pitch multiplier from `0.25` to `4`, or a `[min, max]` range to randomize per playback | `1` |
| `distance` | `[near, far]` attenuation range in game units (full volume within `near`, silent beyond `far`) | `[300, 3000]` |
| `positioned` | Set to `false` for non-spatialized 2D playback at full volume | `true` |
| `priority` | Voice stealing priority from `0` to `255` (lowest priorities are dropped first) | `128` |
| `bus` | Mixer volume slider to follow: `effects`, `ui`, `voice`, or `music` | `effects` |
| `loop` | `true` to loop, `false` to play once, or `{"start": S, "end": E}` in sample frames. When omitted, embedded loop points in the source file are preserved. | Omitted |
| `replace` | Target base game sound, stream, or sequence name to override | None |

### The sound file

Source audio files must meet these requirements:

* **Formats:** WAV (8-, 16-, 24-, or 32-bit PCM, or 32-/64-bit float), FLAC, or Ogg Vorbis. Ogg Opus is not supported.
* **Channels and sample rate:** 1 or 2 channels (up to 6 channels for `stream`), 8,000 Hz to 384,000 Hz.
* **Duration:** Up to 60 seconds for `effect` and `voice`. Use `stream` for longer music.

During cooking, Nebula resamples audio to 48,000 Hz, 16-bit PCM while preserving exact sample-accurate loop points.

## Playing a sound from code

Use the `svc.audio` service to play mod sounds by name. No special permissions are required.

```lumascript
use svc.audio

on stage "EggStarGalaxy" {
    audio.play("Ding", none, none)
}
```

Key playback functions:

* `audio.play(name, how, function)` plays a sound. Pass `how` to override volume, pitch, bus, or looping for this instance, and pass a callback function to be notified when playback finishes.
* `audio.play_at` plays a spatialized sound at a 3D world position.
* `audio.voice_stop` stops an active sound handle returned by `audio.play`.

To reference a sound from another mod, qualify the name as `MOD-ID:NAME`. If a requested sound name cannot be found at runtime, Nebula plays a short placeholder chime and logs the missing name in the mod log.

### Playing music

To play custom music over the current stage music:

1. Define a looping effect on the `music` bus:

   ```json
   { "kind": "effect", "file": "Theme.wav", "bus": "music", "positioned": false, "loop": true }
   ```

1. Trigger playback from code, passing the crossfade duration in milliseconds:

   ```lumascript
   audio.music("music/Theme", 1000)
   ```

Nebula fades out the active stage music while fading your track in. Call `audio.music_restore(1000)` to fade back to the base stage music. If multiple mods call `audio.music`, the most recent call takes priority.

For longer tracks (up to 20 minutes), declare a `stream` instead of an `effect` so Nebula streams the audio from disk:

```json
{ "kind": "stream", "file": "Theme.ogg" }
```

When `audio.music` does not find a matching `effect`, it plays your mod's `stream` of that name using its first two channels and cooked loop settings. If `"loop": false` is set, the base stage music automatically resumes after the stream finishes.

> [!TIP]
> To assign custom music to an entire galaxy without writing stage lifecycle logic, use LumaKit. For more information, see [About LumaKit](../concepts/lumakit.md).

## Replacing a game sound

1. Look up the base game sound name. For example, to list sound names containing `JUMP`:

   ```shell
   lumalink list sounds JUMP
   ```

   For instance, `SE_PM_JUMP_M` is Mario's jump sound.

1. Add a `.sound.json` file with the `replace` field set to that name:

   ```json
   { "kind": "effect", "file": "Boing.wav", "replace": "SE_PM_JUMP_M" }
   ```

Everywhere the game triggers that sound ID, it plays your replacement instead. Specifying an unknown sound ID causes a validation error. If two mods replace the same sound, the mod higher in the load order wins.

### Replacing a voice line

Voice replacements use `"kind": "voice"`, route automatically to the `voice` bus, and require a `replace` target:

```json
{ "kind": "voice", "file": "Hello.wav", "replace": "SE_PV_JUMP_M" }
```

## Replacing the game's music

Base game music tracks are stored as audio streams. To replace one:

1. List available game music streams:

   ```shell
   lumalink list files AudioRes/Stream
   ```

   Use the filename without the `.ast` extension (for example, `SMG_astrodome02_strm`).

1. Add a `stream` descriptor with `replace`:

   ```json
   { "kind": "stream", "file": "Observatory.ogg", "replace": "SMG_astrodome02_strm" }
   ```

Streams accept WAV, FLAC, Ogg Vorbis, or console stream formats (`BRSTM`, `BCSTM`, `BFSTM`), with up to 6 channels and up to 20 minutes duration. When `loop` is omitted, Nebula preserves embedded loop points or loops the entire track. Set `"loop": false` to play once without looping.

## Adding a MIDI song

Use `"kind": "sequence"` to import a Standard MIDI file (format 0 or 1) played using the game's native instrument banks:

```json
{
  "kind": "sequence",
  "file": "tune.mid",
  "instruments": {
    "0": { "bank": 0, "program": 5 },
    "drums": { "bank": 3, "program": 0 }
  },
  "loop": true,
  "replace": "PATH-IN-JaiSeq.arc"
}
```

* `instruments` maps each MIDI program used by the file (`"0"`–`"127"`, plus `"drums"` for MIDI channel 10) to a base game `bank` and `program`.
* `"loop": true` loops between MIDI markers named `loopStart` and `loopEnd` (or CC 111), or loops the entire sequence if no loop markers exist.
* `replace` specifies the target sequence path inside `AudioRes/Seqs/JaiSeq.arc`.

Nebula translates note events, program changes, volume (CC 7), pan (CC 10), and pitch bend. Unsupported controllers, aftertouch, and SysEx messages are stripped during cooking and reported as a note by `lumalink check`.

## Troubleshooting

| Error message | Resolution |
|---|---|
| `The sound lasts SECONDS seconds; a sound effect lasts at most 60` | Change `kind` to `stream` for tracks longer than 60 seconds. |
| `... names the game sound "NAME", which the game does not have` | Check the exact sound ID with `lumalink list sounds`. |
| `... names the game stream "NAME", which the game does not have` | Check the exact stream name with `lumalink list files AudioRes/Stream`. |
| `FILE is Ogg Opus` | Re-encode the file as Ogg Vorbis, FLAC, or WAV. |
| `The loop of FILE is not inside its frames, or is empty` | Ensure `loop.start < loop.end` and both fall within the audio file's sample frame count. |
| `FILE plays the MIDI program N, which instruments does not map` | Add an entry for `"N"` in the `instruments` mapping. |

At runtime, requesting a sound that does not exist logs `Content.MissingSound` in the mod log. For more information, see [Reading the mod log](reading-the-mod-log.md).

## Further reading

* [Adding animations](adding-animations.md)
* [Services](../concepts/services.md)
* [About mod files and layers](../concepts/mod-files-and-layers.md)
