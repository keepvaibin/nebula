---
title: draw.native service
shortTitle: draw-native
intro: Reach the graphics device directly from a C mod.
contentType: reference
---

## About the draw.native service

The `draw.native` service gives a C mod direct access to the graphics device. Scripts cannot call it. It needs the `native` permission.

Your function runs on the host's render thread, once for every picture drawn from the game's frame, in-between pictures included. It never runs on the game thread, so your mod must synchronize anything that function shares with your game-thread code. The frame and every handle in it are valid only during the call. When your function returns, leave the target and depth in the states and layouts you were given, with no render pass open and nothing submitted on the host's queue. [Render contract 1](#render-contract-1) says what you find and what you leave. No guard runs there: after your mod stops, the game skips your function, and your library and memory are freed only once a call already running has returned.

| Service | Version | Permission | C import | LumaScript |
|---|---|---|---|---|
| `draw.native` | 1.1 | `native` | `LUMA_SERVICE(slot, "draw.native", "1.1")` | `use svc.draw.native` |

The header is `native/include/luma_draw_native.h`. In LumaScript, a service is called by the last part of its name, such as `native.` for `draw.native`. Each function below shows its LumaScript form first and its C form second. For how the forms are made, see [Calling services](calling-services.md). A C mod may import an earlier minor version when it calls only what that version has: each function says the version it needs when it is not 1.0.

### Render contract 1

The contract holds whatever order and states the renderer works in. The host puts a barrier on each side of your call, so your commands never need to know what it did before them. The frame's `contract` gives the number the host keeps.

| | |
|---|---|
| **Found** | The target in its state for drawing (the state or layout each backend's structure names) and the depth for writing. Every write the host made to them, and to anything else on the device, is finished and visible to any work you record: draws, compute and copies. The target is `width` by `height` from its top left corner. |
| **Left** | The target and depth in those states again. Your own resources stay in whatever state you want. The host waits for all you recorded before its own next work, so the only barriers you need at the end are those that bring back a state you changed. |
| **Order** | `WORLD_BEFORE` runs before the game draws its world. `WORLD_OPAQUE_AFTER` runs once the opaque world is drawn; with ray tracing on, over the traced picture. `WORLD_AFTER` runs after the world's effects, before the scene is scaled to the screen. `PRESENT` runs over everything. |

Direct3D 11 and Metal order their resources themselves, so the host records no barrier there. The contract is the same.

On Direct3D 12, the target and depth are in the states named as `ResourceBarrier` knows them, whichever kind of barrier the host records itself. To use enhanced barriers on one of them, take it to `D3D12_RESOURCE_STATE_COMMON` first, and bring it back from there.

### Shapes in the ray-traced scene

The tracer cannot see what your function draws. To put a shape in the traced scene, give the tracer the same shape as triangles:

1. Ask for it in `luma.json`: [`"renderer": {"trace": true}`](../luma-json.md#renderer). The player is asked nothing more than the `native` permission.
1. On the game thread, call `trace` once with the shape's corners and triangles.
1. Call `trace_place` with where it stands, each time it moves.
1. In your function, leave your own drawing of the shape out when the frame's `traced` is 1. The host draws it in that picture, lit by the tracer. In every other picture, draw it yourself.

The shape is solid and takes its colour from its corners. It is lit, casts shadows and is seen in reflections and through glass, as the shapes the game draws in code are. With ray tracing off, or on a device without it, nothing changes: `traced` is always 0 there.

## Limits and constants

| Name | Value | Description |
|---|---|---|
| `LUMA_DRAW_NATIVE_MOST` | `16` | Functions all mods set at once. |
| `LUMA_RENDER_CONTRACT` | `1` | 1.1. The render contract this header describes. |
| `LUMA_DRAW_NATIVE_TRACED_MOST` | `64` | 1.1. Shapes for the tracer one mod has at once. |
| `LUMA_DRAW_NATIVE_TRACED_ALL_MOST` | `256` | 1.1. Shapes for the tracer all mods have at once. |
| `LUMA_DRAW_NATIVE_TRACED_TRIANGLES_MOST` | `32768` | 1.1. Triangles of those shapes together. |
| `LUMA_DRAW_NATIVE_TRACED_FAR` | `10000000.0f` | 1.1. The farthest from 0 a number of a shape or of its place may be. |

## Types

| Name | Declaration | Description |
|---|---|---|
| `LumaDrawNativeFn` | `typedef void (*LumaDrawNativeFn)(void* user, const LumaDrawNativeFrame* frame);` |  |
| `LumaDrawNativeTraced` | `typedef LumaHandle LumaDrawNativeTraced;` | A shape in the traced scene: owned by the mod until trace_end or its end. |

## Enumerations

### `LumaDrawNativeBackend`

| Name | Description |
|---|---|
| `LUMA_DRAW_NATIVE_D3D12 = 1` |  |
| `LUMA_DRAW_NATIVE_VULKAN = 2` |  |
| `LUMA_DRAW_NATIVE_D3D11 = 3` |  |
| `LUMA_DRAW_NATIVE_METAL = 4` |  |

## Structures

### `LumaDrawNativeD3D12`

D3D12's objects (the pointers are the COM interfaces named).

| Name | Description |
|---|---|
| `void* device` | ID3D12Device*. |
| `void* queue` | ID3D12CommandQueue*: the host's; nothing submitted on it. |
| `void* command_list` | ID3D12GraphicsCommandList*: open, recording the frame. |
| `void* target` | ID3D12Resource*, in D3D12_RESOURCE_STATE_RENDER_TARGET. |
| `uint64_t target_rtv` | D3D12_CPU_DESCRIPTOR_HANDLE.ptr. |
| `uint32_t target_format` | DXGI_FORMAT. |
| `uint32_t depth_format` | DXGI_FORMAT; 0 at the present point. |
| `void* depth` | ID3D12Resource*, D3D12_RESOURCE_STATE_DEPTH_WRITE; null at the present point. |
| `uint64_t depth_dsv` | D3D12_CPU_DESCRIPTOR_HANDLE.ptr; 0 at the present point. |

### `LumaDrawNativeVulkan`

Vulkan's objects (handles as their Vk types: dispatchable as pointers, non-dispatchable as uint64_t).

| Name | Description |
|---|---|
| `void* instance` | VkInstance. |
| `void* physical_device` | VkPhysicalDevice. |
| `void* device` | VkDevice. |
| `void* queue` | VkQueue: the host's; nothing submitted on it. |
| `void* get_instance_proc_addr` | PFN_vkGetInstanceProcAddr. |
| `void* command_buffer` | VkCommandBuffer: recording, outside any render pass. |
| `uint32_t queue_family` |  |
| `uint32_t target_format` | VkFormat. |
| `uint64_t target_image` | VkImage. |
| `uint64_t target_view` | VkImageView. |
| `uint32_t target_layout` | VkImageLayout: COLOR_ATTACHMENT_OPTIMAL. |
| `uint32_t depth_format` | VkFormat; 0 at the present point. |
| `uint64_t depth_image` | VkImage; 0 at the present point. |
| `uint64_t depth_view` | VkImageView; 0 at the present point. |
| `uint32_t depth_layout` | VkImageLayout: DEPTH_STENCIL_ATTACHMENT_OPTIMAL; 0 at the present point. |
| `uint32_t reserved` | 0. |

### `LumaDrawNativeD3D11`

Direct3D 11's objects (the pointers are the COM interfaces named). The function runs on a context state of its own (ID3D11DeviceContext1::SwapDeviceContextState): it starts with nothing bound and binds what it draws with; the host's own state comes back after it.

| Name | Description |
|---|---|
| `void* device` | ID3D11Device1*. |
| `void* context` | ID3D11DeviceContext1*: the immediate context; the host's thread only, during the call. |
| `void* target` | ID3D11Texture2D*. |
| `void* target_rtv` | ID3D11RenderTargetView*. |
| `uint32_t target_format` | DXGI_FORMAT. |
| `uint32_t depth_format` | DXGI_FORMAT; 0 at the present point. |
| `void* depth` | ID3D11Texture2D*; null at the present point. |
| `void* depth_dsv` | ID3D11DepthStencilView*; null at the present point. |

### `LumaDrawNativeMetal`

Metal's objects (the pointers are the Objective-C objects named, borrowed for the call: retain what is kept). The function makes its encoders on `command_buffer` (one at a time, each ended before the function returns), with loadAction Load on the target and the depth to keep what the host drew, and commits nothing. With samples above 1 `target` and `depth` are the multisampled textures: store them (MTLStoreActionStore), the host resolves them. A mod's library may need nothing from the system, so it has no Objective-C runtime of its own: the host gives its entry points, as Vulkan's get_instance_proc_addr is given. Send a message by casting objc_msg_send to the function type of the method (arguments and result as the method declares them), with the selector from sel_register_name and a class from objc_get_class.

| Name | Description |
|---|---|
| `void* device` | id&lt;MTLDevice&gt;. |
| `void* queue` | id&lt;MTLCommandQueue&gt;: the host's; nothing committed on it. |
| `void* command_buffer` | id&lt;MTLCommandBuffer&gt;: recording the frame, no encoder open. |
| `void* target` | id&lt;MTLTexture&gt;: a render target (MTLTextureUsageRenderTarget), `samples` samples. |
| `uint32_t target_format` | MTLPixelFormat. |
| `uint32_t depth_format` | MTLPixelFormat (depth and stencil in one texture); 0 at the present point. |
| `void* depth` | id&lt;MTLTexture&gt;, depth and stencil; null at the present point. |
| `void* objc_msg_send` | `objc_msgSend`. |
| `void* sel_register_name` | SEL sel_registerName(const char*). |
| `void* objc_get_class` | id objc_getClass(const char*). |

### `LumaDrawNativeFrame`

The frame a function draws into (nebula_frame_list.h's NebulaFrame is this struct).

| Name | Description |
|---|---|
| `uint32_t size` | `sizeof(LumaDrawNativeFrame)`. |
| `uint32_t backend` | `LumaDrawNativeBackend`. |
| `uint32_t point` | `LumaDrawPoint`: WORLD_BEFORE, WORLD_OPAQUE_AFTER, WORLD_AFTER or PRESENT. |
| `uint32_t game_frame` | The game frame that made the frame list. |
| `uint32_t picture` | 0, 1, ...: the pictures the host draws from one game frame. |
| `uint32_t width` | The target's pixels. |
| `uint32_t height` |  |
| `uint32_t samples` | The target's and depth's samples: 1, 2, 4 or 8 (the scene's may be multisampled). |
| `float view[16]` | The scene camera's eye from world (the game's 3x4 camera, then 0 0 0 1), rows of four; zero at PRESENT. |
| `float projection[16]` | Clip from eye as the host draws the scene into this target, in the backend's own clip convention (its depth range and direction, its jitter this picture), rows of four: a vertex drawn with projection x view meets the scene's depth exactly; zero at PRESENT. |
| `LumaDrawNativeD3D12 d3d12` | Backend D3D12. |
| `LumaDrawNativeVulkan vulkan` | Backend VULKAN. |
| `LumaDrawNativeD3D11 d3d11` | Backend D3D11. |
| `LumaDrawNativeMetal metal` | Backend METAL. |
| `double time` | 1.1. The game's time at this picture, seconds: it moves on evenly from picture to picture at any frame rate, so an animation made from it runs at one speed (`picture` is an id only). |
| `uint32_t contract` | 1.1. `LUMA_RENDER_CONTRACT` as the host keeps it. |
| `uint32_t traced` | 1.1. 1: the tracer lights this picture and the host draws the mod's placed shapes (trace); 0: it does not, and nothing of them is drawn but by the mod (last: `size` tells a function built before these how far the struct goes). |

### `LumaDrawNativeVertex`

A corner of a shape for the tracer.

| Name | Description |
|---|---|
| `float position[3]` |  |
| `float normal[3]` | The surface's way out there (any length); 0, 0, 0: the triangle's own. |
| `LumaColor colour` | 0xRRGGBBAA, the surface's color (sRGB); its alpha is not read: a traced shape is solid. |

### `LumaDrawNativeMesh`

A shape for the tracer: triangles, three indices each.

| Name | Description |
|---|---|
| `uint32_t size` | `sizeof(LumaDrawNativeMesh)` as the mod was built. |
| `uint32_t vertex_count` |  |
| `uint32_t index_count` | A multiple of 3. |
| `uint32_t reserved` | 0. |
| `const LumaDrawNativeVertex* vertices` |  |
| `const uint32_t* indices` |  |

## `draw.native` functions

In C, each function takes your mod (`const LumaMod* mod`) first. LumaScript passes it for you.

### `at`

```c
int32_t at(const LumaMod* mod, LumaDrawPoint point, LumaDrawNativeFn fn, void* user);
```

C only. Scripts cannot call this function.

Call it on the game thread. `fn(user, frame)` runs at `point` from the next frame on (null: removed). Points `LUMA_DRAW_WORLD_BEFORE`, WORLD_OPAQUE_AFTER and WORLD_AFTER draw into the scene's target with its depth, PRESENT into the picture shown (no depth). `LUMA_OK`. Another point: `LUMA_E_ARGUMENT` (reported); `LUMA_DRAW_NATIVE_MOST` set by all mods: `LUMA_E_LIMIT` (reported). One function a point a mod: a second replaces the first.

### `backend`

```c
int32_t backend(const LumaMod* mod, uint32_t* out);
```

C only. Scripts cannot call this function.

Call it on the game thread. The host's backend (`LumaDrawNativeBackend`), the same all session. It returns `LUMA_OK` and sets `*out`; a null out: `LUMA_E_ARGUMENT` (reported).

### `trace`

```c
int32_t trace(const LumaMod* mod, const LumaDrawNativeMesh* mesh, LumaDrawNativeTraced* out);
```

Needs `draw.native` 1.1 or later.

C only. Scripts cannot call this function.

Call it on the game thread. A shape for the tracer, copied: not in the scene until trace_place. For a mod whose luma.json has "renderer": {"trace": true}; another: `LUMA_E_DENIED` (reported). `LUMA_OK` and `*out`, with ray tracing off too (the shape is there when the player turns it on). A null mesh or out, no corners or triangles, an index past the corners, a number that is not finite or farther than `LUMA_DRAW_NATIVE_TRACED_FAR`: `LUMA_E_ARGUMENT` (reported); one of the limits on such shapes: `LUMA_E_LIMIT` (reported).

### `trace_place`

```c
int32_t trace_place(const LumaMod* mod, LumaDrawNativeTraced shape, const float matrix[12]);
```

Needs `draw.native` 1.1 or later.

C only. Scripts cannot call this function.

Call it on the game thread. The shape stands at `matrix` (rows of four: the world from the shape) in every scene from the next frame on, until the next call; a null matrix takes it out of the scene and keeps it. Pictures between two frames show it between its two places, as they show everything. `LUMA_OK`; an ended shape or another mod's: `LUMA_E_HANDLE` (reported); a number not finite or too far: `LUMA_E_ARGUMENT` (reported).

### `trace_end`

```c
int32_t trace_end(const LumaMod* mod, LumaDrawNativeTraced shape);
```

Needs `draw.native` 1.1 or later.

C only. Scripts cannot call this function.

Call it on the game thread. The shape is gone from the next frame. `LUMA_OK`; `LUMA_E_HANDLE` as trace_place.

## Further reading

* [Calling services](calling-services.md)
* [Services reference](index.md)
* [About services](../../concepts/services.md)
* [Permissions](../../concepts/permissions.md)
