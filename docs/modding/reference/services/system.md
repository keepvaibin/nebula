---
title: system, system.clipboard and system.links services
shortTitle: system
intro: The system services give your mod facts about the platform, the game and the display, read and write the clipboard, and open web pages in the player's browser.
contentType: reference
---

## About the system services

| | `system` | `system.clipboard` | `system.links` |
|---|---|---|---|
| What it does | Facts about the platform and the game, the window's display, the live pause, the player's settings, random bytes, counters and screenshots | Reads and writes text and pictures on the clipboard | Opens web pages in the player's browser |
| Version | 1.3 | 1.0 | 1.0 |
| Header | `luma_system.h` | `luma_system.h` | `luma_system.h` |
| Permission | None | `system.clipboard` | `system.links` |
| C import | `LUMA_SERVICE(slot, "system", "1.3")` | `LUMA_SERVICE(slot, "system.clipboard", "1.0")` | `LUMA_SERVICE(slot, "system.links", "1.0")` |
| LumaScript | `use svc.system` | `use svc.system.clipboard`, then `clipboard.get_text(...)` | `use svc.system.links`, then `links.open(...)` |

The clipboard and links never make the game wait. Each call copies what you give it and returns at once. The work runs on the thread the platform needs, and the answer arrives as an event at a frame's start.

In a test run's deterministic mode, the services never touch the machine's clipboard or browser. The clipboard is a private one, empty at the start. A link is opened by writing its note to the mod log only. The window counts as in front. The facts are the real ones, except `os` and `gpu`, which are empty, and `locale`, which is `en-US`.

## system functions

### facts

Fills in what does not change during a session.

```c
int32_t (*facts)(const LumaMod* mod, LumaSystemFacts* out);
```

```lumascript
system.facts() -> system.Facts
```

Any thread. Returns `LUMA_OK`. A null `out`, or an `out->size` below 320 (the 1.0 struct), is `LUMA_E_ARGUMENT`, reported.

### display

Fills in the game window's display now.

```c
int32_t (*display)(const LumaMod* mod, LumaSystemDisplay* out);
```

```lumascript
system.display() -> system.Display
```

Game thread. Returns `LUMA_OK`. A null `out`, or an `out->size` below 56 (the 1.0 struct), is `LUMA_E_ARGUMENT`, reported. The call reads a copy the platform keeps, so it makes no system call. Compare `changes` with the value you read last to know whether anything changed.

### set_live_pause

1.1. Keeps the game playing while the player has the settings menu open, for a mod whose game must not stop, such as one that plays with others online.

```c
int32_t (*set_live_pause)(const LumaMod* mod, uint32_t on);
```

```lumascript
system.set_live_pause(on: u32) -> bool
```

Game thread. `on` is 1 to hold the live pause and 0 to let it go. It is off at the start.

While any mod holds it:

* The settings menu does not hold the game. The scene, its sound and its music go on under the menu.
* While the menu is open, the player's own controls go to the menu and give the game nothing (the controller at rest). Input your mod injects with the `input` service still reaches the game.
* The HOME Menu still holds the game.
* A benchmark does not start. The settings menu's **Run benchmark** is refused, and the menu says that a mod keeps the game running.

Your mod's hold ends when your mod stops, crashes or is taken out, and every mod's hold ends when the game returns to the title screen or the file select. Call it again when your mod needs it once more, such as when a file is in play again.

| Status | When |
|---|---|
| `LUMA_OK` | Held, or let go. Letting go when your mod does not hold it is also `LUMA_OK`. |
| `LUMA_E_BUSY` | A benchmark runs. Nothing changes. An answer, not reported. Letting go is never refused. |
| `LUMA_E_ARGUMENT` (reported) | `on` is not 0 or 1. |

The game's log notes each mod that holds or lets go of it.

### settings

1.3. Reads the player's settings that a mod may follow. Read only: nothing here changes a setting.

```c
int32_t (*settings)(const LumaMod* mod, LumaSystemSettings* out);
```

```lumascript
system.settings() -> system.Settings
```

Any thread. Returns `LUMA_OK`. A null `out`, or an `out->size` below 84, is `LUMA_E_ARGUMENT`, reported. See [LumaSystemSettings](#lumasystemsettings).

Use it to follow the player's accessibility choices: skip a camera shake when `screen_shake` is 0, or a sliding animation when `reduce_motion` is 1.

### watch_settings

1.3. Tells you when a setting changes.

```c
int32_t (*watch_settings)(const LumaMod* mod, LumaEventFn fn, void* user, LumaHandle* out);
```

```lumascript
system.watch_settings(fn(e: system.Event)) -> system.Request?
```

Game thread. `fn` gets a `SETTINGS` event each time a field of `settings()` changes. The game looks 10 times a second, so changes made between two looks give one event. The watch goes on until you cancel it or your mod ends. Returns `LUMA_OK` with the watch.

| Status | When |
|---|---|
| `LUMA_E_ARGUMENT` (reported) | A null `fn` or `out`. |
| `LUMA_E_LIMIT` (reported) | A fifth watch of your mod's. |

### random_bytes

1.3. Fills a buffer from the system's cryptographic random number generator. In LumaScript it gives the bytes back.

```lumascript
system.random_bytes(bytes: u32) -> bytes?
```

```c
int32_t (*random_bytes)(const LumaMod* mod, uint8_t* buf, uint32_t bytes);
```

Any thread. `bytes` is 1 to 65536. Returns `LUMA_OK`.

In a test run's deterministic mode the bytes are a fixed sequence for your mod instead, the same every run, so never make a secret there.

| Status | When |
|---|---|
| `LUMA_E_ARGUMENT` (reported) | `bytes` is 0 or over 65536, or `buf` is null or cannot be written. |
| `LUMA_E_IO` | The system gave no bytes. `buf` is untouched. |

### random

1.3. Gives 64 random bits from the same source as `random_bytes`.

```c
int32_t (*random)(const LumaMod* mod, uint64_t* out);
```

```lumascript
system.random() -> u64?
```

Any thread. Returns `LUMA_OK`, or `LUMA_E_IO` when the system gave none. A null `out` is `LUMA_E_ARGUMENT`, reported.

For random numbers that play the same way twice, such as a randomizer's, use `game.seed_random`, not this.

### online

1.3. Asks whether the system has a network connection.

```c
int32_t (*online)(const LumaMod* mod, uint32_t* out);
```

```lumascript
system.online() -> u32
```

Any thread. `out` is 1 when the system says it is connected, which does not mean that a given site can be reached. The system is asked at most once a second. In a test run it is always 1. Returns `LUMA_OK`. A null `out` is `LUMA_E_ARGUMENT`, reported.

### stats_add

1.3. Adds to one of your mod's own all-time counters. They are kept across save files and sessions.

```c
int32_t (*stats_add)(const LumaMod* mod, const char* name, uint32_t delta);
```

```lumascript
system.stats_add(name: text, delta: u32) -> bool
```

Game thread. A name is 1 to 20 characters of `a` to `z`, `0` to `9` and `_`. A mod has at most 32 counters. A benchmark counts nothing. Returns `LUMA_OK`.

The game's own counters are read only, because the achievements count from them: `jumps`, `spins`, `coins`, `star_bits`, `lives_lost`, `game_overs`, `one_ups` and `play_seconds`.

| Status | When |
|---|---|
| `LUMA_E_ARGUMENT` (reported) | The name breaks the rules above. |
| `LUMA_E_DENIED` (reported) | The name is one of the game's counters. |
| `LUMA_E_LIMIT` (reported) | A 33rd counter. |
| `LUMA_E_ABSENT` | The program keeps no counters (the headless host). |

### stats_get

1.3. Reads a counter: one of the game's, else one of your mod's own.

```c
int32_t (*stats_get)(const LumaMod* mod, const char* name, uint64_t* out);
```

```lumascript
system.stats_get(name: text) -> u64?
```

Game thread. Your mod's counter is 0 before its first `stats_add`. Returns `LUMA_OK`. A bad name or a null `out` is `LUMA_E_ARGUMENT`, reported. A program that keeps no counters (the headless host) returns `LUMA_E_ABSENT`.

### screenshot

1.3. Takes the game's next picture and gives it to your mod, for a photo mode or a thumbnail.

```c
int32_t (*screenshot)(const LumaMod* mod, uint32_t flags, LumaEventFn fn, void* user, LumaHandle* out);
```

```lumascript
system.screenshot(flags: u32, fn(e: system.PictureEvent)) -> system.Request?
wait system.screenshot(flags: u32) -> bytes?
```

Game thread. The picture has the size the F2 key's screenshot has, and no window frame or system overlay. Returns `LUMA_PENDING` with the request, and a `PICTURE` event follows.

With `flags` `LUMA_SYSTEM_SCREENSHOT_SAVE` (1), the picture is also written to the player's screenshots folder, as F2 does, and the game says so on screen. With 0, nothing is written and nothing is said.

| Status | When |
|---|---|
| `LUMA_E_ABSENT` | The game takes no screenshots here (Android and iOS). |
| `LUMA_E_BUSY` | Your mod's last one is still open, it saved one less than a second ago, or the game has four unfinished. An answer, not reported. |
| `LUMA_E_ARGUMENT` (reported) | An unknown flag, or a null `fn` or `out`. |

### take_screenshot

1.3. Copies the pixels inside the `PICTURE` event's call. C only: LumaScript takes them for you, in `data`.

```c
int32_t (*take_screenshot)(const LumaMod* mod, LumaHandle request, uint8_t* rgba, uint64_t size);
```

Call it once, inside the event's call. The pixels are RGBA, 8 bits a channel, top row first, alpha 255. The event's `value` is `width << 32 | height`, and `size` must be at least `width * height * 4`, else it returns `LUMA_E_ARGUMENT` naming `size`, reported. Returns `LUMA_OK`. Outside the call, or a second time, it returns `LUMA_E_HANDLE`, reported.

### cancel

1.3. Ends a settings watch or an open screenshot request. No event for it is delivered after this returns.

```c
int32_t (*cancel)(const LumaMod* mod, LumaHandle handle);
```

```lumascript
system.cancel(handle: system.Request)
```

Game thread. Returns `LUMA_OK`. Another handle is `LUMA_E_HANDLE`, reported.

### take_launch_payload

1.3. The oldest invitation or link that started Nebula, or reached it while it ran, and that no mod has taken yet.

```c
int64_t (*take_launch_payload)(const LumaMod* mod, char* out, uint64_t size);
```

```lumascript
system.take_launch_payload() -> text?
```

A payload is what followed `--invite`, a `nebula://` link as it was, or a Discord join's secret: 4096 bytes at most, 8 waiting at most. It returns the length in bytes and copies the text and a NUL into `out` when `size` holds it whole. That takes it: each payload is given once, to one mod. A smaller `size` (with a null `out`, 0) only asks the length. With none waiting it returns `LUMA_E_NOT_FOUND`, not reported, and LumaScript gets `none`. A null `out` with a size is `LUMA_E_ARGUMENT`, reported.

The text comes from another program or another player. Check that it is what your mod expects before you use it.

```lumascript
use svc.system

on start {
    if let invite = system.take_launch_payload() {
        log "invited: {invite}"
    }
}
```

## system events

The kinds are the header's `LumaSystemEvent`:

| Kind | Value | LumaScript record | Description |
|---|---|---|---|
| `LUMA_SYSTEM_EVENT_SETTINGS` | 1 | `system.Event` | A setting changed. `value` is `settings().changes`. |
| `LUMA_SYSTEM_EVENT_PICTURE` | 2 | `system.PictureEvent`, with `data: bytes` | `status` is `LUMA_OK` with `value` `width << 32 \| height`, or `LUMA_E_IO` when no picture could be taken. |

## system structs

### LumaSystemFacts

`system.Facts` in LumaScript. Strings are UTF-8, cut at a character's end to fit.

| Field | C type | LumaScript | Description |
|---|---|---|---|
| `size` | `uint32_t` | | `sizeof(LumaSystemFacts)` as the mod was built. |
| `platform` | `LumaSystemPlatform` | `system.Platform` | The platform of this build of Nebula. |
| `arch` | `LumaSystemArch` | `system.Arch` | The processor architecture of this build. |
| `renderer` | `LumaSystemRenderer` | `system.Renderer` | The renderer the game draws with this session. |
| `region` | `LumaSystemRegion` | `system.Region` | The disc's region. |
| `lumacore_major` | `uint32_t` | `u32` | LumaCore's major version: 1. |
| `lumacore_minor` | `uint32_t` | `u32` | LumaCore's minor version, such as 5 for LumaCore 1.5. |
| `clipboard_images` | `uint32_t` | `u32` | 1 when this platform's clipboard carries pictures. 0 when `get_image` and `set_image` answer `LUMA_E_ABSENT`. |
| `game_id` | `char[8]` | `text` | The disc's ID, such as `RMGE01`. |
| `language` | `char[16]` | `text` | The language the game plays in, by the game's folder name, such as `UsEnglish` or `JpJapanese`. |
| `game_version` | `char[32]` | `text` | Nebula's version, such as `2.0.0`. |
| `locale` | `char[40]` | `text` | The player's system locale in BCP 47 form, such as `en-US`, `pt-BR` or `zh-Hant-TW`. `und` when unknown. |
| `os` | `char[64]` | `text` | The system's name and version for people, such as `Windows 11 (26200)`. Empty when unknown. |
| `gpu` | `char[128]` | `text` | The renderer's device, such as `NVIDIA GeForce RTX 4070`. Empty when unknown. |
| `dev_mode` | `uint32_t` | `u32` | 1 when Nebula runs in dev mode, started by LumaLink's dev session. 0 otherwise. Needs `system` 1.2 or later: a mod built for an earlier version doesn't get it. |

Its size in version 1.0 is 320 bytes, and in version 1.2, 328 bytes.

`clipboard_images` is 1 on Windows, macOS, iOS, Android and Linux, except a Linux session whose clipboard offers no data types.

### LumaSystemSettings

`system.Settings` in LumaScript. Every field is a `uint32_t` (`u32`). Switches are 0 or 1. Version 1.3, 84 bytes.

| Field | Description |
|---|---|
| `size` | `sizeof(LumaSystemSettings)` as the mod was built. |
| `changes` | 1 at the first reading. Grows by 1 each time any field below changes. |
| `reduce_motion` | Menus fade and change pages at once, nothing slides. |
| `high_contrast` | Menus in darker inks. |
| `screen_shake` | How much the camera shakes, in percent of the game's own, 0 to 100. |
| `subtitle_scale` | Dialogue text size in percent, 80 to 180. |
| `subtitle_backing` | The dark background behind story scene text, in percent. 0 is off. |
| `speaker_names` | Who speaks is shown above their lines. |
| `colour_filter` | The color filter: `LUMA_SYSTEM_FILTER_OFF` (0), `PROTANOPIA` (1), `DEUTERANOPIA` (2) or `TRITANOPIA` (3). |
| `colour_strength` | The color filter's strength in percent. |
| `mono_audio` | Both sides play the same sound. |
| `hud_scale` | The size of the corner displays in percent, 70 to 160. |
| `hud_margin` | How far in from the edges they are, in percent of the picture's height, 0 to 15. |
| `hud_shape` | `LUMA_SYSTEM_HUD_MATCH` (0), `16X9` (1) or `21X9` (2). |
| `button_icons` | The button icons setting: `AUTO` (0), `GAME` (1), `XBOX` (2), `NINTENDO` (3), `PLAYSTATION` (4) or `KEYBOARD` (5). |
| `button_icons_shown` | The family the hints show now, never `AUTO`. `TOUCH` (6) while the player plays by touch. |
| `look` | The Visual Look chosen: `LUMA_SYSTEM_LOOK_ORIGINAL` (0), `ENHANCED` (1) or `RAY_TRACED` (2). |
| `hdr` | The HDR setting is on. |
| `paper_white` | The brightness of the picture's white in HDR, in nits. |
| `fps_cap` | The most frames presented a second. 0 means no cap, or the display's own rate. |
| `fps_unlimited` | 1 when **Unlimited** is chosen. |

### LumaSystemDisplay

`system.Display` in LumaScript. Pixels are the window's drawable pixels, the ones the game renders into.

| Field | C type | LumaScript | Description |
|---|---|---|---|
| `size` | `uint32_t` | | `sizeof(LumaSystemDisplay)` as the mod was built. |
| `changes` | `uint32_t` | `u32` | Grows by 1 each time any field below changes. 1 at the first reading. |
| `width`, `height` | `uint32_t` | `u32` | The window's drawable size. |
| `display_width`, `display_height` | `uint32_t` | `u32` | The size of the display the window is on, in its current mode. |
| `scale` | `uint32_t` | `u32` | The content scale in thousandths. 1000 is 96 dpi on Windows, and 1x on Apple systems and Android. |
| `refresh_mhz` | `uint32_t` | `u32` | The display's refresh rate in thousandths of a hertz. 0 when unknown. |
| `safe_left`, `safe_top`, `safe_right`, `safe_bottom` | `uint32_t` | `u32` | Insets of the safe area from each edge of the window, for notches, rounded corners and system bars. 0 where there are none. |
| `fullscreen` | `uint32_t` | `u32` | 1 when the window fills its display. |
| `focused` | `uint32_t` | `u32` | 1 when the game window is in front. |

## system enums

### LumaSystemPlatform

`system.Platform` in LumaScript.

| C | LumaScript | Value |
|---|---|---|
| `LUMA_SYSTEM_WINDOWS` | `system.Platform.Windows` | 0 |
| `LUMA_SYSTEM_LINUX` | `system.Platform.Linux` | 1. SteamOS included. |
| `LUMA_SYSTEM_ANDROID` | `system.Platform.Android` | 2 |
| `LUMA_SYSTEM_MACOS` | `system.Platform.Macos` | 3 |
| `LUMA_SYSTEM_IOS` | `system.Platform.Ios` | 4 |

### LumaSystemArch

`system.Arch` in LumaScript.

| C | LumaScript | Value |
|---|---|---|
| `LUMA_SYSTEM_X64` | `system.Arch.X64` | 0 |
| `LUMA_SYSTEM_ARM64` | `system.Arch.Arm64` | 1 |

### LumaSystemRenderer

`system.Renderer` in LumaScript.

| C | LumaScript | Value |
|---|---|---|
| `LUMA_SYSTEM_D3D12` | `system.Renderer.D3d12` | 0 |
| `LUMA_SYSTEM_VULKAN` | `system.Renderer.Vulkan` | 1 |
| `LUMA_SYSTEM_METAL` | `system.Renderer.Metal` | 2 |

### LumaSystemRegion

`system.Region` in LumaScript. The disc's region.

| C | LumaScript | Value | Disc |
|---|---|---|---|
| `LUMA_SYSTEM_US` | `system.Region.Us` | 0 | `RMGE01` |
| `LUMA_SYSTEM_EU` | `system.Region.Eu` | 1 | `RMGP01` |
| `LUMA_SYSTEM_JP` | `system.Region.Jp` | 2 | `RMGJ01` |

## system.clipboard functions

The clipboard is read only while the game window is in front. Otherwise the event's status is `LUMA_E_BUSY`. A mod has at most 4 clipboard requests open at once. A fifth is `LUMA_E_LIMIT`, reported. A request is closed after its event's call.

Pictures are RGBA, 8 bits a channel, straight alpha, rows from top to bottom, tightly packed. At most 8192 pixels a side and 64 MiB of pixels. Text is UTF-8 with no NUL inside, at most 16 MiB either way. Line ends are as the clipboard holds them.

The first time your mod reads text or a picture in a session, the mod log gets the note `System.ClipboardRead`.

### get_text

Asks for the clipboard's text.

```c
int32_t (*get_text)(const LumaMod* mod, LumaEventFn fn, void* user, LumaHandle* out);
```

```lumascript
clipboard.get_text(fn(e: clipboard.TextEvent)) -> clipboard.Request?
wait clipboard.get_text() -> text?
```

Game thread. Returns `LUMA_PENDING` with the request. A `TEXT` event follows. A null `fn` or `out` is `LUMA_E_ARGUMENT`. A fifth open request is `LUMA_E_LIMIT`. Both are reported.

### take_text

Copies the text inside the `TEXT` event's call. C only: LumaScript takes the text for you.

```c
int64_t (*take_text)(const LumaMod* mod, LumaHandle request, char* buf, uint64_t size);
```

Call it once, inside the event's call for that handle. It copies `min(value, size - 1)` bytes and a NUL into `buf`, and returns `value`, the whole text's length. `size` is at least 1. Outside the call, for another handle, or a second time, it returns `LUMA_E_HANDLE`, reported. A null `buf` or a `size` of 0 is `LUMA_E_ARGUMENT`, reported.

### get_image

Asks for the clipboard's picture.

```c
int32_t (*get_image)(const LumaMod* mod, LumaEventFn fn, void* user, LumaHandle* out);
```

```lumascript
clipboard.get_image(fn(e: clipboard.ImageEvent)) -> clipboard.Request?
wait clipboard.get_image() -> bytes?
```

Game thread. Returns `LUMA_PENDING` with the request. An `IMAGE` event follows, whose `value` is `width << 32 | height`. Where `clipboard_images` is 0, it returns `LUMA_E_ABSENT`, an answer. A null `fn` or `out` is `LUMA_E_ARGUMENT`. A fifth open request is `LUMA_E_LIMIT`. Both are reported.

The pixels come with the event as `data`. To know the picture's size, read the event's `value`: the width is `value >> 32` and the height is `value & 0xFFFFFFFF`.

The clipboard's picture is read from PNG. Windows also reads its own bitmap formats, and Linux and Apple systems also read BMP, JPEG or TIFF as the platform offers them. A picture the game cannot decode gives `LUMA_E_FORMAT`.

### take_image

Copies the pixels inside the `IMAGE` event's call. C only: LumaScript takes the pixels for you, `width * height * 4` bytes of RGBA in `data`.

```c
int32_t (*take_image)(const LumaMod* mod, LumaHandle request, uint8_t* rgba, uint64_t size);
```

Call it once, inside the event's call. `size` must be at least `width * height * 4`, else it returns `LUMA_E_ARGUMENT` naming `size`, reported. Returns `LUMA_OK`. Outside the call, or a second time, it returns `LUMA_E_HANDLE`, reported.

### set_text

Puts text on the clipboard.

```c
int32_t (*set_text)(const LumaMod* mod, const char* text, uint64_t bytes, LumaEventFn fn, void* user,
                    LumaHandle* out);
```

```lumascript
clipboard.set_text(text: text, fn(e: clipboard.SetEvent)) -> clipboard.Request?
wait clipboard.set_text(text: text) -> u64?
```

Game thread. The text is copied before the call returns. No NUL is needed. Returns `LUMA_PENDING`, and a `SET` event follows.

| Status | When |
|---|---|
| `LUMA_E_ARGUMENT` (reported) | The text is not UTF-8, or has a NUL inside; or a null `fn`, `out` or `text`. |
| `LUMA_E_TOO_LARGE` (reported) | Over 16 MiB. |
| `LUMA_E_LIMIT` (reported) | A fifth open request. |

### set_image

Puts a picture on the clipboard.

```c
int32_t (*set_image)(const LumaMod* mod, const uint8_t* rgba, uint64_t size, uint32_t width, uint32_t height,
                     LumaEventFn fn, void* user, LumaHandle* out);
```

```lumascript
clipboard.set_image(rgba: bytes, width: u32, height: u32, fn(e: clipboard.SetEvent)) -> clipboard.Request?
wait clipboard.set_image(rgba: bytes, width: u32, height: u32) -> u64?
```

| Parameter | Type | Description |
|---|---|---|
| `rgba` | `bytes` | `width * height * 4` bytes of pixels. |
| `width` | `u32` | 1 to 8192. |
| `height` | `u32` | 1 to 8192. |

Game thread. The pixels are copied before the call returns. The picture is written to the clipboard as PNG, and on Windows also as a bitmap. Returns `LUMA_PENDING`, and a `SET` event follows.

| Status | When |
|---|---|
| `LUMA_E_ARGUMENT` (reported) | `width` or `height` outside 1 to 8192, over 64 MiB, a size other than `width * height * 4`, or a null `fn`, `out` or `rgba`. |
| `LUMA_E_LIMIT` (reported) | A fifth open request. |
| `LUMA_E_ABSENT` | `clipboard_images` is 0. |

### cancel

Ends a request. No event for it is delivered after this returns. A set already handed to the system may still reach the clipboard.

```c
int32_t (*cancel)(const LumaMod* mod, LumaHandle request);
```

```lumascript
clipboard.cancel(request: clipboard.Request)
```

Returns `LUMA_OK`. A handle that is not your mod's open request is `LUMA_E_HANDLE`, reported.

## system.clipboard events

`handle` is the request's. None carries `data` of its own; the text and pictures come through the take functions.

The kinds are the header's `LumaSystemClipboardEvent`:

| Kind | Value | LumaScript record | `value` on `LUMA_OK` |
|---|---|---|---|
| `LUMA_SYSTEM_CLIPBOARD_EVENT_TEXT` | 1 | `clipboard.TextEvent`, with `data: text` | The text's length in bytes, with no NUL. |
| `LUMA_SYSTEM_CLIPBOARD_EVENT_IMAGE` | 2 | `clipboard.ImageEvent`, with `data: bytes` | `width << 32 \| height`. |
| `LUMA_SYSTEM_CLIPBOARD_EVENT_SET` | 3 | `clipboard.SetEvent` | 0. The clipboard holds it. |

An event can carry these statuses:

| Status | When |
|---|---|
| `LUMA_OK` | Done. |
| `LUMA_E_NOT_FOUND` | No text, or no picture, on the clipboard. |
| `LUMA_E_TOO_LARGE` | Over 16 MiB of text, or over 8192 a side or 64 MiB of pixels. |
| `LUMA_E_BUSY` | The game was not in front. |
| `LUMA_E_IO` | The system refused, such as another program holding the clipboard for 250 ms. |
| `LUMA_E_FORMAT` | A picture the game cannot decode. |

## system.links functions

### open

Opens a web page in the system's browser.

```c
int32_t (*open)(const LumaMod* mod, const char* url, LumaEventFn fn, void* user, LumaHandle* out);
```

```lumascript
links.open(url: text, fn(e: links.LinkEvent)) -> links.Request?
wait links.open(url: text) -> u64?
```

| Parameter | Type | Description |
|---|---|---|
| `url` | `text` | An `https://` or `http://` address of at most 2048 bytes, with no space or control byte, no user name or password before the host, and an ASCII host. Write an internationalized host in its `xn--` form. |

Game thread. Returns `LUMA_PENDING`, and a `LINK` event follows. Once the system took the link, the mod log gets the note `System.LinkOpened` naming the site, so the player always sees which mod opened a page, and where. The whole address is written to the game's log only.

| Status | When |
|---|---|
| `LUMA_E_BUSY` | Your mod opened another link in the last 10 seconds, one is still open, or the game is not in front. An answer, not reported. |
| `LUMA_E_ARGUMENT` (reported) | The address breaks the rules above, or `fn` or `out` is null. |

### cancel

Ends a request. No event for it is delivered after this returns. A link already handed to the system may still open.

```c
int32_t (*cancel)(const LumaMod* mod, LumaHandle request);
```

```lumascript
links.cancel(request: links.Request)
```

Returns `LUMA_OK`. A handle that is not your mod's open request is `LUMA_E_HANDLE`, reported.

## system.links events

The kinds are the header's `LumaSystemLinksEvent`:

| Kind | Value | LumaScript record | Description |
|---|---|---|---|
| `LUMA_SYSTEM_LINKS_EVENT_LINK` | 1 | `links.LinkEvent` | `status` is `LUMA_OK` when the system took the link, or `LUMA_E_IO` when it refused it. `value` is 0. No data. |

## Example

This mod adapts to the platform and copies a share code to the clipboard.

```lumascript
use svc.system
use svc.system.clipboard

on start {
    let facts = system.facts()
    log "Nebula {facts.game_version} on {facts.platform} ({facts.arch}), {facts.renderer}, {facts.language}"
    if facts.platform == system.Platform.Android or facts.platform == system.Platform.Ios {
        let d = system.display()
        log "safe area: {d.safe_left} {d.safe_top} {d.safe_right} {d.safe_bottom}"
    }
}

task copy_code(code: text) {
    if wait clipboard.set_text(code) == none {
        log "the code was not copied"
    }
}
```

The mod's `luma.json` lists the `system.clipboard` permission.

### Following the player's settings

This mod keeps its own effect still when the player asks for less motion, and counts how often it was used.

```lumascript
use svc.system

var still = false

fn follow() {
    let settings = system.settings()
    still = settings.reduce_motion == 1 or settings.screen_shake == 0
}

on start {
    follow()
    system.watch_settings(fn(e: system.Event) { follow() })
    system.stats_add("starts", 1)
    log "started {system.stats_get("starts") ?? 0} times, {system.stats_get("jumps") ?? 0} jumps in all"
}
```

## Mod log messages

| Code | ID | Level | Message |
|---|---|---|---|
| 140 | `System.LinkOpened` | Note | `{mod} opened a page on {site} in your browser.` |
| 141 | `System.ClipboardRead` | Note | `{mod} read your clipboard.` |

The services also use the common messages: `Service.Argument` (`out`, `on`, `url`, `text`, `width`, `height`, `size`, `fn`, `name`, `bytes`, `buf`, `flags`, `rgba`), `Service.Limit`, `Service.Handle`, `Service.Thread` and `Service.StructSize` (`LumaSystemFacts` 320 bytes, `LumaSystemDisplay` 56, `LumaSystemSettings` 84). For more information, see [Calling services](calling-services.md#mod-log-messages).

## Further reading

* [About permissions](../../concepts/permissions.md)
* [Calling services](calling-services.md)
