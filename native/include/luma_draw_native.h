/* SPDX-License-Identifier: GPL-3.0-only */
/* LumaCore's draw.native service (docs/modding/reference/services/draw.md): a mod's own GPU commands at a draw point, with
   the device's own handles. Import: LUMA_SERVICE(slot, "draw.native", "1.0"); permission `native` (services-registry
   5.1): a mod the player did not grant it cannot bind the service.

   A mod's function runs on the host's render thread when the host reaches the point in the frame it draws, once for
   each picture it draws from the game's frame (interpolated pictures too); never on the game thread, so the mod
   synchronizes what that function shares with its game-thread code itself. The frame and every handle in it are valid
   only during the call. The function leaves the target and depth in the states and layouts given, no render pass open,
   nothing submitted on the host's queue; the host sets its own state again after it. No guard runs there (the
   `native` permission's consent says the mod has full access): the game skips the function of a stopped mod; one running
   goes on, and the mod's library and memory go only after it returned (the game thread does not wait for it).

   Render contract 1 (LUMA_RENDER_CONTRACT, also in the frame): what the function finds and what it leaves, whatever order
   and states the renderer works in. The host puts a barrier on each side of the call.
   - Found: the target in its state for drawing (the state or layout each backend's struct names), the depth for writing;
     every write the host made to them, and to anything else on the device, finished and visible to any work the function
     records (draws, compute, copies). The target is `width` x `height` from its top left corner; a larger resource holds
     nothing beyond it. On Direct3D 12 the states are as D3D12_RESOURCE_STATE_* barriers know them, whichever kind the host
     records itself; a function that wants enhanced barriers takes a target to the common state first, and back from there.
   - Left: the target and depth in those states again, the function's own resources in whatever state it wants. The host
     waits for all the function recorded before its own next work, so the function needs no barrier at its end but those
     that bring back a state it changed.
   - Order: WORLD_BEFORE runs before the game draws its world, WORLD_OPAQUE_AFTER once the opaque world is drawn (with ray
     tracing on, over the traced picture), WORLD_AFTER after the world's effects and before the scene is scaled to the
     screen, PRESENT over everything.

   Ray tracing (1.1). The tracer cannot see what a function draws. A mod whose luma.json has "renderer": {"trace": true}
   gives it the same shape as triangles (trace): from then on the shape is in the traced scene wherever the mod places it,
   so it is lit, casts shadows and is seen in reflections and through glass, as the game's own code-drawn shapes are. In a
   picture the tracer lights (the frame's `traced` is 1) the host draws those shapes itself, and the mod's function leaves
   its own drawing of them out; in every other picture the function draws them, as it would without the tracer. */
#ifndef LUMA_DRAW_NATIVE_H
#define LUMA_DRAW_NATIVE_H

#include <stdint.h>

#include "luma_draw.h"
#include "luma_services.h"

#ifdef __cplusplus
extern "C" {
#endif

#define LUMA_DRAW_NATIVE_NAME "draw.native"
#define LUMA_DRAW_NATIVE_MAJOR 1u
#define LUMA_DRAW_NATIVE_MINOR 1u
#define LUMA_DRAW_NATIVE_PERMISSION "native"

/* Functions all mods set at once. */
#define LUMA_DRAW_NATIVE_MOST 16u
/* 1.1. The render contract this header describes. */
#define LUMA_RENDER_CONTRACT 1u
/* 1.1. Shapes for the tracer one mod has at once. */
#define LUMA_DRAW_NATIVE_TRACED_MOST 64u
/* 1.1. Shapes for the tracer all mods have at once. */
#define LUMA_DRAW_NATIVE_TRACED_ALL_MOST 256u
/* 1.1. Triangles of those shapes together. */
#define LUMA_DRAW_NATIVE_TRACED_TRIANGLES_MOST 32768u
/* 1.1. The farthest from 0 a number of a shape or of its place may be. */
#define LUMA_DRAW_NATIVE_TRACED_FAR 10000000.0f

typedef enum LumaDrawNativeBackend {
    LUMA_DRAW_NATIVE_D3D12 = 1,
    LUMA_DRAW_NATIVE_VULKAN = 2,
    LUMA_DRAW_NATIVE_D3D11 = 3,
    LUMA_DRAW_NATIVE_METAL = 4
} LumaDrawNativeBackend;

/* D3D12's objects (the pointers are the COM interfaces named). */
typedef struct LumaDrawNativeD3D12 {
    void* device;              /* ID3D12Device* */
    void* queue;               /* ID3D12CommandQueue*: the host's; nothing submitted on it */
    void* command_list;        /* ID3D12GraphicsCommandList*: open, recording the frame */
    void* target;              /* ID3D12Resource*, in D3D12_RESOURCE_STATE_RENDER_TARGET */
    uint64_t target_rtv;       /* D3D12_CPU_DESCRIPTOR_HANDLE.ptr */
    uint32_t target_format;    /* DXGI_FORMAT */
    uint32_t depth_format;     /* DXGI_FORMAT; 0 at the present point */
    void* depth;               /* ID3D12Resource*, D3D12_RESOURCE_STATE_DEPTH_WRITE; null at the present point */
    uint64_t depth_dsv;        /* D3D12_CPU_DESCRIPTOR_HANDLE.ptr; 0 at the present point */
} LumaDrawNativeD3D12;

/* Vulkan's objects (handles as their Vk types: dispatchable as pointers, non-dispatchable as uint64_t). */
typedef struct LumaDrawNativeVulkan {
    void* instance;                 /* VkInstance */
    void* physical_device;          /* VkPhysicalDevice */
    void* device;                   /* VkDevice */
    void* queue;                    /* VkQueue: the host's; nothing submitted on it */
    void* get_instance_proc_addr;   /* PFN_vkGetInstanceProcAddr */
    void* command_buffer;           /* VkCommandBuffer: recording, outside any render pass */
    uint32_t queue_family;
    uint32_t target_format;         /* VkFormat */
    uint64_t target_image;          /* VkImage */
    uint64_t target_view;           /* VkImageView */
    uint32_t target_layout;         /* VkImageLayout: COLOR_ATTACHMENT_OPTIMAL */
    uint32_t depth_format;          /* VkFormat; 0 at the present point */
    uint64_t depth_image;           /* VkImage; 0 at the present point */
    uint64_t depth_view;            /* VkImageView; 0 at the present point */
    uint32_t depth_layout;          /* VkImageLayout: DEPTH_STENCIL_ATTACHMENT_OPTIMAL; 0 at the present point */
    uint32_t reserved;
} LumaDrawNativeVulkan;

/* Direct3D 11's objects (the pointers are the COM interfaces named). The function runs on a context state of its own
   (ID3D11DeviceContext1::SwapDeviceContextState): it starts with nothing bound and binds what it draws with; the host's
   own state comes back after it. */
typedef struct LumaDrawNativeD3D11 {
    void* device;              /* ID3D11Device1* */
    void* context;             /* ID3D11DeviceContext1*: the immediate context; the host's thread only, during the call */
    void* target;              /* ID3D11Texture2D* */
    void* target_rtv;          /* ID3D11RenderTargetView* */
    uint32_t target_format;    /* DXGI_FORMAT */
    uint32_t depth_format;     /* DXGI_FORMAT; 0 at the present point */
    void* depth;               /* ID3D11Texture2D*; null at the present point */
    void* depth_dsv;           /* ID3D11DepthStencilView*; null at the present point */
} LumaDrawNativeD3D11;

/* Metal's objects (the pointers are the Objective-C objects named, borrowed for the call: retain what is kept). The
   function makes its encoders on `command_buffer` (one at a time, each ended before the function returns), with
   loadAction Load on the target and the depth to keep what the host drew, and commits nothing. With samples above 1
   `target` and `depth` are the multisampled textures: store them (MTLStoreActionStore), the host resolves them.
   A mod's library may need nothing from the system, so it has no Objective-C runtime of its own: the host gives its
   entry points, as Vulkan's get_instance_proc_addr is given. Send a message by casting objc_msg_send to the function
   type of the method (arguments and result as the method declares them), with the selector from sel_register_name and
   a class from objc_get_class. */
typedef struct LumaDrawNativeMetal {
    void* device;              /* id<MTLDevice> */
    void* queue;               /* id<MTLCommandQueue>: the host's; nothing committed on it */
    void* command_buffer;      /* id<MTLCommandBuffer>: recording the frame, no encoder open */
    void* target;              /* id<MTLTexture>: a render target (MTLTextureUsageRenderTarget), `samples` samples */
    uint32_t target_format;    /* MTLPixelFormat */
    uint32_t depth_format;     /* MTLPixelFormat (depth and stencil in one texture); 0 at the present point */
    void* depth;               /* id<MTLTexture>, depth and stencil; null at the present point */
    void* objc_msg_send;       /* objc_msgSend */
    void* sel_register_name;   /* SEL sel_registerName(const char*) */
    void* objc_get_class;      /* id objc_getClass(const char*) */
} LumaDrawNativeMetal;

/* The frame a function draws into (nebula_frame_list.h's NebulaFrame is this struct). */
typedef struct LumaDrawNativeFrame {
    uint32_t size;          /* sizeof(LumaDrawNativeFrame) */
    uint32_t backend;       /* LumaDrawNativeBackend */
    uint32_t point;         /* LumaDrawPoint: WORLD_BEFORE, WORLD_OPAQUE_AFTER, WORLD_AFTER or PRESENT */
    uint32_t game_frame;    /* the game frame that made the frame list */
    uint32_t picture;       /* 0, 1, ...: the pictures the host draws from one game frame */
    uint32_t width;         /* the target's pixels */
    uint32_t height;
    uint32_t samples;       /* the target's and depth's samples: 1, 2, 4 or 8 (the scene's may be multisampled) */
    float view[16];         /* the scene camera's eye from world (the game's 3x4 camera, then 0 0 0 1), rows of four;
                               zero at PRESENT */
    float projection[16];   /* clip from eye as the host draws the scene into this target, in the backend's own clip
                               convention (its depth range and direction, its jitter this picture), rows of four: a
                               vertex drawn with projection x view meets the scene's depth exactly; zero at PRESENT */
    LumaDrawNativeD3D12 d3d12;    /* backend D3D12 */
    LumaDrawNativeVulkan vulkan;  /* backend VULKAN */
    LumaDrawNativeD3D11 d3d11;    /* backend D3D11 */
    LumaDrawNativeMetal metal;    /* backend METAL */
    double time;            /* 1.1. The game's time at this picture, seconds: it moves on evenly from picture to picture at any
                               frame rate, so an animation made from it runs at one speed (`picture` is an id only) */
    uint32_t contract;      /* 1.1. LUMA_RENDER_CONTRACT as the host keeps it */
    uint32_t traced;        /* 1.1. 1: the tracer lights this picture and the host draws the mod's placed shapes (trace); 0:
                               it does not, and nothing of them is drawn but by the mod (last: `size` tells a function built
                               before these how far the struct goes) */
} LumaDrawNativeFrame;

typedef void (*LumaDrawNativeFn)(void* user, const LumaDrawNativeFrame* frame);

/* A corner of a shape for the tracer. */
typedef struct LumaDrawNativeVertex {
    float position[3];
    float normal[3];  /* the surface's way out there (any length); 0, 0, 0: the triangle's own */
    LumaColor colour; /* 0xRRGGBBAA, the surface's colour (sRGB); its alpha is not read: a traced shape is solid */
} LumaDrawNativeVertex;

/* A shape for the tracer: triangles, three indices each. */
typedef struct LumaDrawNativeMesh {
    uint32_t size;         /* sizeof(LumaDrawNativeMesh) as the mod was built */
    uint32_t vertex_count;
    uint32_t index_count;  /* a multiple of 3 */
    uint32_t reserved;     /* 0 */
    const LumaDrawNativeVertex* vertices;
    const uint32_t* indices;
} LumaDrawNativeMesh;

/* A shape in the traced scene: owned by the mod until trace_end or its end. */
typedef LumaHandle LumaDrawNativeTraced;

typedef struct LumaDrawNativeService {
    LumaServiceTable base;
    /* 1.0. Game thread. `fn(user, frame)` runs at `point` from the next frame on (null: removed). Points
       LUMA_DRAW_WORLD_BEFORE, WORLD_OPAQUE_AFTER and WORLD_AFTER draw into the scene's target with its depth, PRESENT into
       the picture shown (no depth). LUMA_OK. Another point: LUMA_E_ARGUMENT, reported; LUMA_DRAW_NATIVE_MOST set by all
       mods: LUMA_E_LIMIT, reported. One function a point a mod: a second replaces the first. */
    int32_t (*at)(const LumaMod* mod, LumaDrawPoint point, LumaDrawNativeFn fn, void* user);
    /* 1.0. Game thread. The host's backend (LumaDrawNativeBackend), the same all session. LUMA_OK and *out; a null out:
       LUMA_E_ARGUMENT, reported. */
    int32_t (*backend)(const LumaMod* mod, uint32_t* out);
    /* 1.1. Game thread. A shape for the tracer, copied: not in the scene until trace_place. For a mod whose luma.json has
       "renderer": {"trace": true}; another: LUMA_E_DENIED, reported. LUMA_OK and *out, with ray tracing off too (the shape
       is there when the player turns it on). A null mesh or out, no corners or triangles, an index past the corners, a
       number that is not finite or farther than LUMA_DRAW_NATIVE_TRACED_FAR: LUMA_E_ARGUMENT, reported; one of the
       limits on such shapes: LUMA_E_LIMIT, reported. */
    int32_t (*trace)(const LumaMod* mod, const LumaDrawNativeMesh* mesh, LumaDrawNativeTraced* out);
    /* 1.1. Game thread. The shape stands at `matrix` (rows of four: the world from the shape) in every scene from the next
       frame on, until the next call; a null matrix takes it out of the scene and keeps it. Pictures between two frames
       show it between its two places, as they show everything. LUMA_OK; an ended shape or another mod's: LUMA_E_HANDLE,
       reported; a number not finite or too far: LUMA_E_ARGUMENT, reported. */
    int32_t (*trace_place)(const LumaMod* mod, LumaDrawNativeTraced shape, const float matrix[12]);
    /* 1.1. Game thread. The shape is gone from the next frame. LUMA_OK; LUMA_E_HANDLE as trace_place. */
    int32_t (*trace_end)(const LumaMod* mod, LumaDrawNativeTraced shape);
} LumaDrawNativeService;

#ifdef __cplusplus
}
#endif

#endif
