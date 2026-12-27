---
title: capture services
shortTitle: capture
intro: Read samples from a microphone and pictures from a camera.
contentType: reference
---

## About the capture services

`audio.microphone` gives your mod a microphone's samples, and `capture.camera` gives it a camera's pictures. Each needs its permission, and the operating system may also ask the player. On a build with no capture backend for its system, the calls answer `LUMA_E_ABSENT`, and the player is not asked for the permission: see [Permissions](../../concepts/permissions.md).

The player grants each permission on the consent screen. The device opens on a thread of its own, so no call waits for it, and what it hears or sees arrives as events at the start of a frame. When your mod stops, its devices close the same frame. The game's own picture and mix need no permission: they come from `draw` and the audio tap.

| Service | Version | Permission | C import | LumaScript |
|---|---|---|---|---|
| `audio.microphone` | 1.1 | `audio.microphone` | `LUMA_SERVICE(slot, "audio.microphone", "1.1")` | `use svc.audio.microphone` |
| `capture.camera` | 1.0 | `capture.camera` | `LUMA_SERVICE(slot, "capture.camera", "1.0")` | `use svc.capture.camera` |

The header is `native/include/luma_capture.h`. In LumaScript, a service is called by the last part of its name, such as `microphone.` for `audio.microphone`. Each function below shows its LumaScript form first and its C form second. For how the forms are made, see [Calling services](calling-services.md). A C mod may import an earlier minor version when it calls only what that version has: each function says the version it needs when it is not 1.0.

### What the player sees

While a mod has a microphone or a camera open, a sign in the top left corner of the picture names the mod: "Voice Chat is using the microphone". No mod can draw over it. The **MODS** page shows the same line over its lists.

While the game's window is minimized, or the app is in the background, the microphone and the camera are stopped: no `SAMPLES` or `FRAME` event comes. They go on by themselves when the window is back, and the handle stays open. The player can allow them to go on with **CAPTURE WHILE HIDDEN** in the settings.

### Example

This script writes the name of each microphone to the log. It needs the `audio.microphone` permission.

```lumascript
use svc.audio.microphone

var listed: bool = false

on frame {
    if not listed {
        listed = true
        if let devices = microphone.devices() {
            for device in devices {
                log "{device.name}"
            }
        }
    }
}
```

On iPhone, iPad and Mac, Nebula cannot list the microphones: `devices` answers `none`, and `open` still takes the default one.

## Limits and constants

| Name | Value | Description |
|---|---|---|
| `LUMA_AUDIO_MICROPHONE_BLOCK_FRAMES` | `1024` | Frames in a SAMPLES block. |
| `LUMA_AUDIO_MICROPHONE_DEVICES_MOST` | `32` | Needs service version 1.1 or later. The most microphones devices lists. |
| `LUMA_CAPTURE_CAMERA_WIDTH_MOST` | `3840` | The widest camera picture asked for, in pixels. |
| `LUMA_CAPTURE_CAMERA_HEIGHT_MOST` | `2160` | The tallest camera picture asked for, in pixels. |
| `LUMA_CAPTURE_CAMERA_FPS_MOST` | `60` | The most camera pictures a second asked for. |

## Enumerations

### `LumaAudioMicrophoneEvent`

The microphone's events (`LumaEvent`.kind); `handle` is the open's.

| Name | Description |
|---|---|
| `LUMA_AUDIO_MICROPHONE_EVENT_SAMPLES = 1` | Data, `LUMA_AUDIO_MICROPHONE_BLOCK_FRAMES` frames of float (the desc's channels, interleaved; valid during the call); value: the frames; flags: the rate; status `LUMA_E_BUSY` when blocks before it were lost. |
| `LUMA_AUDIO_MICROPHONE_EVENT_ENDED = 3` | The device stopped on its own: `LUMA_E_ABSENT` (none, or the player's system refused it), `LUMA_E_IO` (unplugged, taken by another program). The handle is closed after it. |

### `LUMA_AUDIO_MICROPHONE_KIND_` constants

1.1. How a microphone is attached, where the system says (Android); else UNKNOWN.

| Name | Description |
|---|---|
| `LUMA_AUDIO_MICROPHONE_KIND_UNKNOWN = 0` |  |
| `LUMA_AUDIO_MICROPHONE_KIND_BUILT_IN = 1` |  |
| `LUMA_AUDIO_MICROPHONE_KIND_WIRED = 2` |  |
| `LUMA_AUDIO_MICROPHONE_KIND_USB = 3` |  |
| `LUMA_AUDIO_MICROPHONE_KIND_BLUETOOTH = 4` |  |

### `LumaCaptureCameraEvent`

The camera's events (`LumaEvent`.kind); `handle` is the open's.

| Name | Description |
|---|---|
| `LUMA_CAPTURE_CAMERA_EVENT_FRAME = 2` | Data, a `LumaCaptureCameraFrame` (valid during the call), the newest picture (pictures the mod had no frame for are skipped: status `LUMA_E_BUSY`). |
| `LUMA_CAPTURE_CAMERA_EVENT_ENDED = 3` | The device stopped on its own: `LUMA_E_ABSENT` (none, or the player's system refused it), `LUMA_E_IO` (unplugged, taken by another program). The handle is closed after it. |

## Structures

### `LumaAudioMicrophoneDevice`

1.1. One microphone of the list (devices).

400 bytes.

| Name | Description |
|---|---|
| `uint32_t size` | `sizeof(LumaAudioMicrophoneDevice)`. |
| `uint32_t is_default` | 1: the one `open` takes now (0 for all on Android, which does not say). |
| `uint32_t kind` | `LUMA_AUDIO_MICROPHONE_KIND_`*. |
| `uint32_t reserved` | 0. |
| `char id[256]` | What open_device takes, UTF-8: good while it stays plugged in. |
| `char name[128]` | The system's name of it, UTF-8, ends in 0. |

### `LumaAudioMicrophoneDesc`

| Name | Description |
|---|---|
| `uint32_t size` | `sizeof(LumaAudioMicrophoneDesc)`. |
| `uint32_t rate` | 8000 to 192000 Hz (resampled from the device's); 0: 48000. |
| `uint32_t channels` | 1 or 2. |
| `uint32_t reserved` | 0. |

### `LumaCaptureCameraDesc`

| Name | Description |
|---|---|
| `uint32_t size` | `sizeof(LumaCaptureCameraDesc)`. |
| `uint32_t width` | Wanted, to `LUMA_CAPTURE_CAMERA_WIDTH_MOST`; 0: the camera's own (FRAME says what it gives). |
| `uint32_t height` | To `LUMA_CAPTURE_CAMERA_HEIGHT_MOST`; 0 with width 0. |
| `uint32_t fps` | Wanted, to `LUMA_CAPTURE_CAMERA_FPS_MOST`; 0: the camera's own. |

### `LumaCaptureCameraFrame`

A FRAME's data: RGBA, 8 bits each, rows top first (draw's texture from pixels takes it as is).

| Name | Description |
|---|---|
| `uint32_t size` | `sizeof(LumaCaptureCameraFrame)`. |
| `uint32_t width` | The picture's width, in pixels. |
| `uint32_t height` | The picture's height, in pixels. |
| `uint32_t stride` | Bytes from a row to the next: width × 4. |
| `uint64_t time_ns` | When the camera took it, steady clock. |
| `const uint8_t* pixels` |  |

## `audio.microphone` functions

In C, each function takes your mod (`const LumaMod* mod`) first. LumaScript passes it for you.

### `open`

```lumascript
microphone.open(desc: microphone.Desc, fn(e: microphone.Event)) -> microphone.Request?
```

```c
int32_t open(const LumaMod* mod, const LumaAudioMicrophoneDesc* desc, LumaEventFn fn, void* user, LumaHandle* out);
```

Opens the player's default microphone: SAMPLES to fn (not null) from a frame after. One a mod (a 2nd: `LUMA_E_LIMIT` (reported)). A desc of the wrong size or out of range, a null fn or out: `LUMA_E_ARGUMENT` (reported); no microphone on this platform: `LUMA_E_ABSENT`.

Events: `SAMPLES(socket, status, data, value, flags)`, `ENDED(socket, status)`.

### `close`

```lumascript
microphone.close(microphone: microphone.Request)
```

```c
int32_t close(const LumaMod* mod, LumaHandle microphone);
```

Closes it; no event after. A handle not the mod's: `LUMA_E_HANDLE` (reported).

### `devices`

```lumascript
microphone.devices() -> list<microphone.Device>?
```

```c
int32_t devices(const LumaMod* mod, LumaAudioMicrophoneDevice* out, uint32_t capacity, uint32_t* found);
```

Needs `audio.microphone` 1.1 or later.

The microphones there are now, up to `capacity` into out[] (each with its size set by the mod), and how many there are into *found (may exceed capacity; at most `LUMA_AUDIO_MICROPHONE_DEVICES_MOST`). It asks the system, which takes some milliseconds: call it when the player opens your list, not each frame. `LUMA_OK`; `LUMA_E_ABSENT` where Nebula cannot list them (iPhone, iPad and Mac); a null found, a null out with capacity above 0, or a size below 400 in an entry: `LUMA_E_ARGUMENT` (reported).

### `open_device`

```lumascript
microphone.open_device(id: text, desc: microphone.Desc, fn(e: microphone.Event)) -> microphone.Request?
```

```c
int32_t open_device(const LumaMod* mod, const char* id, const LumaAudioMicrophoneDesc* desc, LumaEventFn fn, void* user, LumaHandle* out);
```

Needs `audio.microphone` 1.1 or later.

As open, the microphone `id` of the list (null or "": the default, as open). One that is not there any more ends with ENDED `LUMA_E_ABSENT`. An id of 256 bytes or more: `LUMA_E_ARGUMENT` (reported); a named one where Nebula cannot list them: `LUMA_E_ABSENT`.

Events: `SAMPLES(socket, status, data, value, flags)`, `ENDED(socket, status)`.

## `capture.camera` functions

In C, each function takes your mod (`const LumaMod* mod`) first. LumaScript passes it for you.

### `open`

```lumascript
camera.open(desc: camera.Desc, fn(e: camera.Event)) -> camera.Request?
```

```c
int32_t open(const LumaMod* mod, const LumaCaptureCameraDesc* desc, LumaEventFn fn, void* user, LumaHandle* out);
```

Opens the player's first camera: FRAME to fn (not null), at most one a game frame. One a mod (a 2nd: `LUMA_E_LIMIT` (reported)). A desc of the wrong size or out of range, a null fn or out: `LUMA_E_ARGUMENT` (reported); no camera on this platform: `LUMA_E_ABSENT`.

Events: `FRAME(socket, status, data)`, `ENDED(socket, status)`.

### `close`

```lumascript
camera.close(camera: camera.Request)
```

```c
int32_t close(const LumaMod* mod, LumaHandle camera);
```

Closes it; no event after. A handle not the mod's: `LUMA_E_HANDLE` (reported).

## Further reading

* [Calling services](calling-services.md)
* [Services reference](index.md)
* [About services](../../concepts/services.md)
* [Permissions](../../concepts/permissions.md)
