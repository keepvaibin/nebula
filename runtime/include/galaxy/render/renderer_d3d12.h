#pragma once

// RendererD3D12: device, swap chain, scene target/display picture render targets, per-frame upload
// rings, draw submission, and presentation.
//
// Frame pipelining: kFramesInFlight frames are recorded ahead of the GPU;
// begin_frame() waits only on the fence of frame N - kFramesInFlight. A full
// CPU/GPU sync happens only in shutdown() and on resize.
//
// All draws target the offscreen scene target (colour R10G10B10A2 + depth
// D32_FLOAT_S8X24_UINT, reversed Z). present()
// aspect-fits a display picture into the swap-chain backbuffer.
//
// begin_frame() is the sole PSO-publication point: it drains the
// PipelineCache completion queue before any command-list recording starts.

#include "galaxy/platform_time.h"
#include "galaxy/render/display_outputs.h"
#include "galaxy/windows_api.h"
#include <d3d12.h>
#include <dxgi1_4.h>
#include <d3d12sdklayers.h>
#include <wrl/client.h>

#include "galaxy/render/temporal_hold.h"
#include "galaxy/render/game_bloom_shape.h"
#include "galaxy/render/scene_camera_shape.h"
#include "galaxy/render/fsr_frame_generation.h"
#include "galaxy/render/utility_shaders.h"
#include "galaxy/render/frame_pass.h"
#include "galaxy/render/temporal_upscaler.h"
#include "galaxy/render/gpu_upload_ring.h"
#include "galaxy/render/post_process.h"
#include "galaxy/render/display_modes.h"
#include "galaxy/render/dxgi_memory.h"
#include "galaxy/render/os_hdr.h"
#include "galaxy/render/ambient_occlusion.h"
#include "galaxy/render/compose_rows_d3d12.h"
#include "galaxy/render/scene_camera.h"
#include "galaxy/render/game_bloom.h"
#include "galaxy/render/scene_view.h"
#include "galaxy/render/rt/rt_backend.h"
#include "galaxy/render/gpu_placed_textures.h"
#include "galaxy/render/gpu_pass_times.h"
#include "galaxy/render/texture_sampler.h"
#include "galaxy/render/gpu_types.h"
#include "galaxy/render/renderer_common.h"
#include "render/core/gpu_encoder.h"
#include "render/core/ao_misses.h"
#include "render/core/draw_record.h"
#include "render/core/retire_ring.h"
#include "galaxy/render/render_config.h"
#include "galaxy/render/upscaler_status.h"
#include "galaxy/render/frame_schedule.h"
#include "galaxy/render/present_rate.h"
#include "galaxy/render/present_slots.h"
#include "galaxy/render/window_owner.h"
#include "galaxy/render_api.h"
#include "galaxy/render/mod_post.h"
#include "galaxy/render/idle_clock.h"
#include "galaxy/render/dynamic_resolution.h"
#include <nebula_frame_list.h>

#include <array>
#include <bit>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <span>
#include <atomic>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace galaxy::render {

class TextureStore;
struct TextureHandle;

namespace detail {

// One shared CPU-only conversion RTV. Its contents are the identity being
// cached, not any individual destination's last use of that descriptor.
class ConversionRtvSlot {
public:
    // True when a descriptor write was required. All slot writes go through
    // this method; reset before replacing its device or descriptor heap.
    [[nodiscard]] bool bind(
        ID3D12Device* device, ID3D12Resource* resource,
        D3D12_CPU_DESCRIPTOR_HANDLE descriptor);
    void reset() noexcept {
        resource_.Reset();
        descriptor_ = {};
    }

private:
    // Retain identity so freed resource-pointer reuse cannot fake a match.
    Microsoft::WRL::ComPtr<ID3D12Resource> resource_;
    D3D12_CPU_DESCRIPTOR_HANDLE descriptor_{};
};

}  // namespace detail

// The scene: the art's own blending, in gamma, at 10 bits a channel. No shader reads its alpha.
inline constexpr DXGI_FORMAT kSceneColorFormat = DXGI_FORMAT_R10G10B10A2_UNORM;
// A texture target's colour: the game keeps masks in its alpha.
inline constexpr DXGI_FORMAT kTargetColorFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
// The wide 3D scene's target (RendererD3D12::begin_wide_scene): light past white stays, display-encoded above 1 as below,
// until the camera at the scene's end brings it into the scene target. With HDR output (float_scene_) the scene target,
// the output scene and the frame shown take it: the light past white goes on to the last write.
inline constexpr DXGI_FORMAT kSceneHdrColorFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;
// Motion vectors for temporal upscaling: render pixels, current -> previous.
inline constexpr DXGI_FORMAT kMotionVectorFormat = DXGI_FORMAT_R16G16_FLOAT;
// The visibility buffer's word, the draw's item from 1 and its triangle (galaxy/render/rt/vis_buffer.h kVisFormat).
inline constexpr DXGI_FORMAT kVisFormatD3D12 = DXGI_FORMAT_R32G32_UINT;
// The clear layer's first interface's own depth (vis_buffer.h): 32-bit, reversed, no stencil.
inline constexpr DXGI_FORMAT kWaterDepthFormatD3D12 = DXGI_FORMAT_D32_FLOAT;
// Reactive mask for temporal upscaling: blended draws' alpha, max-blended.
inline constexpr DXGI_FORMAT kReactiveMaskFormat = DXGI_FORMAT_R8_UNORM;
// The effects layer (kRenderStateLayerTarget): its colour (what the effects added, as they blended into the scene target) and
// transmittance (the product of their destination factors), in the scene target's own encoding.
inline constexpr DXGI_FORMAT kLayerFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;
// Scene depth: 32-bit float with stencil (the shadow volumes); reversed Z keeps its precision across the range.
inline constexpr DXGI_FORMAT kSceneDepthResourceFormat = DXGI_FORMAT_R32G8X24_TYPELESS;
inline constexpr DXGI_FORMAT kSceneDepthFormat = DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
inline constexpr DXGI_FORMAT kSceneDepthSrvFormat = DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
inline constexpr double kSceneDepthBytes = 8.0;  // per pixel and sample
inline constexpr DXGI_FORMAT kBackbufferFormat = DXGI_FORMAT_R8G8B8A8_UNORM;

// Builds the graphics root signature used by RendererD3D12. Root
// CBV b0 is visible to both VS and GS because line and point expansion
// reads its scale-aware raster constants in the geometry stage.
[[nodiscard]] HRESULT create_draw_root_signature(
    ID3D12Device* device,
    ID3D12RootSignature** root_signature) noexcept;

[[nodiscard]] D3D12_SAMPLER_DESC build_sampler_desc_from_key(
    const SamplerKey& key,
    const RenderConfig& cfg) noexcept;

// The sampler heap's last slots, which no draw is given: the samplers of the tracer's passes and programs, linear and wrapping,
// nearest and clamping, linear and clamping, in this order. They have no static ones (utility_pipeline_d3d12.h make_root_signature).
inline constexpr unsigned kWrapSamplerSlot = kSamplerHeapSlots - 3u;

// The one shader-visible CBV/SRV/UAV heap, bound once per command list:
//   [texture region][persistent descriptors][one segment per frame in flight]
// The texture region holds the draws' texture views (slot n = TextureStore index n, the last slot the null view) and is the
// only part that grows: resize_textures builds a larger heap and the others move with it. Everything else is written into a
// CPU-only shadow heap ([persistent][segments][null block]) and copied to the heap from there: a descriptor is never copied
// out of the shader-visible heap, and a replaced heap is rebuilt from the shadow. A persistent descriptor is named by its
// index in the persistent region, so it keeps its name when the heap is replaced; gpu_at turns it into a handle of the
// current heap. A transient table's handle belongs to the heap that was current when it was allocated.
class DescriptorRing {
public:
    // The most descriptors one shader-visible CBV/SRV/UAV heap holds on every resource binding tier. Tiers 1 and 2 stop there; tier 3
    // names no limit (the renderer passes a larger heap_limit and the heap doubles until the device refuses one).
    static constexpr unsigned kMaxHeapDescriptors = 1000000u;

    // Caller must have retired all GPU references to this heap.
    void reset() noexcept;
    // `texture_descriptors` slots first (the last one the caller's null view), then the persistent descriptors, then one
    // segment of `descriptors_per_frame` per frame in flight.
    // `heap_limit`: the most descriptors the device's shader-visible heap takes (see kMaxHeapDescriptors).
    bool initialize(
        ID3D12Device* device,
        D3D12_DESCRIPTOR_HEAP_TYPE type,
        unsigned descriptors_per_frame,
        unsigned frames_in_flight,
        unsigned persistent_descriptors = 0,
        unsigned texture_descriptors = 0,
        unsigned heap_limit = kMaxHeapDescriptors);
    [[nodiscard]] unsigned heap_limit() const noexcept { return heap_limit_; }
    // The sampler heap that goes with this heap in bind().
    void set_sampler_heap(ID3D12DescriptorHeap* heap) noexcept { sampler_heap_ = heap; }
    void begin_frame(unsigned frame_slot);

    // A table of this frame's segment: `cpu` is its place in the shadow heap (write views there), `gpu` its place in the
    // heap. Unwritten slots hold the null SRV. flush() copies the frame's tables into the heap.
    struct Table {
        D3D12_CPU_DESCRIPTOR_HANDLE cpu{};
        D3D12_GPU_DESCRIPTOR_HANDLE gpu{};
    };
    // Reserves `count` consecutive slots; the caller writes views at `cpu` (write_view).
    Table allocate(unsigned count);
    // Writes a view of `resource` (nullptr: a null view) at `at`, a slot of a table of this ring (allocate), made there.
    // No view is kept between frames: a cache of made views copied from a CPU-only heap (85eeb6d67) measured no faster
    // than making each in place (P-026, 12-05). A UAV has no counter resource.
    void write_view(D3D12_CPU_DESCRIPTOR_HANDLE at, ID3D12Resource* resource,
                    const D3D12_SHADER_RESOURCE_VIEW_DESC& desc);
    void write_view(D3D12_CPU_DESCRIPTOR_HANDLE at, ID3D12Resource* resource,
                    const D3D12_UNORDERED_ACCESS_VIEW_DESC& desc);
    // Copies this frame's tables from the shadow heap into the heap (before the frame's command list is submitted).
    void flush();

    // A table of the persistent region: written at `cpu`, then commit() copies it into the heap. Never rewound; the
    // descriptors must stay unchanged while the GPU reads them.
    struct Persistent {
        D3D12_CPU_DESCRIPTOR_HANDLE cpu{};
        std::uint32_t index = 0u;  // in the persistent region
    };
    static constexpr std::uint32_t kNoPersistent = ~0u;
    // `count` consecutive persistent descriptors. When the region is full it doubles: a new heap and a new persistent shadow
    // replace the old (the descriptors keep their indices; the frame segments move up, and this frame's tables so far are
    // copied into the new heap). Hold the index, not `cpu`: persistent_cpu(index) is the current place in the shadow. The replaced
    // heap goes to take_replaced().
    Persistent allocate_persistent(unsigned count);
    [[nodiscard]] D3D12_CPU_DESCRIPTOR_HANDLE persistent_cpu(std::uint32_t index) const noexcept;
    // Called when a frame segment's growth (allocate) has put a new heap in place of the current one: its texture
    // region is empty, and whoever fills that region fills it again.
    void on_frames_grown(void (*fn)(void*), void* owner) noexcept {
        replaced_fn_ = fn;
        replaced_owner_ = owner;
    }
    // The heaps growth replaced, for the renderer to free once the GPU is past the commands that may read them.
    [[nodiscard]] std::vector<Microsoft::WRL::ComPtr<ID3D12DescriptorHeap>> take_replaced() noexcept { return std::exchange(replaced_, {}); }
    // The most a frame's segment and the persistent region have held (diagnostics). A segment that a frame fills doubles, as the
    // persistent region does (grow_frames); its first size is kSrvPerFrame.
    [[nodiscard]] unsigned frame_high_water() const noexcept { return frame_high_water_; }
    [[nodiscard]] unsigned persistent_used() const noexcept { return persistent_cursor_; }
    [[nodiscard]] unsigned persistent_capacity() const noexcept { return persistent_descriptors_; }
    // Copies `count` descriptors from `table` into the heap.
    void commit(const Persistent& table, unsigned count);
    // The handle of persistent descriptor `index` in the current heap.
    [[nodiscard]] D3D12_GPU_DESCRIPTOR_HANDLE gpu_at(std::uint32_t index) const noexcept;

    [[nodiscard]] ID3D12DescriptorHeap* heap() const { return heap_.Get(); }
    // The bytes of the shader-visible heap and of the heaps growth replaced that are not yet freed (video memory).
    [[nodiscard]] std::uint64_t heap_bytes() const noexcept;
    // The texture region.
    [[nodiscard]] std::uint32_t texture_slots() const noexcept { return texture_descriptors_; }
    [[nodiscard]] D3D12_CPU_DESCRIPTOR_HANDLE texture_cpu(std::uint32_t slot) const noexcept;
    [[nodiscard]] D3D12_GPU_DESCRIPTOR_HANDLE texture_gpu_start() const noexcept;
    // Descriptors outside the texture region.
    [[nodiscard]] unsigned ring_descriptors() const noexcept {
        return persistent_descriptors_ + descriptors_per_frame_ * frames_in_flight_;
    }
    // A heap with `texture_descriptors` texture slots takes the place of the current one: the persistent descriptors and the
    // frame's tables so far are copied into it, and the texture slots are the caller's to fill (the earlier slots move with
    // the textures' own CPU views). Returns the replaced heap, which commands already recorded still read: free it once the
    // GPU is past them. Throws past kMaxHeapDescriptors; an empty result when the count is not larger.
    [[nodiscard]] Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> resize_textures(unsigned texture_descriptors);

    // Sets the heap (and the sampler heap given to set_sampler_heap) on `list` unless this list already has them. A new
    // frame or a new heap asks again; forget_bound() after code that sets heaps of its own (a library's dispatch).
    void bind(ID3D12GraphicsCommandList* list);
    // The sampler heap's slot kWrapSamplerSlot + `past` (0 linear and wrapping, 1 nearest and clamping, 2 linear and clamping),
    // once bind() has set it.
    [[nodiscard]] D3D12_GPU_DESCRIPTOR_HANDLE wrap_sampler(unsigned past = 0u) const noexcept;
    void forget_bound() noexcept { bound_list_ = nullptr; }

private:
    void grow_persistent(unsigned persistent);
    void grow_frames(unsigned per_frame);
    void (*replaced_fn_)(void*) = nullptr;
    void* replaced_owner_ = nullptr;
    [[nodiscard]] D3D12_CPU_DESCRIPTOR_HANDLE shadow_at(unsigned index) const noexcept;
    [[nodiscard]] D3D12_CPU_DESCRIPTOR_HANDLE heap_cpu_at(unsigned index) const noexcept;  // a ring index, past the textures
    void fill_null(unsigned index, unsigned count);
    void copy_in(unsigned index, unsigned count);  // shadow -> heap, both by ring index
    ID3D12Device* device_ = nullptr;
    D3D12_DESCRIPTOR_HEAP_TYPE type_{};
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> heap_;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> shadow_;             // CPU only: [frame segments][null block]
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> persistent_shadow_;  // CPU only: [persistent]; replaced when it grows
    std::vector<Microsoft::WRL::ComPtr<ID3D12DescriptorHeap>> replaced_;
    unsigned heap_limit_ = kMaxHeapDescriptors;
    unsigned frame_slot_ = 0;
    unsigned frame_high_water_ = 0;
    ID3D12DescriptorHeap* sampler_heap_ = nullptr;
    ID3D12GraphicsCommandList* bound_list_ = nullptr;
    ID3D12DescriptorHeap* bound_heap_ = nullptr;
    bool frame_ready_ = false;
    unsigned texture_descriptors_ = 0;
    unsigned persistent_descriptors_ = 0;
    unsigned persistent_cursor_ = 0;
    unsigned descriptors_per_frame_ = 0;
    unsigned frame_base_ = 0;  // ring index of this frame's segment
    unsigned cursor_ = 0;
    unsigned flushed_ = 0;  // this frame's tables below it are in the heap (flush)
    unsigned increment_ = 0;
    unsigned frames_in_flight_ = 0;
};

class RendererD3D12 final {
public:
    // Creates the Win32 window, device, queue, swap chain, scene target targets at
    // at the frame's size, the shared root signature, the
    // present-blit pipeline, and all rings.
    bool initialize(int window_width, int window_height, const FrameMap& frame);
    [[nodiscard]] std::string startup_failure() const { return init_error_; }
    std::string init_error_;  // why initialize failed
    // The window stays; everything else is made again. False: no device yet.
    // What outlives this renderer when a lost card is left behind (RenderCore::restart_renderer).
    struct Kept {
        HWND window = nullptr;
        LUID card{};
        Microsoft::WRL::ComPtr<ID3D12DebugDevice> debug_device;  // with --gpu-validation
    };
    // With --gpu-validation: the lost device's objects still alive, to stderr ([D3D12-LIVE-OBJECT]).
    static void list_live_objects(Kept& kept);
    void set_window_owner(WindowOwner& owner) noexcept { window_owner_ = &owner; }
    [[nodiscard]] Kept take_apart_lost_device();
    void keep(const Kept& kept, bool same_card) noexcept {
        window_ = kept.window;
        card_ = kept.card;
        same_card_only_ = same_card;
    }
    void shutdown();                // full GPU drain, then release
    // The pictures handed to an extension, taken from the GPU and written (render thread; RenderCore::finish_pictures,
    // at a host's exit that skips shutdown).
    void finish_pictures();
    // A persistently mapped upload buffer; empty when it cannot be created.
    [[nodiscard]] UploadBuffer create_upload_buffer(std::size_t bytes, const char* name);
    // The draws' textures: every one in one array at its slot, on every Direct3D 12 device.
    [[nodiscard]] static constexpr bool bindless() noexcept { return true; }
    // A texture's place in the draws' texture array: its view's index; the null view's place for an empty handle.
    [[nodiscard]] std::uint32_t texture_slot(const TextureHandle& handle) const noexcept;
    // A sampler's place in the sampler heap, made the first time it is asked for (until the heap starts again:
    // sampler_generation changes).
    [[nodiscard]] std::uint32_t sampler_slot(const SamplerKey& key);
    // A chunk of the texture lists (core::TextureLists, FRAME-MODEL 2.10): `pairs` pairs of mapped memory the programs
    // read at `address`, kept until the renderer is taken down. False when it cannot be made.
    bool make_texture_list_chunk(std::uint32_t pairs, std::uint32_t*& mapped, gpu::Address& address);
    // The texture cache records its uploads into this frame's command list.
    void attach_texture_uploads(TextureStore& cache);
    // The adapter's local video memory in use by this process and the OS's budget for it (DXGI QueryVideoMemoryInfo), read at
    // a frame boundary. False: not known.
    [[nodiscard]] bool video_memory(std::uint64_t& usage, std::uint64_t& budget) const noexcept;
    // The upload rings' sizes and the most one frame took (--diagnostics memory).
    void trace_rings() const;
    // What the render core holds that the breakdown line (log_video_memory) adds to the renderer's own figures; bytes unless noted.
    struct VideoMemoryOutside {
        std::uint64_t texture_heap_bytes = 0u, texture_used_bytes = 0u, texture_heaps = 0u, texture_committed = 0u;
        std::uint64_t staging_bytes = 0u;                       // TextureStore's staging chunks
        std::uint64_t mesh_page_bytes = 0u, mesh_live_bytes = 0u, slot_bytes = 0u;
        std::uint64_t mesh_local_bytes = 0u;                    // of mesh_page_bytes, in video memory
        std::uint32_t mesh_pages = 0u, mesh_empty_pages = 0u, slots = 0u;
        std::uint64_t picture_bytes = 0u;                       // DisplayPictures' textures
        std::uint32_t picture_count = 0u;
        std::uint64_t pipelines = 0u;                           // pipelines made
    };
    // The 600-frame `[vram] breakdown` line: the process's local video memory as the OS reads it, then the renderer's own
    // accounting of each kind (resource allocation sizes and heap sizes, not estimates) and what is left. Render thread.
    // `usage` is the OS figure.
    void log_video_memory(const VideoMemoryOutside& outside);
    // The size of `resource`'s allocation (GetResourceAllocationInfo); zero for none.
    [[nodiscard]] std::uint64_t allocation_bytes(ID3D12Resource* resource) const;
    void pump_messages();           // no-op: window_owner_ pumps the window's messages
    [[nodiscard]] bool quit_requested() const noexcept;
    // The last present said the whole window is covered (DXGI_STATUS_OCCLUDED); probe_occlusion asks again without drawing
    // (a test present) and clears it when the window shows. Render thread for the probe, any thread for the flag.
    [[nodiscard]] bool occluded() const noexcept { return occluded_.load(std::memory_order_relaxed); }
    void probe_occlusion();

    // Advances the frame ring: waits on the fence of frame N-kFramesInFlight
    // only, resets that slot's command allocator, opens the command list,
    // and rewinds the slot's ring segments. Swap-chain latency is waited in
    // present(), after scene target work is recorded but before the backbuffer is
    // selected, so gameplay work is not paced by DWM too early.
    // Test only (GALAXY_TEST_DEVICE_LOST): the device removed, as a driver reset leaves it.
    void lose_device();
    void begin_frame();
    // Called after the queue signal, before pacing and Present; the context is not retained.
    using SubmissionCallback = void (*)(void* context, std::uint64_t fence_value);
    // Closes, submits and signals the frame's fence. Presenting (optional) comes after
    // the signal so display pacing cannot delay command-allocator and upload-ring reuse.
    std::uint64_t end_frame(
        bool present_swap_chain = true,
        SubmissionCallback on_submitted = nullptr,
        void* submission_context = nullptr,
        bool generated = false);
    [[nodiscard]] std::uint64_t completed_fence_value() const;
    [[nodiscard]] std::uint64_t submitted_fence_value() const noexcept { return next_fence_value_; }

    // svc.display (render_core.h says what each does; renderer_d3d12_display.cpp).
    [[nodiscard]] bool begin_display(const display::Target& target, const NebulaOutputPicture& picture);
    void show_display();
    [[nodiscard]] bool end_display();
    [[nodiscard]] bool drop_display(std::uint32_t output);
    [[nodiscard]] double display_gpu_ms(std::uint32_t output) const noexcept;
    // GPU time by pass (render_api.h GpuPassTime): any thread. Off: no query is recorded or read.
    void set_gpu_timing(bool on) noexcept { gpu_timing_wanted_.store(on, std::memory_order_relaxed); }
    [[nodiscard]] bool gpu_timing_on() const noexcept { return gpu_timing_wanted_.load(std::memory_order_relaxed); }
    [[nodiscard]] std::size_t gpu_pass_times(GpuPassTime* out, std::size_t capacity) const noexcept;
    // The latest scene's jitter: its index in the sequence and the sequence's length (0 phases: no temporal scene yet).
    void scene_jitter_info(unsigned& index, unsigned& phases) const noexcept {
        index = scene_jitter_index_;
        phases = scene_jitter_phases_;
    }
    // Bounded wait for one queue signal (the synchronous rendering path only).
    void wait_for_fence_value(std::uint64_t fence_value);

    // Binds scene target RTV+DSV and applies the viewport from the draw.
    void bind_scene();

    // HUD split: from the end of the game's 3D scene to the display copy the
    // scene target is a second target at the window's integer scale, so the 2D layer
    // renders at display resolution over the resampled scene. The two target
    // sets share layout and resource states and are swapped as a whole, so
    // every scene target path (draws, clears, copies) works unchanged on either.
    // begin_output_scene returns false when the split is off or the scene target already
    // covers the window.
    [[nodiscard]] bool begin_output_scene(bool resolve_msaa_only = false);
    // A pass into texture target `key` (E-07): its target, `width` x `height` game units at the scene target's scale, takes
    // the scene target's place until end_target_pass, so the pass's draws and clears go to it. Each key keeps its target
    // between passes (made again only when its size or the scene target's scale changes); the pass is drawn once a
    // game frame. False when the target cannot be made or a pass is open.
    [[nodiscard]] bool begin_target_pass(std::uint64_t key, std::uint32_t width, std::uint32_t height);
    // Ends it: the scene target comes back and the target's picture is what draws sampling `key` at that size read (at full
    // precision, in any format, through `channels`: NebulaTargetChannels).
    void end_target_pass(std::uint8_t channels, TextureStore& textures);
    // The picture of target `key` when it is `width` x `height`: its texture and view.
    [[nodiscard]] bool target_picture(std::uint64_t key, TextureHandle& out) const;
    [[nodiscard]] bool target_pass_active() const noexcept { return target_pass_active_; }
    void end_output_scene();
    // HDR output's 2D layer, from the end of the 3D scene (begin_layer_2d) until the frame shown is taken, another scene
    // begins or the output scene target ends (end_layer_2d): the HUD and menus are drawn over the scene in the scene's
    // 10-bit format, as without HDR, so their blends end at white (the display's paper white). The float set keeps the
    // scene's light past white; at the end the pixels the layer drew go back into it (layer_merge_shader_source).
    void begin_layer_2d();
    void end_layer_2d();
    // The scene's anti-aliasing (post_process.h) in the render scene target at the end of the 3D scene,
    // before the 2D layer and begin_output_scene. A temporal upscaler antialiases the scene itself.
    void record_scene_aa();
    // The 3D scene in a wide target while `wanted` (the enhanced lighting), its camera at the end (scene_camera.h).
    bool begin_wide_scene(bool wanted, const SceneClearValues* initial_clear = nullptr);
    void end_wide_scene();
    // Ambient occlusion (ambient_occlusion.h) of the scene drawn so far, from the view `set_scene_ao_view` gave:
    // after the opaque phases, before the translucent ones.
    // Not while it holds its occlusion off after misses (core/ao_misses.h): the game draws its own shade then.
    [[nodiscard]] bool ambient_occlusion_ready() const noexcept { return ambient_occlusion_.ready() && !ao_misses_.holds(frame_index_); }
    void set_scene_ao_view(const SceneView& view) noexcept { scene_ao_view_ = view; }
    // The scene's models (ambient_occlusion_objects.h).
    void set_scene_ao_objects(std::vector<ao::ObjectOccluder>& objects) noexcept { scene_ao_objects_.swap(objects); }
    void record_scene_ao();
    // Ray tracing's hooks (core/rt_walk.h): the frame's commands (and, on Direct3D 12, its descriptor ring) for the tracer's passes,
    // and the scene's depth as a pass reads it, between rt_depth_begin and rt_depth_end, with its size in pixels. False without
    // a single-sampled scene. The passes leave their own pipeline bound: rt_commands_end puts the scene's back.
    struct RtCommands {
        void* commands = nullptr;
        void* descriptors = nullptr;
        void* queue = nullptr;  // the graphics queue (ID3D12CommandQueue*) the frame's commands go to: the async wait's
    };
    [[nodiscard]] RtCommands rt_commands_begin();
    void rt_commands_end();
    // The frame's commands so far sent to the queue now (the textures the copy queue wrote acquired first, as at the
    // frame's end), and the frame going on in a new list on the frame's allocator with the state the closed one had:
    // the tracer's water calls it at the graphics queue's wait for its async work, so what came before runs beside
    // that work. The new list (ID3D12GraphicsCommandList*), null when the frame cannot be cut here (a pipeline
    // statistics query is open across the frame, or the device is gone): the frame is then sent whole at its end.
    [[nodiscard]] void* rt_commands_submit();
    // The reactive mask as the tracer writes it, at the scene's end (RenderCore::rt_reactive): false without one this
    // scene (no temporal upscaler) or where it was made without unordered access. Until rt_reactive_end.
    [[nodiscard]] bool rt_reactive_begin(rt::TextureView& reactive);
    void rt_reactive_end();
    // The scene's target as a pass reads it, at the scene's end before the upscaler (RenderCore::rt_light_to_denoiser): false
    // without a temporal upscaler this scene or a single-sampled target. Until rt_scene_color_end. The pass that shows the
    // denoised light in the output target then runs right after the upscaler (record_temporal_upscale).
    [[nodiscard]] bool rt_scene_color_begin(rt::ScenePicture& scene);
    void rt_scene_color_end();
    void set_rt_light_back(rt::LightBack back) { rt_light_back_ = std::move(back); }
    [[nodiscard]] bool rt_depth_begin(rt::TextureView& depth, unsigned& width, unsigned& height);
    void rt_depth_end();
    // The visibility buffer (galaxy/render/rt/vis_buffer.h). vis_scene: this scene's motion pass binds the visibility
    // target beside the motion's (aux 5 and 6: core/pipelines.h), cleared to (0, kVisNoPrimitive) as it began; the walk
    // then draws its opaque draws in the visibility form. rt_water_vis_begin clears the clear layer's first interface and
    // its own 32-bit depth and has aux 7's draws write them (the walk's clear draws, RenderCore::rt_water_vis), until
    // rt_water_vis_end; false without the targets. rt_vis_begin hands the tracer both words as its passes read them (the
    // first interface's texture null where none was drawn this frame), until rt_vis_end; false without a visibility scene.
    [[nodiscard]] bool vis_scene() const noexcept { return vis_scene_; }
    // Whether a traced scene draws it here: its forms are made as soon as ray tracing is wanted (follow_vis_forms).
    [[nodiscard]] bool draws_vis() const noexcept { return true; }
    // HDR output keeps the scene in the wide format, in every look (prepared_scene_variants).
    [[nodiscard]] bool float_scene() const noexcept { return float_scene_; }
    // Whether the 3D scene's target alone is RGBA16F, the rest of the frame in ten bits: for a denoiser that takes light,
    // on a standard display (rt_tone.hlsli kRtToneOpen: light past the display's box is kept until it).
    [[nodiscard]] bool light_scene() const noexcept { return light_scene_; }
    [[nodiscard]] bool rt_water_vis_begin();
    void rt_water_vis_end();
    [[nodiscard]] bool rt_vis_begin(rt::TextureView& vis, rt::TextureView& water_vis);
    void rt_vis_end();
    // The colour of the target `key` drew (the tracer's sky picture) as a pass reads it, until rt_target_read_end. False
    // without that target.
    [[nodiscard]] bool rt_target_read_begin(std::uint64_t key, rt::TextureView& view);
    void rt_target_read_end(std::uint64_t key) noexcept;
    // The tracer's factor (core/rt_walk.h RtRes::Factor, a word a pixel, `factor` its ID3D12Resource in shader-read use, `width` by
    // `height` from the scene's corner) multiplied into the scene's colour: a draw over the scene target that blends the
    // colour by it. After rt_depth_end, before rt_commands_end; the scene's targets are bound again after it.
    void rt_apply(void* factor, unsigned width, unsigned height) { rt_blit(factor, width, height, RtBlit::Multiply); }
    // The traced light (RtRes::Added, a word a pixel too) added to the scene's colour, after rt_apply.
    void rt_add(void* added, unsigned width, unsigned height) { rt_blit(added, width, height, RtBlit::Add); }
    // The clear layer's colour (RtRes::Clear) over the scene's by its alpha, in the walk (RenderCore::rt_clear_over); whether
    // the scene's target takes such a picture (rt_over_ready: a single-sampled one, as rt_apply's).
    void rt_over(void* picture, unsigned width, unsigned height) { rt_blit(picture, width, height, RtBlit::Over); }
    [[nodiscard]] bool rt_over_ready() const noexcept;
    void rt_wait_idle() { wait_for_gpu(); }
    // The tracer's outside denoiser this frame (rt_denoiser.h: DLSS Ray Reconstruction), null for the built-in filters.
    [[nodiscard]] rt::Denoiser* rt_denoiser() noexcept { return temporal_ ? temporal_->denoiser() : nullptr; }
    // Whether a denoiser outside the tracer will take its light once the tracer draws, by the settings and the device: the warming
    // makes that denoiser's guides ahead (core/rt_warming.h).
    [[nodiscard]] bool rt_denoiser_ahead() const;
    [[nodiscard]] void* rt_texture_layout() const noexcept { return nullptr; }  // Vulkan's image array layout; none here
    // The tracer's async compute queue (rt_backend.h use_async_queue) and its family, null where the back end makes its
    // own (Direct3D 12) or the device has none; the next frame submission's wait for the async queue's timeline
    // (Backend::async_semaphore at its value: Vulkan alone orders a wait only inside the submission that names it).
    [[nodiscard]] void* rt_async_queue(std::uint32_t& family) const noexcept {
        family = 0u;
        return nullptr;
    }
    void rt_wait_async(void*, std::uint64_t) noexcept {}  // the back end's wait_async waits on the queue itself
    // The game's bloom (game_bloom.h): `kind` a NEBULA_PASS_BLOOM_*, `a` and `b` its values.
    [[nodiscard]] bool game_bloom_ready() const noexcept { return game_bloom_.ready(); }
    void game_bloom(std::uint32_t kind, const bloom::Values& v);
    // draw.post (mod_post.h, mod_post_d3d12.cpp): `program` full screen over `picture` (the frame so far, from
    // take_frame_picture) into the scene target; `depth_known` the walker could give the depth terms.
    void record_mod_post(const ModPostProgram& program, ModPostConstants constants, const gpu::TextureRef& picture,
                         bool depth_known, const TextureHandle* images, const TextureStore& store);
    // draw.native (luma_draw_native.h): `call` with the device, the open list and the scene target (with its depth at
    // a scene point); the scene's state is set again after it.
    void record_native_call(const NebulaCall& call, LumaDrawNativeFrame& frame, bool scene_point);
    [[nodiscard]] bool output_scene_active() const noexcept { return output_scene_active_; }
    // This frame is composed for a screenshot: its size is not the screen's.
    [[nodiscard]] bool screenshot_frame() const noexcept { return !shot_output_.empty(); }
    // The picture this frame makes is one a screenshot waits for, whatever its size.
    [[nodiscard]] bool screenshot_due() const noexcept { return shot_due_; }
    // Whether the targets for `scale` fit the adapter's video-memory budget
    // next to everything already resident.
    // Whether the device's memory takes the picture's sizes (resolution_fit.h picture_fits): the scene, the internal
    // resolution an upscaler makes and the output together.
    [[nodiscard]] bool scene_fits_memory(const FrameMap& scene, const FrameMap& target, unsigned samples) const;

    // A temporal upscaler (FSR 3 or DLSS) is selected and available.
    [[nodiscard]] bool temporal_mode() const;
    // Every upscaler here reads the reactive mask, so the scene's draws keep their own aux targets.
    [[nodiscard]] bool motion_pass_only() const noexcept { return false; }
    // RendererVk's: the motion and the reactive mask bound in one pass.
    [[nodiscard]] bool temporal_targets_shared() const noexcept { return false; }
    // The effects layer's targets (begin_layer_window).
    [[nodiscard]] bool has_layer_targets() const noexcept { return true; }
    // At the start of the game's 3D scene: whether the temporal path runs for
    // it and, if so, the scene's sub-pixel jitter in render pixels (applied to
    // perspective projections).
    [[nodiscard]] bool scene_temporal_begin(float& jitter_x, float& jitter_y);
    [[nodiscard]] unsigned temporal_output_width() const noexcept { return temporal_output_w_; }
    [[nodiscard]] unsigned temporal_output_height() const noexcept { return temporal_output_h_; }
    // Why DLSS Ray Reconstruction does not take the traced light though the settings ask for it (the log's
    // "[rt] denoiser:" line names it); nullptr when they do not ask, or when it runs.
    [[nodiscard]] const char* rt_denoiser_refusal() const;
    // After scene_temporal_begin, in a temporal scene: clears the motion target for the scene. False
    // otherwise or when it could not be created (no motion writers).
    [[nodiscard]] bool begin_motion_scene();
    // RendererVk's: a clear here opens no render pass to keep.
    [[nodiscard]] bool begin_cleared_motion_scene(std::uint32_t clear_rgba) noexcept {
        (void)clear_rgba;
        return false;
    }
    // The depth needs (frame_plan.h plan_depth_needs): an immediate-mode GPU writes no tile out as a pass ends, so
    // nothing is dropped here.
    void set_scene_depth_needed(bool, bool) noexcept {}
    // A recorded pass's command lists continue the bound targets (parallel_record_end): nothing is held for them.
    void set_scene_records_parallel(bool) noexcept {}
    void set_scene_color_fresh(bool) noexcept {}  // no pass end to leave the multisampled colour unstored at
    // The game's effects begin (the scene's ShadowSurface draw type, after its translucent lists) in a scene whose
    // blended draws write the reactive mask: the effects layer opens (cleared: nothing added, everything let through)
    // and its draws record what they blend over the scene target until the water's composite (kRenderStateLayerTarget).
    void begin_layer_window();
    [[nodiscard]] bool layer_window() const noexcept { return layer_window_; }
    // GALAXY_MOTION_DEBUG: at the scene's end, replaces the scene target color with
    // the motion field (grey = still; red/green = +x/+y towards the previous
    // position, 8 pixels to full scale).
    // The temporal history does not match the picture (scene cut).
    void reset_temporal_history() noexcept { temporal_history_valid_ = false; }

    // When the swap chain last took a present (QPC; 0 none).
    [[nodiscard]] std::int64_t last_present_qpc() const noexcept { return swap_present_qpc_; }
    // The next present is not held a picture from the last one: that one was the last picture shown again
    // (frame_schedule.h SteadyHold), and a rate held from it would delay the game's pictures for as long as they keep it.
    void forget_present_pace() noexcept { present_pacer_.reset(); }
    [[nodiscard]] std::uint64_t frame_index() const noexcept { return frame_index_; }

// The next present is a game frame shown without frames between while interpolating (a movie, no scene):
    // a whole game frame (present_sync_interval).
    // The next present is a game frame shown without generated frames while interpolating (a movie, no scene): it holds for
    // a whole game frame (present_sync_interval).
    void set_present_game_frame(bool game_frame) noexcept { present_game_frame_ = game_frame; }
// Interpolation mode: a present rate above 60 (with a temporal upscaler, while suspend_temporal_interpolation
    // has not stopped it). Lists walk at the times the display wants.
    // Interpolation mode: a present rate above 60 (with a temporal upscaler,
    // while suspend_temporal_interpolation has not stopped it). Rings then keep
    // one segment per game frame (advanced at the first frame after a display
    // copy) and the log spans every render chunk of the game frame up to its
    // display copy.
    [[nodiscard]] bool interpolation_mode() const;
// Every presented frame is upscaled while interpolating with a temporal upscaler.
    [[nodiscard]] bool temporal_interpolation() const { return interpolation_mode() && temporal_mode(); }
    // Swap-chain presents per second over the last second (any source).
    [[nodiscard]] double measured_present_hz() const noexcept {
        return measured_present_hz_.load(std::memory_order_relaxed);
    }
    // Smoothed GPU time of one generated frame (0 until measured), for the budget.
    [[nodiscard]] double generated_gpu_ema_ms() const noexcept { return frame_gpu_.generated_ema_ms(); }
    [[nodiscard]] double interpolation_gpu_cost_ms() const noexcept {
        return temporal_interpolation() ? frame_gpu_.generated_ema_ms() : frame_gpu_.scene_ema_ms();
    }
    // The GPU cannot afford a generated frame per presented frame: the game frames take
    // the temporal upscaler (60 presents) until the display or upscaler
    // settings change.
    void suspend_temporal_interpolation(double ms_per_frame);
    void reset_generated_gpu_ema() noexcept { frame_gpu_.reset_generated_ema(); }
    void take_generated_gpu_ms(double& total_ms, std::uint64_t& samples) noexcept {
        frame_gpu_.take_generated(total_ms, samples);
    }
// The scene camera's clip planes and vertical field of view (radians).
    // Generated frame draws drawn with blended vertices since the last call.
    // The scene camera's clip planes and vertical field of view (radians).
    void set_scene_camera(float near_plane, float far_plane, float fov_y) noexcept;
    // Render thread, at each scene's start: its camera (world to eye), or null when unknown.
    void set_scene_view(const std::array<float, 12>* view) noexcept {
        scene_view_known_ = view != nullptr;
        if (view != nullptr) {
            scene_view_ = *view;
        }
    }
    // The open set's colour (every channel, the rgba as given) and/or its depth to far with the stencil to 0.
    void clear_scene(std::uint32_t clear_rgba, bool color, bool depth);
    // The scene's stencil alone to 0 (NEBULA_CLEAR_STENCIL).
    void clear_scene_stencil();

// What the walker draws through. Aux targets beside the scene target: 0 none, 1 motion, 2 reactive, 3 reactive and layer.
    [[nodiscard]] gpu::Encoder& encoder() noexcept { return encoder_; }
    void set_draw_aux(unsigned aux);
    void note_scene_draw(std::uint32_t state) noexcept {
        scene_drawn_ = true;
        if (live_->msaa.samples > 1u) {
            constexpr std::uint32_t depth_write = (1u << 10u) | (1u << 14u);
            live_->msaa.depth_dirty |= (state & depth_write) == depth_write;
            live_->msaa.color_dirty |= (state & ((1u << 17u) | (1u << 18u) | (1u << 19u))) != 0u;
        }
    }
    // A buffer of `bytes` zeros, for streams a mesh lacks.
    [[nodiscard]] gpu::Address zero_stream(std::uint32_t bytes);
    // The frame so far is the frame's picture now: `fresh` (or a new target) takes its place.
    [[nodiscard]] gpu::TextureRef take_frame_picture(gpu::TextureRef fresh);
    // What presents with `dest` when frame generation wants the scene without its 2D layer.
    void copy_fg_hudless_display(const DisplayTexture& dest);
    // A target whose id is freed: every picture it has goes.
    void free_target(std::uint32_t id, TextureStore& textures);
    // Moves when every sampler table is written again.
    [[nodiscard]] std::uint32_t sampler_generation() const noexcept { return sampler_generation_; }

    // The frame so far becomes picture `key`; the frame goes on in `fresh`, which starts empty. `released` is the
    // picture `key` had.
    [[nodiscard]] bool can_take_scene() const noexcept;
    // The scene target's colour image may trade places with another of its size, for a pass that then writes all of it
    // that is read (the frame, or dynamic resolution's rectangle): can_take_scene less the game's whole-frame need.
    [[nodiscard]] bool can_trade_scene() const noexcept;
    bool take_scene(std::uint64_t key, gpu::TextureRef fresh, TextureStore& textures, gpu::TextureRef& released);
    // The frame, and its depth, as pictures for the next target pass (a key of 0: not wanted); end_target_pass gives
    // them back, or close_frame_for_pass when the pass could not begin.
    void open_frame_for_pass(std::uint64_t color_key, std::uint8_t channels, std::uint64_t depth_key, TextureStore& textures);
    void close_frame_for_pass(TextureStore& textures);
    // `source`: a picture of the bound target's size and format read in its place (draw_shown_frame_pass).
    // The frame's depth so far as `key`'s picture at the extent's size, full precision in the host's encoding
    // (NEBULA_PASS_COPY_DEPTH).
    [[nodiscard]] bool draw_depth_pass(std::uint64_t key, TextureStore& textures) {
        return publish_scene_depth_copy(key, textures);
    }
    // svc.xr: picture `key` into the headset's eye `eye`, drawn from located frame `serial` (galaxy/render/xr_bridge.h).
    void xr_eye(std::uint64_t key, std::uint32_t eye, std::uint32_t serial);
    [[nodiscard]] bool draw_frame_pass(
        const FramePassRequest& params,
        TextureStore& textures,
        ID3D12Resource* source = nullptr);
    // A frame copy made before the list writes the frame: the frame is still the picture shown last (`shown`), as a
    // console's frame buffer still holds it, never what the display copy left in the frame's target. The copy is drawn
    // from the picture itself in the place of the frame's target (or the output scene target's when that is the
    // picture's size): one draw. A picture that fits neither (a size or format changed since it was shown) leaves the
    // frame as it is (draw_frame_pass).
    [[nodiscard]] bool draw_shown_frame_pass(const FramePassRequest& params, const DisplayTexture& shown, TextureStore& textures);

    // Stretch-blit `source` to the backbuffer. A null/invalid source is a
    // runtime bug: callers must keep the last valid swap-chain image instead
    // of submitting a black frame. `black` presents black with the overlays
    // (black output); `source` then only sets the layout.
    // `capture_backbuffer` records the final post-blit swap-chain image.
    // Returns whether an optional backbuffer capture was recorded. Busy
    // diagnostic buffers never suppress the required blit/presentation.
    bool present(const DisplayTexture* source, bool capture_backbuffer = false, bool black = false);

    // Writes every test capture whose frame the GPU has finished.
    void debug_log_backbuffer_readback();
    bool debug_copy_selected_display_to_readback(const DisplayTexture& source);
    // The backend binds the exact output paths to the frame before recording
    // its optional readbacks. Paths are retained with the pending readback so
    // a later nonblocking completion cannot write to a subsequent frame's
    // diagnostic file.
    void set_debug_capture_paths(std::string backbuffer_ppm_path);

    [[nodiscard]] ID3D12Device* device() const { return device_.Get(); }
    [[nodiscard]] const FrameMap& frame_map() const noexcept { return live_->map; }
    // The bound scene target's allocated size: the render size while dynamic resolution draws the scene in a part of it
    // (frame_map, the step's rectangle), else frame_map itself. Pictures for the game and target passes take this size.
    [[nodiscard]] const FrameMap& frame_extent() const noexcept { return live_->extent; }
    // The 3D scene's pass opens (its clear, or walk_scene_begin): dynamic resolution decides this picture's rectangle
    // (once a frame) and the main scene target is drawn in it from here to the end of the frame.
    void begin_scene_rectangle();
    // The rectangle the last scene was drawn in (the render size while dynamic resolution is off).
    [[nodiscard]] const FrameMap& scene_rectangle() const noexcept { return scene_rectangle_; }
    // The scene target's samples per pixel as a power of two (MSAA; 0 for one sample).
    [[nodiscard]] std::uint8_t scene_samples_log2() const noexcept {
        return static_cast<std::uint8_t>(std::countr_zero(live_->msaa.samples));
    }
    // The live scene target's variant, which its draws' pipelines share (render_state_key.h RenderStateKey::samples_log2): its
    // samples, and kSceneVariantHdr while the HDR scene scene target stands in.
    [[nodiscard]] std::uint8_t scene_variant() const noexcept {
        return static_cast<std::uint8_t>(scene_samples_log2() | (live_->hdr ? kSceneVariantHdr : 0u) |
                                         (target_pass_active_ ? kSceneVariantTarget : 0u));
    }
    [[nodiscard]] ID3D12RootSignature* pipeline_root() const { return root_signature_.Get(); }
    [[nodiscard]] void* pipeline_backend() const noexcept { return const_cast<RendererD3D12*>(this); }
    [[nodiscard]] ID3D12RootSignature* root_signature() const {
        return root_signature_.Get();
    }
    [[nodiscard]] double display_refresh_hz() const noexcept { return display_refresh_hz_; }
    // The display's vblanks (host_window::vblank_grid): the latest and the interval, on galaxy::qpc_now()'s clock.
    [[nodiscard]] bool vblank_grid(std::int64_t& vblank, std::int64_t& period) const noexcept;
    // What the swap chain keeps of the pictures presented (present_slots.h dxgi_swap_queue): every one with VSync; VSync
    // off tears where the chain allows it, else keeps the newest.
    [[nodiscard]] SwapQueue swap_queue() const noexcept {
        return dxgi_swap_queue(get_render_config().vsync_interval != 0u, tearing_allowed_);
    }
    // The refresh the next present is drawn for (RenderCore's interpolation slot); 0 when it has none. This API asks no
    // time: the display model (display_time) tells when a present shows, and the frame latency object holds a present
    // that is early until the one before it is shown.
    void set_present_moment(std::int64_t qpc) noexcept { present_moment_ = qpc; }
    // The display holds the next picture with a moment to the time its present asks: never here (no time is asked), so
    // RenderCore's wait to the slot ends on it precisely (precise_wait.h until).
    [[nodiscard]] bool present_held_to_moment() const noexcept { return false; }
    [[nodiscard]] bool take_present_skip() noexcept { return false; }
    // The display model (frame_schedule.h DisplayModel), fed by every present's frame statistics (dxgi_pacing.h).
    [[nodiscard]] bool display_time(std::int64_t present, std::int64_t& shown) const noexcept {
        return display_model_.display_time(present, shown);
    }
    [[nodiscard]] bool take_shown(ShownPicture& picture) noexcept { return display_model_.take_shown(picture); }
    // No presents that ask their time: the frame schedule reads its own ready-time figure (G10.6).
    [[nodiscard]] bool ready_tight(double& share) const noexcept {
        share = 0.0;
        return false;
    }
    [[nodiscard]] bool take_late_presents(unsigned& late) noexcept {
        late = 0u;
        return false;
    }
    // The presents ask no time: the frame latency object's queue paces them (frame_schedule.h present_queue).
    [[nodiscard]] unsigned present_queue() const noexcept;
    [[nodiscard]] bool queue_time(std::int64_t present, std::int64_t& shown) const noexcept {
        return display_model_.queue_time(present, shown);
    }
    [[nodiscard]] UploadRing& vertex_ring() { return vertex_ring_; }
    [[nodiscard]] UploadRing& index_ring() { return index_ring_; }
    [[nodiscard]] UploadRing& constant_ring() { return constant_ring_; }
    [[nodiscard]] UploadRing& matrix_ring() { return matrix_ring_; }
    // The compose pass (compose_rows.hlsl) can write the matrix ring's rows, and its dispatch into this walk's rows.
    [[nodiscard]] bool compose_ready() const noexcept { return compose_.ready() && matrix_ring_.writable(); }
    void compose_rows(const compose::Constants& constants);
    [[nodiscard]] unsigned frame_slot() const { return frame_slot_; }
    // The draw heaps, every texture and sampler, and the texture lists in `lists`.
    void bind_draw_textures(gpu::Address lists);
    // What bind_draw_textures would bind, as plain values (the recorder keeps them for a chunk's list).
    [[nodiscard]] gpu::TextureArrays draw_texture_arrays(gpu::Address lists);

    // Parallel recording of a draw pass (draw_walker.cpp): the pass was recorded as ops in chunks; each chunk is replayed into a
    // command list of its own, on any thread, and the lists run in order after the commands recorded so far. begin closes the
    // frame's list at this point (false: not possible now, nothing changed) and says each chunk's draw targets; chunk replays
    // chunk `i`; end carries the frame on in a new list after the chunks'. replay_draws replays one chunk on the frame's list.
    [[nodiscard]] bool parallel_record_begin(const std::uint8_t* chunk_aux, unsigned chunk_count);
    void parallel_record_chunk(unsigned chunk, const gpu::DrawOp* ops, std::size_t count);
    void parallel_record_end();
    void replay_draws(std::uint8_t aux, const gpu::DrawOp* ops, std::size_t count);

private:
    void invalidate_draw_bindings();
    // VSYNC ON presents each frame for round(refresh / rate) refreshes when
    // the refresh is a multiple of the present rate (60 at 120 Hz, 30 at
    // 60 Hz), so every frame stays on screen equally long; other rates keep
    // one refresh.
    [[nodiscard]] UINT present_sync_interval(unsigned configured, float max_fps);
    // The display's rate for pacing; `read_mode`: the mode's rate read again (the display changed).
    void refresh_display_rate(bool read_mode, bool ask);
    void wait_for_gpu();            // shutdown, resize, finish_pictures and the end of a VR session only
    // Applies a pending window resize (the extent mailbox in renderer_d3d12.cpp).
    // Called only from begin_frame(), between command-list recordings.
    void apply_pending_resize();
    // Resizes the swap-chain buffers; `force` also when the size is unchanged
    // (required after a fullscreen transition with the flip model).
    void resize_swap_chain(UINT width, UINT height, bool force);
    // Brings the window and swap chain to the configured display (monitor,
    // windowed or borderless, mode, window size) at a frame
    // boundary.
    void reconcile_display_state();
    bool create_scene_targets(const FrameMap& map);
    // The MSAA sample count the settings ask for and the device has for the scene target's formats: 1 without MSAA, and
    // with a temporal upscaler, which reads the scene target's single-sample targets directly.
    [[nodiscard]] unsigned wanted_msaa_samples() const;
    // The most samples per pixel the device has for both scene target formats (1: none), asked once.
    [[nodiscard]] unsigned msaa_max_samples() const;
    // Before the scene target's single-sample color (and `depth`) are read: the multisampled targets drawn since the last
    // resolve, resolved into them.
    void resolve_scene(bool depth, bool color = true);
    // The resolve itself into `list` (a separately submitted list resolves what was submitted before it). The depth
    // resolve leaves `list` with the blit root signature and the single-sample depth bound.
    void record_scene_resolve(ID3D12GraphicsCommandList* list, bool color, bool depth);
    // resolve_scene for a reader recording into `list`: another list resolves (what the frame's list submitted before
    // it) without clearing the frame's pending resolve, which can hold draws not submitted yet.
    void resolve_scene_on(ID3D12GraphicsCommandList* list, bool color, bool depth);
    [[nodiscard]] FrameMap output_frame_for_window() const;
    [[nodiscard]] bool ensure_motion_target();
    // The upscaler's picture of the live scene into `picture`, `output` large.
    [[nodiscard]] bool record_temporal_upscale(ID3D12Resource* picture, const FrameMap& output);
    // The upscaler's own picture (upscaled_), where the internal resolution is not the output's.
    [[nodiscard]] bool ensure_upscaled(const FrameMap& map);
    // `source` (`size` large, a colour target) through the box filter into the output scene target (alt_scene_), by way of the
    // spatial upscaler's internal resolution where one is chosen.
    [[nodiscard]] bool record_scene_finish(ID3D12Resource* source, const FrameMap& size);
    [[nodiscard]] bool ensure_output_scene(const FrameMap& map);
    // A screenshot's frame (screenshot.h): composed as for a window of the internal size, its output in a set of its own
    // (the usual output target is left as it is), which goes when the frame has been shown.
    void begin_screenshot_frame();
    void use_shot_set(bool use);
    void swap_scene_sets();
    // The open pass's attachments: the slot's set, or the scene's again.
    struct TargetSlot;
    void name_target_attachments(TargetSlot& slot);
    void name_scene_attachments();
    // Live internal-resolution change, applied between frames by begin_frame
    // when the frame's size differs from the live targets.
    void apply_window_size();
    // Creates, replaces or releases the temporal upscaler for the live render
    // and output scales, from begin_frame before its command list records.
    void prepare_temporal_upscaler();
    void report_upscaler();  // upscaler_status.h, once a frame
    // A creation still running (temporal_pending_) is handed to the release worker to finish and be dropped.
    void drop_pending_upscaler();
    // The upscaler replaced (temporal_kind_ its kind): to the retire ring with the frame slot last recorded.
    void retire_upscaler();
    // The internal resolution, taken by apply_window_size with the scene's size, once the device has both: what an upscaler
    // makes (the scene is the render scale's part of it).
    FrameMap upscale_output_{};
    // The output the pictures are made for: the window's content, as apply_window_size last saw it (an edge drag settles first).
    FrameMap content_output_{};
    bool shot_due_ = false;
    FrameMap shot_output_{};   // this frame's screenshot size; empty: none
    bool shot_set_in_ = false;  // shot_scene_ stands in alt_scene_'s place
    Microsoft::WRL::ComPtr<ID3D12Resource> upscaled_;  // a colour target and unordered access, ColorWrite between uses
    std::uint64_t upscaled_used_step_ = 0u;            // idle_clock() when it was last asked for
    // Hands changed presentation settings (overlay or config) to the
    // post-processor at the frame boundary.
    void sync_post_process_settings();
    // A scale refused for the memory budget is tried again at this tick.
    std::uint64_t window_size_refused_ms_ = 0;
    // (Re)creates the scene target color/depth conversion SRVs in their fixed slots.
    void refresh_scene_conversion_source_views();
    // The scene target's conversion views (colour and depth) into `table`.
    void write_scene_conversion_views(const DescriptorRing::Persistent& table);
// The colour target becomes a picture and `fresh`, or a new target, takes its place.
    [[nodiscard]] gpu::TextureRef swap_scene_color(gpu::TextureRef fresh);
    // The conversion views after a swap, several in a frame: a table of its own, as the GPU reads views when it
    // runs, used again once the frames that could read it are done.
    std::uint64_t frame_pass_color_key_ = 0u;
    std::uint64_t frame_pass_depth_key_ = 0u;
    struct ConvSceneTable {
        DescriptorRing::Persistent table;
        std::uint64_t free_from = 0u;
    };
    std::vector<ConvSceneTable> conv_scene_tables_;
    void release_conv_table(std::size_t& entry);
    // Presents so far.
    std::uint64_t presented_frames_ = 0;
    bool create_root_signature();
    bool create_sampler_heap();
    void reset_sampler_frame(); // only after this slot's fence completes
    // A new sampler heap beside the one frames in flight read; the old one goes to the retire ring at `slot`.
    void replace_sampler_heap(core::RetireRing& ring, unsigned slot, const RenderConfig& cfg);
    [[nodiscard]] Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> make_sampler_heap(const RenderConfig& cfg);
    bool create_conversion_pipeline();  // the capture pipelines
    // Every variant of the renderer's own passes' pipelines the device can draw (the clear's per scene variant, the 2D
    // layer's per sample count, the depth resolve and copy) while the renderer starts (P-052): a frame never makes one.
    void prepare_utility_pipelines();
    void make_depth_resolve_pipeline();
    void make_depth_copy_pipeline();
    // The driver cache's loaded and made count at the end of the start, then as last logged: begin_frame names the
    // pipelines made after it (a settings change; none in play).
    std::uint64_t utility_pipelines_seen_ = 0u;

    // Records the conversion blit: fullscreen triangle into `dest` (RTV),
    // sampling the scene target color (or depth) SRV.  (src_x, src_y) is the source
    // origin and (step_x, step_y) the source texels advanced per dest pixel,
    // all in scaled scene target texels.  Caller handles dest resource transitions;
    // scene target transitions happen inside.  Restores root signature/scene target
    // binding before returning.
    void record_conversion_blit(
        ID3D12Resource* dest,
        unsigned dest_w,
        unsigned dest_h,
        D3D12_CPU_DESCRIPTOR_HANDLE dest_rtv,
        std::uint8_t copy_format,
        float src_x,
        float src_y,
        float step_x,
        float step_y,
        ID3D12Resource* source = nullptr);  // read in the scene target's place (one sample, readable by pixel shaders)
    [[nodiscard]] D3D12_CPU_DESCRIPTOR_HANDLE allocate_conversion_rtv(
        ID3D12Resource* resource);

    WindowOwner* window_owner_ = nullptr;
    HWND window_ = nullptr;
    bool keep_window_ = false;
    bool device_gone_ = false;
    bool same_card_only_ = false;
    LUID card_{};
    Microsoft::WRL::ComPtr<ID3D12DebugDevice> debug_device_;  // with --gpu-validation (the debug layer has one)
    Microsoft::WRL::ComPtr<ID3D12Device> device_;
    // The device's enhanced-barrier interface when it has them (BarrierPath::device points at it).
    Microsoft::WRL::ComPtr<ID3D12Device10> barrier_device_;
    // The selected adapter's video memory (dxgi_memory.h: at most every 100 ms, at once when the OS moved the budget).
    mutable DxgiMemory memory_;
    std::atomic<bool> occluded_{false};
    // The swap chain's frame latency waitable object (create_swap_chain): a present waits on it, bounded, so a frame is queued
    // when the display can take it. Owned (closed with the chain); null where the chain has none.
    HANDLE latency_wait_ = nullptr;
    // The refresh the next present is drawn for (set_present_moment), and the display model its statistics feed.
    std::int64_t present_moment_ = 0;
    DisplayModel display_model_{galaxy::qpc_frequency()};
    unsigned latency_timeouts_ = 0u;
    // The last frame's Present not made: out of play its creations in flight ran past kOutOfPlayPresentWait
    // (core/present_gate.h begin_present_within).
    bool present_skipped_ = false;
    static constexpr std::chrono::milliseconds kOutOfPlayPresentWait{33};
    void release_latency_wait() noexcept;
    Microsoft::WRL::ComPtr<ID3D12CommandQueue> queue_;
    Microsoft::WRL::ComPtr<IDXGISwapChain4> swap_chain_;
    Microsoft::WRL::ComPtr<IDXGIFactory4> dxgi_factory_;
    // FSR 3 frame generation: its pacing swap chain while it is chosen.
    FsrFrameGeneration fsr_generation_;
    bool fsr_swap_chain_ = false;
    // The swap chain was made with DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING (the system allows it): a present with VSync off
    // may then tear and does not wait for the display, as Vulkan's immediate mode.
    bool tearing_allowed_ = false;
    bool fg_hudless_ready_ = false;
    unsigned fsr_rect_[4]{};
    [[nodiscard]] bool fsr_generation_wanted() const;
    // FSR 3's frame generation context for this frame's sizes, made at the frame's start while no list records (P-050).
    void prepare_frame_generation();
    // The sizes (render, display) a context was last refused for: not tried again until they change or the swap chain is
    // made again.
    unsigned fsr_generation_refused_[4]{};
    DXGI_FORMAT fsr_generation_refused_format_ = DXGI_FORMAT_UNKNOWN;  // with the sizes: the swap chain's format and encoding refused
    bool fsr_generation_refused_hdr_ = false;
    bool create_swap_chain(bool fsr);
    void recreate_swap_chain(bool fsr);
    Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> command_list_;
    std::array<Microsoft::WRL::ComPtr<ID3D12CommandAllocator>,
        kFramesInFlight> allocators_;
    // Parallel recording: a command list and allocator for each chunk of each recorded pass of a frame (by frame slot; the
    // allocators restart with the slot), the frame's list so far and the lists it was cut into, which run before command_list_.
    struct RecordList {
        Microsoft::WRL::ComPtr<ID3D12CommandAllocator> allocator;
        Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> list;
    };
    void set_render_targets(ID3D12GraphicsCommandList* list, unsigned aux) const;
    std::array<std::vector<RecordList>, kFramesInFlight> record_lists_;
    std::array<unsigned, kFramesInFlight> record_used_{};
    unsigned record_base_ = 0u;
    std::vector<std::uint8_t> record_aux_;
    std::vector<Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList>> segment_lists_;
    unsigned segments_used_ = 0u;
    std::vector<ID3D12CommandList*> frame_lists_;
    std::vector<ID3D12CommandList*> submit_lists_;
    Microsoft::WRL::ComPtr<ID3D12Fence> fence_;
    std::array<std::uint64_t, kFramesInFlight> fence_values_{};
    HANDLE fence_event_ = nullptr;
    // The display the window and swap chain were last brought to.
    Microsoft::WRL::ComPtr<ID3D12QueryHeap> timestamp_query_heap_;
    Microsoft::WRL::ComPtr<ID3D12Resource> timestamp_readback_;
    std::array<bool, kFramesInFlight> timestamp_pending_{};
    std::uint64_t timestamp_frequency_ = 0;
    // --diagnostics gpu-passes: GPU time by pass for present-stats' gpu-pass-ms. A mark starts a pass on the open command
    // list; the time to the next mark (or the list's end) is that pass's (gpu_pass_times.h).
    using GpuPass = ::galaxy::render::GpuPass;
    static constexpr unsigned kGpuPassSlots = 512;
    void gpu_pass(GpuPass pass);
    class GpuPassScope {
    public:
        GpuPassScope(RendererD3D12& renderer, GpuPass pass) : renderer_(renderer), outer_(renderer.current_pass_) {
            renderer_.gpu_pass(pass);
        }
        ~GpuPassScope() { renderer_.gpu_pass(outer_); }
        GpuPassScope(const GpuPassScope&) = delete;
        GpuPassScope& operator=(const GpuPassScope&) = delete;
    private:
        RendererD3D12& renderer_;
        GpuPass outer_;
    };
    Microsoft::WRL::ComPtr<ID3D12QueryHeap> pass_query_heap_;
    Microsoft::WRL::ComPtr<ID3D12Resource> pass_readback_;
    std::array<std::array<GpuPass, kGpuPassSlots>, kFramesInFlight> pass_marks_{};
    std::array<unsigned, kFramesInFlight> pass_mark_count_{};
    GpuPass current_pass_ = GpuPass::Scene;
    bool pass_list_open_ = false;
    // The settings page's timing: asked for by gpu_timing_wanted_, on for the frames begun while it is (or the diagnostics
    // record passes); the page's averages and the present statistics' window.
    std::atomic<bool> gpu_timing_wanted_{false};
    bool diagnostic_passes_ = false;
    GpuPassTimes pass_times_;
    void ensure_pass_queries();
    // --diagnostics gpu-passes also counts each command list's pipeline statistics (shader invocations, primitives) for
    // present-stats' gpu-stats.
    Microsoft::WRL::ComPtr<ID3D12QueryHeap> stats_query_heap_;
    Microsoft::WRL::ComPtr<ID3D12Resource> stats_readback_;
    std::array<bool, kFramesInFlight> stats_pending_{};
    D3D12_QUERY_DATA_PIPELINE_STATISTICS telemetry_stats_{};


    // scene target.
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> rtv_heap_;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> dsv_heap_;
    FrameMap scene_extent_{};  // the size the main scene targets are made at (the render size)
    // Dynamic resolution (dynamic_resolution.h): updated at begin_frame; its rectangle is the main scene's live_->map from
    // begin_scene_rectangle to the frame's end.
    DynamicResolution dynamic_resolution_;
    FrameMap scene_rectangle_{};
    std::uint64_t rectangle_frame_ = ~std::uint64_t{0};  // the frame whose rectangle was decided last
    // begin_frame: the frame starts with the main scene target whole.
    void apply_dynamic_resolution();
    // The smallest share of the render size (sixteenths) the running temporal upscaler takes; 8 without one.
    [[nodiscard]] unsigned dynamic_resolution_floor() const;
    // A scene picture for the game at the extent's size holding the whole frame (dynamic resolution's rectangle
    // resampled), for a frame pass over the frame: colour (as draw_frame_pass) and depth (point sampled).
    bool publish_scene_depth_copy(std::uint64_t key, TextureStore& textures);
    Microsoft::WRL::ComPtr<ID3D12PipelineState> depth_copy_pso_;
    // The inactive scene target target set (the output-resolution one between frames).
    // MSAA: an scene target's draws and clears go to these multisampled targets (the set's rtv and dsv name them); its color
    // and depth, which copies read, are their resolves (resolve_scene).
    struct SceneMsaa {
        Microsoft::WRL::ComPtr<ID3D12Resource> color;
        Microsoft::WRL::ComPtr<ID3D12Resource> depth;
        Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> rtv_heap;
        Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> dsv_heap;  // the multisampled depth, then the resolve's target
        std::optional<DescriptorRing::Persistent> depth_srv;  // the multisampled depth, read by the depth resolve
        unsigned samples = 1;
        bool color_dirty = false;
        bool depth_dirty = false;
    };
    // The set's multisampled targets for `samples` (none for one), with `rtv` and `dsv` pointed at them.
    bool create_scene_msaa(SceneMsaa& msaa, ID3D12Resource* color, ID3D12Resource* depth, unsigned samples,
                         D3D12_CPU_DESCRIPTOR_HANDLE& rtv, D3D12_CPU_DESCRIPTOR_HANDLE& dsv);
    void write_msaa_depth_view(SceneMsaa& msaa);
    // The clear's pipeline for a scene variant (scene_variant()'s bits).
    mutable unsigned msaa_max_samples_ = 0u;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> depth_resolve_pso_;
    struct SceneTargetSet {
        Microsoft::WRL::ComPtr<ID3D12Resource> color;
        Microsoft::WRL::ComPtr<ID3D12Resource> depth;
        SceneMsaa msaa;
        FrameMap map{};
        FrameMap extent{};  // its allocated size (map: the part drawn)
        bool hdr = false;   // colour kSceneHdrColorFormat (else kSceneColorFormat, or kTargetColorFormat for a target's)
        D3D12_CPU_DESCRIPTOR_HANDLE rtv{};
        D3D12_CPU_DESCRIPTOR_HANDLE dsv{};
        std::optional<DescriptorRing::Persistent> conv_table;
        // The conversion views' persistent indices (srv_ring_.gpu_at turns one into a handle of the current heap).
        std::uint32_t conv_color_index = DescriptorRing::kNoPersistent;
        std::uint32_t conv_depth_index = DescriptorRing::kNoPersistent;
        std::size_t conv_ring = ~std::size_t{0};  // the conv_scene_tables_ entry its views are in after a swap_scene_color
    };
    SceneTargetSet alt_scene_;
    SceneTargetSet shot_scene_;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> shot_rtv_heap_;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> shot_dsv_heap_;
    // The scene's own set: its targets, map and allocated size, views and conversion entry (conv_scene_tables_; an entry
    // a set holds is never free).
    SceneTargetSet scene_set_;
    // The set the open pass draws into: the scene's, or a target pass's slot's (begin_target_pass). A pass names its
    // attachments: no set trades places with another for it. The output, wide and 2-D layer sets trade with the
    // scene's whole (swap_scene_with).
    SceneTargetSet* live_ = &scene_set_;
    // A target made again at another size while frames are in flight (P-028): its resources wait in retire_ring_ with
    // the frame slot being recorded and its persistent views in retired_persistent_ until the frames that could still
    // read them are done, in place of a GPU drain. The open command list may name them too: they outlive it.
    // `own_depth_view`: the set's multisampled depth view is its own (a wide set shares the scene's).
    void retire_scene_set(SceneTargetSet& set, bool own_depth_view);
    // Kept with the frame slot being recorded and released on the worker once the slot's fence passes (none: nothing).
    void retire_resource(Microsoft::WRL::ComPtr<ID3D12Resource> resource);
    void retire_persistent(std::optional<DescriptorRing::Persistent>& table, unsigned count);
    // `count` persistent descriptors: a retired table no frame can read any more, else new ones.
    [[nodiscard]] DescriptorRing::Persistent fresh_persistent(unsigned count);
    struct RetiredPersistent {
        DescriptorRing::Persistent table;
        unsigned count = 0u;
        std::uint64_t free_from = 0u;  // the frame index from which no frame in flight reads it
    };
    std::vector<RetiredPersistent> retired_persistent_;
    // The open target pass's set (begin_target_pass) while the scene target holds it, and each key's set between passes
    // ( its colour shared with its picture), dropped at a load once unused (TargetSweep, idle_clock.h). A picture is sampled
    // through its own view slot (TextureStore::allocate_view) reading the pass's channels.
    struct TargetSlot {
        SceneTargetSet set;
        Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> rtv_heap;
        Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> dsv_heap;
        std::uint64_t used = 0;
        std::uint32_t width = 0, height = 0;  // frame units
    };
    // The pictures draws sample by key (target passes' and captures'), each through its own view slot
    // (TextureStore::allocate_view) reading its channels; a capture's `bytes` is its footprint at the key, over which a
    // later capture replaces it.
    struct Picture {
        std::uint32_t view = ~0u;
        gpu::TextureRef viewed;
        std::uint32_t width = 0, height = 0;  // frame units, the size draws sample it at
        std::uint8_t channels = 0;
    };
    std::unordered_map<std::uint64_t, Picture> pictures_;
    // `texture` becomes picture `key` (`width` x `height` game units, read through `channels`): true when draws
    // must look it up again (a new view).
    bool publish_picture(std::uint64_t key, std::uint32_t width, std::uint32_t height, gpu::TextureRef texture,
                         std::uint8_t channels, TextureStore& textures);
    bool publish_frame_pass(const FramePassRequest& params, gpu::TextureRef texture, TextureStore& textures);
    std::unordered_map<std::uint64_t, TargetSlot> target_slots_;
    TargetSweep target_sweep_;  // begin_frame's sweep: keyed slots at a load's wipe, spares after kIdleSteps (idle_clock.h)
    std::uint64_t spare_target_serial_ = 0u;  // spare slots' keys (kSpareTargetSlot, idle_clock.h)
    // A slot's targets go to the open frame's retired list (the frames in flight may still draw into or read them).
    void retire_target_slot(TargetSlot& slot);
    // From begin_frame, once a frame: the slots target_sweep_ lets go give their targets back (`swept`: its due() said so).
    void sweep_target_slots(bool swept);
    std::uint64_t target_key_ = 0;
    bool target_pass_active_ = false;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> alt_scene_rtv_heap_;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> alt_scene_dsv_heap_;
    bool output_scene_active_ = false;
    std::unique_ptr<TemporalUpscaler> temporal_;
    // An FSR 3 context being created off the render thread (its pipelines take seconds on an
    // integrated GPU), for the sizes and mode recorded below.
    std::future<std::unique_ptr<TemporalUpscaler>> temporal_pending_;
    UpscalerReport upscaler_report_{UpscalerApi::D3D12};
    bool scene_denoised_ = false;  // the last scene's light went through the upscaler's denoiser
    unsigned temporal_kind_ = 0;       // upscaler setting it was made for (2 FSR 3, 3 DLSS)
    bool temporal_wide_ = false;       // made for the float scene (HDR output): colour past white
    bool temporal_rr_ = false;         // DLSS made as Ray Reconstruction (the tracer running)
    unsigned temporal_quality_ = 0;
    std::int64_t temporal_last_upscale_us_ = 0;
    // A presented frame's Streamline markers have begun (begin_frame) and not yet ended (present).
    bool streamline_frame_open_ = false;
    // DLSS Frame Generation's HUD-less picture: the upscaled scene before the 2D layer (taken at
    // the output scene target switch), copied as the display copy copies the frame and presented as the
    // frame is, into a backbuffer-sized target.
    SceneTargetSet fg_hudless_scene_target_;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> fg_hudless_rtv_heap_;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> fg_hudless_dsv_heap_;
    DisplayTexture fg_hudless_display_{};
    Microsoft::WRL::ComPtr<ID3D12Resource> fg_hudless_target_;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> fg_hudless_target_rtv_heap_;
    bool fg_hudless_common_ = false;             // fg_hudless_target_ is in the common layout (handed to the SDKs)
    bool fg_hudless_scene_ = false;              // this frame's scene was taken
    bool fg_hudless_taken_ = false;              // a picture's HUD-less copy is waiting
    std::uint32_t fg_hudless_slot_ = 0u;         // the picture it went with
    std::uint64_t fg_hudless_used_step_ = 0u;   // idle_clock() when frame generation ran
    std::uint64_t hdr_capture_used_step_ = 0u;  // idle_clock() when a capture drew the SDR picture
    std::uint64_t motion_used_frame_ = 0u;       // the last frame a scene asked for the motion, reactive and layer targets
    std::uint64_t motion_used_step_ = 0u;        // idle_clock() at that frame (the idle trim's stamp)
    std::uint64_t output_scene_used_step_ = 0u; // idle_clock() when an output scene target was asked for (alt_scene_)
    std::uint64_t wide_scene_used_step_ = 0u;   // idle_clock() when a scene asked for the wide colour targets (hdr_scene_scene_)
    // Once a frame: hands the frame generation and temporal targets back after kIdleSteps game steps unused (idle_clock.h), at the frame's fence.
    void trim_idle_effect_targets();
    void take_fg_hudless_scene();
    void present_fg_hudless(const DisplayTexture& source, const D3D12_VIEWPORT& viewport, const D3D12_RECT& scissor);
    unsigned temporal_render_w_ = 0;
    unsigned temporal_render_h_ = 0;
    unsigned temporal_output_w_ = 0;
    unsigned temporal_output_h_ = 0;
    std::uint64_t temporal_frame_ = 0;
    bool temporal_history_valid_ = false;
    bool scene_temporal_ = false;
    // The scene writes the motion target: a temporal scene.
    bool scene_motion_ = false;
    float scene_jitter_[2]{};
    float scene_camera_[3]{1.0f, 100000.0f, 1.0f};
    std::array<float, 12> scene_view_{};
    bool scene_view_known_ = false;
    Microsoft::WRL::ComPtr<ID3D12Resource> motion_target_;
    // draw.post's root signature and pipelines (a program's for a target format and samples), and those of programs
    // freed, kept until the frames in flight end.
    struct ModPostPipeline {
        std::uint32_t program = 0u;
        DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
        UINT samples = 1u;
        Microsoft::WRL::ComPtr<ID3D12PipelineState> pipeline;  // null: the device refused it
    };
    struct RetiredPipeline {
        Microsoft::WRL::ComPtr<ID3D12PipelineState> pipeline;
        std::uint64_t free_from = 0u;
    };
    Microsoft::WRL::ComPtr<ID3D12RootSignature> mod_post_root_;
    bool mod_post_root_failed_ = false;
    std::vector<ModPostPipeline> mod_post_pipelines_;
    std::vector<RetiredPipeline> mod_post_retired_;
    std::uint64_t mod_post_epoch_ = 0u;
    bool ensure_mod_post_root();
    [[nodiscard]] ID3D12PipelineState* mod_post_pipeline(const ModPostProgram& program, DXGI_FORMAT format, UINT samples);
    void release_mod_post();
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> motion_rtv_heap_;
    D3D12_CPU_DESCRIPTOR_HANDLE motion_rtv_{};
    FrameMap motion_target_map_{};
    // The visibility buffer's targets (vis_scene): the opaque word, the clear layer's first interface and its depth, at
    // the scene's size, made while the tracer runs (ensure_vis_targets) and retired with the motion target.
    Microsoft::WRL::ComPtr<ID3D12Resource> vis_target_;
    Microsoft::WRL::ComPtr<ID3D12Resource> water_vis_target_;
    Microsoft::WRL::ComPtr<ID3D12Resource> water_depth_;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> vis_rtv_heap_;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> water_dsv_heap_;
    D3D12_CPU_DESCRIPTOR_HANDLE vis_rtv_{};
    D3D12_CPU_DESCRIPTOR_HANDLE water_vis_rtv_{};
    D3D12_CPU_DESCRIPTOR_HANDLE water_dsv_{};
    FrameMap vis_target_map_{};
    bool vis_scene_ = false;        // this scene's motion pass binds the visibility target (begin_motion_scene)
    bool water_vis_drawn_ = false;  // the first interface was drawn this scene (rt_water_vis_begin)
    [[nodiscard]] bool ensure_vis_targets();
    void retire_vis_targets();
    void present_to_swap_chain();
    // An upload ring could not grow (out of upload memory): no further attempts.
    bool ring_growth_failed_ = false;
    bool present_game_frame_ = false;
    // The wide scene's colour targets (begin_wide_scene), over the scene target's own depth.
    SceneTargetSet hdr_scene_scene_;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> hdr_scene_rtv_heap_;
    // HDR output's 2D layer (begin_layer_2d): its set while the float set is live, the float set while it is; the
    // layer as it started (layer2d_base_, single-sample), what the merge compares with.
    SceneTargetSet layer2d_set_;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> layer2d_rtv_heap_;
    Microsoft::WRL::ComPtr<ID3D12Resource> layer2d_base_;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> layer2d_base_rtv_heap_;
    Microsoft::WRL::ComPtr<ID3D12RootSignature> layer2d_merge_root_;
    std::array<Microsoft::WRL::ComPtr<ID3D12PipelineState>, 4> layer2d_start_pipelines_;  // by log2 samples
    std::array<Microsoft::WRL::ComPtr<ID3D12PipelineState>, 4> layer2d_merge_pipelines_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> layer2d_start_pair_;  // without MSAA: the layer and its start, one draw
    bool layer2d_live_ = false;
    bool layer2d_failed_ = false;  // a pipeline could not be made: the 2D layer is drawn in the float scene
    std::uint64_t layer2d_used_step_ = 0u;  // idle_clock() when a frame last drew a 2D layer
    // The wide set is the live scene target (begin_wide_scene to end_wide_scene), swapped with the set that held it.
    bool wide_live_ = false;
    // HDR output: the scene target, the output scene and the frame shown are kSceneHdrColorFormat, and the post chain's
    // pictures too (PostProcessor::set_wide), so the scene's light past white reaches the last write, which fits it into
    // the display's range once (FinalWriteHdr). apply_window_size makes the targets again when it changes. The wide set
    // and its camera are not used then: the scene is already wide, and HDR wants no shoulder before the last write.
    bool float_scene_ = false;
    bool light_scene_ = false;  // light_scene(); live_->hdr is either
    rt::LightBack rt_light_back_;
    [[nodiscard]] bool denoiser_takes_light() const;  // DLSS Ray Reconstruction, by the settings and the device
    [[nodiscard]] DXGI_FORMAT scene_color_format() const noexcept {
        return float_scene_ ? kSceneHdrColorFormat : kSceneColorFormat;
    }
    // A set over the live scene target's depth at its size and samples, in `format` (the wide set's, or the 2D layer's).
    bool ensure_wide_set(SceneTargetSet& set, Microsoft::WRL::ComPtr<ID3D12DescriptorHeap>& rtv_heap,
                         DXGI_FORMAT format = kSceneHdrColorFormat);
    // The 2D layer's pipelines: its start from the float scene (`merge` false, the 10-bit format) and its pixels back into
    // the float scene (`merge`), at a sample count; null when one cannot be made.
    ID3D12PipelineState* layer_pipeline(bool merge, unsigned samples);
    // The start without MSAA: the layer and its kept start written by one draw (layer_start_shader_source).
    ID3D12PipelineState* layer_start_pair_pipeline();
    // A fullscreen draw of `pipeline` into `rtvs` (`count` targets, `width` x `height`) reading descriptor table `table`.
    void record_layer_draw(ID3D12PipelineState* pipeline, ID3D12RootSignature* root, const D3D12_CPU_DESCRIPTOR_HANDLE* rtvs,
                           unsigned count, unsigned width, unsigned height, D3D12_GPU_DESCRIPTOR_HANDLE table,
                           bool constants);
    void record_hdr_begin();
    void record_hdr_end();
    SceneCamera camera_pass_;
    ComposeRowsD3D12 compose_;
    camera::MeterClock camera_clock_;
    // persistent_views: the conversion-source views live in the descriptor
    // ring's persistent prefix (else the caller writes them per use).
    // unordered_access: the colour target takes compute writes (the temporal
    // upscaler's output, as the live output scene target).
    bool create_scene_set(SceneTargetSet& set, Microsoft::WRL::ComPtr<ID3D12DescriptorHeap>& rtv_heap,
                        Microsoft::WRL::ComPtr<ID3D12DescriptorHeap>& dsv_heap, const FrameMap& map,
                        bool persistent_views = true, bool unordered_access = false, unsigned samples = 1u,
                        bool hdr = false, unsigned width = kFrameUnits, unsigned height = kFrameUnits, bool target = false);
    void write_scene_set_views(SceneTargetSet& set, const DescriptorRing::Persistent& table);
    void swap_scene_with(SceneTargetSet& other);
    // The last frame's start (the hitch log's intervals, begin to begin).
    // The effects layer: its colour (what the effects added, as they blended into the scene target) and transmittance (what of
    // the scene target behind them they let through), render targets 2 and 3 of a layer draw; whether this scene's is open.
    Microsoft::WRL::ComPtr<ID3D12Resource> layer_color_;
    Microsoft::WRL::ComPtr<ID3D12Resource> layer_trans_;
    D3D12_CPU_DESCRIPTOR_HANDLE layer_color_rtv_{};
    D3D12_CPU_DESCRIPTOR_HANDLE layer_trans_rtv_{};
    bool layer_window_ = false;
    void record_layer_begin();
    bool reactive_scene_ = false;   // this scene's blended draws write the reactive mask (begin_motion_scene)
    [[nodiscard]] bool temporal_inputs_match(const TemporalUpscaleInputs& in) const;
// suspend_temporal_interpolation, and the settings it was decided at.
    struct TemporalInterpKey {
        unsigned upscaler = 0;
        unsigned quality = 0;
        FrameMap scene_map{};
        FrameMap output_map{};
        float max_fps = 0.0f;
        unsigned vsync = 0;
        double refresh_hz = 0.0;
        friend bool operator==(const TemporalInterpKey&, const TemporalInterpKey&) = default;
    };
    [[nodiscard]] TemporalInterpKey temporal_interp_key() const;
    TemporalInterpHold temporal_interp_hold_;
    TemporalInterpKey temporal_interp_key_{};
    FrameGpuTime frame_gpu_;  // the frame's GPU time: the governor's and the interpolation's measures
    bool scene_drawn_ = false;
    std::array<bool, kFramesInFlight> frame_scene_drawn_{};
    std::array<bool, kFramesInFlight> frame_generated_{};
    std::atomic<double> measured_present_hz_{0.0};
    PresentRate present_rate_;
    // Render target 1 bound next to the scene target (0 none, 1 the motion target, 2 the reactive mask).
    std::uint8_t bound_rt_aux_ = 0;
    Microsoft::WRL::ComPtr<ID3D12Resource> reactive_target_;
    D3D12_CPU_DESCRIPTOR_HANDLE reactive_rtv_{};
// The vertex and matrix rings: a frame reads the frame before's vertices and rows, so they advance past a frame in flight.
    unsigned history_segment_ = 0;
    std::array<std::uint64_t, kRingSegments> history_segment_fence_{};
    std::size_t history_begin_vertex_ = 0, history_begin_matrix_ = 0;
    bool history_used_ = true;

    // Backbuffers + present blit.
    static constexpr unsigned kSwapChainBuffers = 3;
    std::array<Microsoft::WRL::ComPtr<ID3D12Resource>,
        kSwapChainBuffers> backbuffers_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> blit_pipeline_;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> xr_rtv_heap_;  // svc.xr's eye image
    // rt_apply's multiply blend, rt_add's add and rt_over's alpha over, two scene colour formats each (made at the first use).
    enum class RtBlit : unsigned { Multiply, Add, Over, Count };
    void rt_blit(void* texture, unsigned width, unsigned height, RtBlit mode);
    Microsoft::WRL::ComPtr<ID3D12PipelineState> rt_apply_pipelines_[static_cast<unsigned>(RtBlit::Count)][2];
    DXGI_FORMAT rt_apply_formats_[static_cast<unsigned>(RtBlit::Count)][2]{};
    // Presentation image quality; present() keeps the plain blit while it is
    // not ready.
    PostProcessor post_process_;
    AmbientOcclusion ambient_occlusion_;
    core::AoMisses ao_misses_;
    GameBloom game_bloom_;
    unsigned scene_jitter_index_ = 0u, scene_jitter_phases_ = 0u;
    // A scene colour that could not take the scene's place, kept until the GPU is done with it.
    struct OldSceneTarget {
        gpu::TextureRef texture;
        std::uint64_t free_from = 0u;
    };
    std::vector<OldSceneTarget> old_scene_targets_;
    SceneView scene_ao_view_{};
    std::vector<ao::ObjectOccluder> scene_ao_objects_;
    // scene target-copy destination textures (render targets) are placed in shared
    // heaps rather than committed one by one (gpu_placed_textures.h).
    PlacedTextureAllocator frame_pass_heap_{
        D3D12_HEAP_FLAG_ALLOW_ONLY_RT_DS_TEXTURES, 128ull << 20};

    Microsoft::WRL::ComPtr<ID3D12RootSignature> root_signature_;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> sampler_heap_;
    std::uint32_t sampler_config_ = ~0u;
    std::uint32_t sampler_generation_ = 1u;
    bool sampler_ready_ = false;
    SamplerSlotCache sampler_slots_;
    // What frames in flight may still read when it is given up, per frame slot (core::RetireRing; its first user is the
    // sampler heap a full or a changed one leaves behind).
    core::RetireRing retire_ring_{kFramesInFlight};
    // The texture region is the first part of srv_ring_'s heap: a view's slot is its TextureStore index and the last slot
    // (null_texture_slot_) holds the null view (an empty map). When the region grows (install_texture_heap,
    // grow_texture_heap) the ring builds a larger heap; the replaced heap is kept until the GPU is past the frames that
    // recorded commands with it (retire_ring_).
    std::uint32_t null_texture_slot_ = 0u;
    void install_texture_heap(TextureStore& cache, std::uint32_t slots);
    [[nodiscard]] DescriptorRing::Persistent allocate_persistent_descriptors(unsigned count);
    void fill_sampler_heap(ID3D12DescriptorHeap* heap, const RenderConfig& cfg);
    void grow_texture_heap(std::uint32_t index);
    // The descriptor ring grew a frame's segment into a new heap: the texture views go into it again.
    void texture_heap_replaced();
    const void* mirrored_backend_ = nullptr;
    TextureStore* mirrored_store_ = nullptr;
    // The texture lists' chunks (t18; core::TextureLists): upload buffers, mapped for their life.
    std::vector<Microsoft::WRL::ComPtr<ID3D12Resource>> texture_list_chunks_;
    gpu::Encoder encoder_;
    gpu::UploadMemory zero_stream_{};
    std::uint32_t zero_stream_bytes_ = 0u;

    UploadRing vertex_ring_;
    UploadRing index_ring_;
    UploadRing constant_ring_;
    UploadRing matrix_ring_;        // palette snapshots (structured)
    DescriptorRing srv_ring_;

    unsigned frame_slot_ = 0;
    std::uint64_t frame_index_ = 0;
    std::uint64_t next_fence_value_ = 0;


    std::string next_backbuffer_capture_path_;
    std::string generated_capture_path_;  // of the frame AMD makes at the coming present, where a test asked a picture
    // The pictures copied out (the presented picture and the display picture), each its own readback buffer; a display
    // picture's texture is held until its copy is done.
    struct CaptureReadback {
        Microsoft::WRL::ComPtr<ID3D12Resource> buffer;
        Microsoft::WRL::ComPtr<ID3D12Resource> held;
    };
    using Captures = PictureCaptures<CaptureReadback>;
    Captures captures_;
    // svc.display: each output's swap chain and targets, made at its first picture; the output being drawn into.
    struct DisplayOutput;
    struct DisplayOutputs;
    std::shared_ptr<DisplayOutputs> displays_;
    bool display_in_ = false;  // between begin_display and end_display: the targets in place are a display's
    [[nodiscard]] bool display_swap_chain(DisplayOutput& display, const display::Target& target);
    void display_swap_targets(DisplayOutput& display) noexcept;  // the display's targets in, or out again
    void release_display(DisplayOutput& display);                  // the card is done with its last picture
    void record_plain_blit(ID3D12Resource* source, D3D12_CPU_DESCRIPTOR_HANDLE target, const D3D12_VIEWPORT& viewport);
    // A readback buffer for a capture of `bytes`: a spare one, or a new one.
    [[nodiscard]] CaptureReadback capture_readback(UINT64 bytes, const wchar_t* name);

    // Presentation telemetry: successful DXGI submissions, distinct display picture
    // updates, frame-latency waits, Present blocking, and GPU timestamps.
    LARGE_INTEGER qpc_frequency_{};
    std::int64_t telemetry_window_start_qpc_ = 0;
    std::int64_t last_present_qpc_ = 0;
    std::int64_t swap_present_qpc_ = 0;   // every present's, telemetry or not (last_present_qpc)
    std::uint64_t telemetry_new_pictures_start_ = 0;
    std::uint64_t telemetry_pictures_made_start_ = 0;
    PresentPacer present_pacer_;
    bool window_shown_ = false;
    std::uint64_t telemetry_present_count_ = 0;
    std::uint64_t telemetry_interval_count_ = 0;
    double telemetry_interval_ms_ = 0.0;
    double telemetry_interval_max_ms_ = 0.0;
    double telemetry_present_ms_ = 0.0;
    double telemetry_present_max_ms_ = 0.0;
    double telemetry_pace_wait_ms_ = 0.0;
    double telemetry_pace_wait_max_ms_ = 0.0;
    double telemetry_gpu_ms_ = 0.0;
    // GPU time by a command list's place in its frame (0: the first list after a present; the last place collects
    // the rest), for present-stats' gpu-by-list-ms.
    static constexpr unsigned kGpuListPlaces = 6;
    std::array<std::uint8_t, kFramesInFlight> timestamp_list_place_{};
    unsigned list_in_frame_ = 0;
    std::array<double, kGpuListPlaces> telemetry_gpu_by_place_{};
    std::array<unsigned, kGpuListPlaces> telemetry_gpu_by_place_count_{};
    std::uint64_t telemetry_gpu_samples_ = 0;
    // Refresh rate of the swap chain's output (EnumDisplaySettings) and, per
    // telemetry window, how many refreshes each displayed frame stayed on
    // screen (DXGI frame statistics; index 4 counts 4 or more).
    double display_refresh_hz_ = 0.0;
    // The display varies its refresh with the presents (refresh_answer_, proved from the presents' frame statistics):
    // display_refresh_hz_ is then the cap that keeps it in its range, the sync interval is the configured one, and presents
    // are held at the cap. refresh_probe_hz_: the presents' proof holds them at this rate now (0: none).
    bool variable_refresh_ = false;
    RefreshAnswer refresh_answer_;
    double refresh_probe_hz_ = 0.0;
    galaxy::ClockInterval display_refresh_{500, true};  // refresh_display_rate twice a second on the clock
    double display_mode_hz_ = 0.0;             // the mode's rate, read when the display changes
    // The output's colour space and luminances as last read (read_display_output; read_output_hdr), and whether it has been read.
    OutputHdr display_reading_{};
    bool display_read_ = false;
    // Windows' HDR for that display (os_hdr.h): whether it takes HDR with Windows HDR off, and the game's last wish for it.
    os_hdr::Display os_display_{};
    bool os_hdr_asked_ = false;
    bool os_hdr_wanted_ = false;
    HMONITOR os_hdr_monitor_ = nullptr;
    void read_display_output();
    // HDR10 output: the swap chain is R10G10B10A2 in the ST 2084 colour space while hdr_active_, and the post chain's last
    // write encodes for it with hdr_output_'s levels. reconcile_hdr_output follows the setting, the display and frame
    // generation at a frame boundary; set_swap_chain_hdr changes the buffers' format (ResizeBuffers) and colour space.
    bool hdr_active_ = false;
    bool hdr_failed_ = false;  // the last switch to HDR10 failed: not tried again until the setting or the display changes
    PostOutput hdr_output_{};
    void reconcile_hdr_output();
    void publish_display_hdr();
    bool set_swap_chain_hdr(bool hdr, const PostOutput& levels);
    // 10-bit SDR (RenderConfig::ten_bit_output): the swap chain R10G10B10A2 in the sRGB colour space while ten_bit_active_,
    // the last write rounding to 1023 levels; followed by reconcile_hdr_output after HDR's switch. ten_bit_failed_: the
    // swap chain refused it, not tried again until the setting changes.
    bool ten_bit_active_ = false;
    bool ten_bit_failed_ = false;
    bool set_swap_chain_ten_bit(bool ten_bit);
    // The swap chain's buffers in `format` at their size, the render target views made again (the GPU waited for first).
    bool resize_swap_chain_format(DXGI_FORMAT format, const DXGI_SWAP_CHAIN_DESC1& current, const char* what);
    // The swap chain's format as it is: R10G10B10A2 for HDR10 and 10-bit SDR, else the 8-bit one. Frame generation's
    // context and HUD-less picture follow it.
    [[nodiscard]] DXGI_FORMAT swap_chain_format() const noexcept {
        return hdr_active_ || ten_bit_active_ ? DXGI_FORMAT_R10G10B10A2_UNORM : kBackbufferFormat;
    }
    void apply_hdr_metadata(const PostOutput& levels);
    // The SDR picture of the frame for a capture while the swap chain is HDR: the post chain's last write again, into an
    // R8G8B8A8 target of the swap chain's size (kept). Null when the target cannot be made.
    [[nodiscard]] ID3D12Resource* hdr_capture_picture(const DisplayTexture& source, const D3D12_VIEWPORT& viewport);
    // The player's screenshot of `source`, shown `view_width` x `view_height` on the screen (render/screenshot.h).
    void record_screenshot(const DisplayTexture& source, int view_width, int view_height);
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> screenshot_rtv_heap_;
    Microsoft::WRL::ComPtr<ID3D12Resource> hdr_capture_target_;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> hdr_capture_rtv_heap_;
    UINT last_stats_present_count_ = 0;
    UINT last_stats_present_refresh_count_ = 0;
    std::array<std::uint64_t, 5> telemetry_shown_refreshes_{};

    // scene target->texture copy destinations, keyed by (game dest address, copy format,
    // depth-source). SMG reuses one address with different copy formats, and each format
    // needs its own converted texture. The resource is reused across copies and recreated
    // only on size change; the TextureStore alias is refreshed per copy (cheap when unchanged).
    struct FramePassTarget {
        Microsoft::WRL::ComPtr<ID3D12Resource> texture;
        UINT width = 0;
        UINT height = 0;
        D3D12_CPU_DESCRIPTOR_HANDLE rtv{};
        bool rtv_valid = false;
    };
    // One texture per capture key at the frame's extent in kSceneColorFormat, kept until the game frees the texture
    // (free_target) or the frame's size or samples change.
    std::unordered_map<std::uint64_t, FramePassTarget> frame_pass_targets_;
    // Render-owner-only aggregate work counts, reported once at shutdown.
    // Payload bytes are copied pixels, not a device allocation-size estimate.
    std::uint64_t frame_pass_requests_ = 0;
    std::uint64_t frame_passes_drawn_ = 0;
    // Interpolation: copy textures retired during a game-frame ring segment.

    // Conversion blit pipeline (its root signature is a module static beside the
    // present blit's) and CPU-only descriptors for conversion destinations. RTV
    // descriptors are consumed at record time, so every copy rebinds the same
    // CPU-only scratch slot. scene target source SRVs occupy an immutable prefix of the
    // active shader-visible heap.
    Microsoft::WRL::ComPtr<ID3D12PipelineState> conv_pipeline_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> display_filter_pipeline_;  // 1:1 display copies without gamma
    // The same into a kSceneHdrColorFormat picture (the frame shown with float_scene_).
    Microsoft::WRL::ComPtr<ID3D12PipelineState> conv_pipeline_wide_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> display_filter_pipeline_wide_;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> conv_rtv_heap_;
    D3D12_CPU_DESCRIPTOR_HANDLE conv_scratch_rtv_{};
    detail::ConversionRtvSlot conv_scratch_rtv_slot_;

    static const std::uint8_t* pin_readback_mapping(ID3D12Resource* readback);

};

// The renderer RenderCore builds against (renderer_vk.h defines it for Vulkan).
using Renderer = RendererD3D12;

}  // namespace galaxy::render
