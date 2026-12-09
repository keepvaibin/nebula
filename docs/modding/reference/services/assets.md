---
title: assets service
shortTitle: assets
intro: Find and read the game's files and your mod's, provide files at run time, and cook content while the game runs.
contentType: reference
---

## About the assets service

The `assets` service finds and reads files of the game and of your mod, lets your mod provide files the game reads, and cooks content at run time.

| Service | Version | Permission | C import | LumaScript |
|---|---|---|---|---|
| `assets` | 1.1 | None | `LUMA_SERVICE(slot, "assets", "1.1")` | `use svc.assets` |

The header is `native/include/luma_assets.h`. In LumaScript, a service is called by the last part of its name, such as `assets.` for `assets`. Each function below shows its LumaScript form first and its C form second. For how the forms are made, see [Calling services](calling-services.md). A C mod may import an earlier minor version when it calls only what that version has: each function says the version it needs when it is not 1.0.

### Details from the header

LumaCore's assets service. Layer 1: the game's files as the game reads them, by path: what is there, its bytes, a folder's entries, with the mods' files over the game's or the game's own under them. No permission: every mod may read the game. Every call is the game thread's and returns at once (the store is mapped for the whole session: no call waits on the drive; the first read of a file's bytes may, as the game's own first read of them does). 1.1: a mod's files given to the game at run time (providers), in the game's form or in the disc's, cooked by the game's own cooker.

## Limits and constants

| Name | Value | Description |
|---|---|---|
| `LUMA_ASSETS_PATH_MOST` | `1023` | A path (the game's, from the store's root): '/' between parts, letters in either case, "." and ".." steps; a disc path is taken as the game's (an archive "ObjectData/Kuribo.arc" is the folder "ObjectData/Kuribo", a file inside it "ObjectData/Kuribo.arc/kuribo.bdl" that folder's file; ".szs" likewise). A mod path `<id>:<path>` is the file a mod's layer has at assets/&lt;path&gt;, any mod's. At most `LUMA_ASSETS_PATH_MOST` bytes. |
| `LUMA_ASSETS_GAME_ONLY` | `1` | The game's own file or folder, under any mod's that replaces it. |
| `LUMA_ASSETS_PROVIDE_FILES_MOST` | `4096` | 1.1. At most this many files in one provide, and this many bytes provided by one mod over a session (copies of what it provided and withdrew included: the game may still hold them, so they stay until the game ends; counted by the mod's id, so its reloads and starts again in the session share them). |
| `LUMA_ASSETS_PROVIDE_MOST` | `(256ull * 1024ull * 1024ull)` | 1.1. Bytes one mod may provide over a session, copies of what it provided and withdrew included. |
| `LUMA_ASSETS_COOKS_MOST` | `8` | 1.1. Cooks one mod may have waiting or running at once. |

## Enumerations

### `LumaAssetKind`

What a file holds (the importer's kind of it). Values are only ever added.

| Name | Description |
|---|---|
| `LUMA_ASSET_OTHER = 0` |  |
| `LUMA_ASSET_MODEL = 1` | Bdl, bmd. |
| `LUMA_ASSET_MOTION = 2` | Bck, bca. |
| `LUMA_ASSET_TEXTURE_SRT = 3` | Btk. |
| `LUMA_ASSET_COLOR_KEY = 4` | Bpk. |
| `LUMA_ASSET_TEXTURE_PATTERN = 5` | Btp. |
| `LUMA_ASSET_CLUSTER_KEY = 6` | Blk. |
| `LUMA_ASSET_REGISTER_COLOR = 7` | Brk. |
| `LUMA_ASSET_SOUND_ANIMATION = 8` | Bas. |
| `LUMA_ASSET_MATERIALS = 9` | Bmt. |
| `LUMA_ASSET_VISIBILITY = 10` | Bva. |
| `LUMA_ASSET_MATERIAL_TABLE = 11` | Banmt. |
| `LUMA_ASSET_TEXTURE = 12` | Bti. |
| `LUMA_ASSET_LAYOUT = 13` | Brlyt. |
| `LUMA_ASSET_LAYOUT_ANIMATION = 14` | Brlan. |

### `LumaAssetsEvent`

1.1. Event kinds (`LumaEvent`.kind).

| Name | Description |
|---|---|
| `LUMA_ASSETS_EVENT_COOKED = 1` | Cook's answer, handle the request: status `LUMA_OK` (provided; value the bytes it holds now); `LUMA_E_FORMAT` with data the cooker's words (English UTF-8, not terminated): the cooker refused the file; `LUMA_E_EXISTS`, `LUMA_E_FORMAT` (data null), `LUMA_E_LIMIT`: as provide answers them for the cooked files. |

## Structures

### `LumaAssetInfo`

What is at a path.

Its size in version 1.0 is 32 bytes.

| Name | Description |
|---|---|
| `uint32_t size` | `sizeof(LumaAssetInfo)` as the mod was built: the service fills only what both know. |
| `uint32_t folder` | 1: a folder (an archive is a folder of its files); 0: a file. |
| `uint32_t archive` | 1: a folder that was an archive on the disc (the mods replace it whole). |
| `uint32_t kind` | A file's `LumaAssetKind`; a folder's 0. |
| `uint32_t from_mod` | 1: a mod's file or folder, over the game's or new; 0: the game's own. |
| `uint32_t entries` | A folder's entries (entry's indices 0 to entries - 1); a file's 0. |
| `uint64_t bytes` | A file's length; a folder's 0. |

### `LumaAssetFile`

1.1. One file a mod provides (provide).

| Name | Description |
|---|---|
| `const char* path` | Inside the folder provided: '/' between parts, no "." or ".." parts; null or "" with a count of 1: the file is the path itself. |
| `const void* data` | Its bytes, copied by the call; null only with bytes 0. |
| `uint64_t bytes` | The bytes at `data`. |

## `assets` functions

In C, each function takes your mod (`const LumaMod* mod`) first. LumaScript passes it for you.

### `find`

```lumascript
assets.find(path: text, flags: u32) -> assets.AssetInfo?
```

```c
int32_t find(const LumaMod* mod, const char* path, uint32_t flags, LumaAssetInfo* out);
```

What is at `path` into `*out` (out-&gt;size set by the mod). `LUMA_OK`; nothing there: `LUMA_E_NOT_FOUND` (an answer, not reported). A null or too long path, a null out or out-&gt;size under 8, flags other than `LUMA_ASSETS_GAME_ONLY`: `LUMA_E_ARGUMENT` (reported).

### `bytes`

```lumascript
assets.bytes(path: text, flags: u32) -> bytes?
```

```c
int32_t bytes(const LumaMod* mod, const char* path, uint32_t flags, const void** data, uint64_t* bytes);
```

The bytes of the file at `path`: *data and *bytes. The bytes are the game's, read only, and stay where they are until the game ends (a pointer kept is good all session, from any thread). `LUMA_OK`; nothing there: `LUMA_E_NOT_FOUND`, a folder: `LUMA_E_FORMAT` (answers, not reported); a file of 0 bytes: `LUMA_OK`, *data not null. A null path, data or bytes, wrong flags: `LUMA_E_ARGUMENT` (reported); the system could not map it: `LUMA_E_IO`.

### `entry`

```lumascript
assets.entry(path: text, flags: u32, index: u32) -> (text, assets.AssetInfo)?
```

```c
int32_t entry(const LumaMod* mod, const char* path, uint32_t flags, uint32_t index, char* name, uint32_t name_size, uint32_t* needed, LumaAssetInfo* out);
```

The index-th entry of the folder at `path`: its name (with its terminating 0) into name (name_size bytes) and what it is into `*out` (either may be null). The game's entries come first, in the store's order, then the ones the mods add; with `LUMA_ASSETS_GAME_ONLY` the game's alone (and the game's folder). `LUMA_OK`; index at or past the end: `LUMA_E_NOT_FOUND`; no folder there: `LUMA_E_NOT_FOUND`, a file there: `LUMA_E_FORMAT` (answers); a name longer than name_size - 1: `LUMA_E_TOO_LARGE`, name_size the needed size in *needed when needed is not null (an answer; `*out` is filled). A null path, wrong flags, name null with name_size not 0: `LUMA_E_ARGUMENT` (reported).

### `provide`

```lumascript
assets.provide(path: text, files: list<assets.AssetFile>) -> bool
```

```c
int32_t provide(const LumaMod* mod, const char* path, const LumaAssetFile* files, uint32_t count);
```

Needs `assets` 1.1 or later.

The mod's files for `path`, in the form the game reads (as `bytes` gives a file: a copy of the game's, or cook's output): the game's next look at the path finds them (a file the game holds already, a loaded stage's archive, changes when the game loads it again). A count of 1 with files[0].path null or "": a file at `path`; otherwise an archive at `path` holding these files (sub-folders from their paths), replacing the game's whole. The bytes are copied. find, bytes and entry see them (not with `LUMA_ASSETS_GAME_ONLY`); a folder's entries do not list a path new to the game. A second provide of the mod's own path replaces its first. `LUMA_OK`. Answers (not reported): `LUMA_E_EXISTS` another mod provides the path, or a path under it; `LUMA_E_FORMAT` the path is inside an archive (provide the archive whole), or the game has a folder there and this is a file, a file and this is an archive, or a plain folder (provide its files one by one). Reported: `LUMA_E_ARGUMENT` a null or too long path, null files, a count of 0 or over `LUMA_ASSETS_PROVIDE_FILES_MOST`, a null data with bytes, a file path empty, with an empty, "." or ".." part, or given twice, or a file where another's folder is; `LUMA_E_LIMIT` over `LUMA_ASSETS_PROVIDE_MOST`.

### `withdraw`

```lumascript
assets.withdraw(path: text) -> bool
```

```c
int32_t withdraw(const LumaMod* mod, const char* path);
```

Needs `assets` 1.1 or later.

The game's own again at `path` (what it had before the mod's provide). `LUMA_OK`; the mod provides nothing there: `LUMA_E_NOT_FOUND` (an answer). A null or too long path: `LUMA_E_ARGUMENT` (reported). A mod's stop withdraws everything it provides.

### `cook`

```lumascript
assets.cook(path: text, data: bytes, fn(e: assets.CookedEvent)) -> assets.Request?
wait assets.cook(path: text, data: bytes) -> bytes?
```

```c
int32_t cook(const LumaMod* mod, const char* path, const void* data, uint64_t bytes, LumaEventFn fn, void* user, LumaHandle* request);
```

Needs `assets` 1.1 or later.

A file as the disc has it (a model, a texture, an archive, compressed or not; the name `path` ends with decides how it is read, as at install) cooked by the game's cooker on its own thread, then provided at `path` as provide does. The bytes are copied. `LUMA_PENDING` and *request (not null): a COOKED event follows, to fn(user, event) on a later frame, with handle *request; the request is closed after its event. Answers: `LUMA_E_ABSENT` this game's cooker cannot cook at run time; `LUMA_E_BUSY` `LUMA_ASSETS_COOKS_MOST` cooks wait or run, or the bytes of the mod's waiting cooks and these pass `LUMA_ASSETS_PROVIDE_MOST` (every mod's: four times it). Reported: `LUMA_E_ARGUMENT` a null or too long path, null fn or request, null data or 0 bytes; `LUMA_E_TOO_LARGE` over `LUMA_ASSETS_PROVIDE_MOST` bytes. A mod's stop cancels its cooks (no event).

In a task, `wait` gives the `COOKED` event's result instead of calling a closure.

## Further reading

* [Calling services](calling-services.md)
* [Services reference](index.md)
* [About services](../../concepts/services.md)
* [Permissions](../../concepts/permissions.md)
