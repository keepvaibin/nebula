// SPDX-License-Identifier: GPL-3.0-only
// Walks a frame's list (sky_post_gpu.h) on Direct3D 12: makes its images, its pipelines and its views, puts each image in
// the use the list says, and calls back for what only the renderer can do. Everything it records goes into the caller's
// command list; it keeps no queue, fence or heap of its own but for the depth views.
#pragma once

#include <array>
#include <cstddef>
#include <functional>
#include <map>
#include <span>
#include <string>
#include <vector>

#include "galaxy/windows_api.h"
#include <d3d12.h>
#include <wrl/client.h>

#include "galaxy/render/pbr/sky_post_gpu.h"

namespace galaxy::pbr {

// One of the renderer's images (GpuImage::Depth to Output), in the state the passes have for it: NON_PIXEL_SHADER_RESOURCE
// read, UNORDERED_ACCESS for Upscaled and Output where they are written.
struct D3D12Image {
    ID3D12Resource* resource = nullptr;
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;  // to read or write it as
};

// What the renderer gives and does.
class D3D12Host {
public:
    virtual ~D3D12Host() = default;

    // So many shader-visible views side by side in the CBV, SRV and UAV heap that is bound, good for this frame.
    struct Views {
        D3D12_CPU_DESCRIPTOR_HANDLE cpu{};
        D3D12_GPU_DESCRIPTOR_HANDLE gpu{};
    };
    virtual Views views(std::uint32_t count) = 0;
    // Memory the CPU writes and the GPU reads this frame; `cpu` null: there is none.
    struct Room {
        std::byte* cpu = nullptr;
        ID3D12Resource* resource = nullptr;
        std::uint64_t offset = 0;
        D3D12_GPU_VIRTUAL_ADDRESS gpu = 0;
    };
    virtual Room upload(std::size_t bytes, std::size_t align) = 0;
    // Lets go of it once the GPU is past every frame so far.
    virtual void release(Microsoft::WRL::ComPtr<IUnknown> object) = 0;

    virtual D3D12Image image(GpuImage image) = 0;
    // The scene by the tracer's registers (rt_bindings.hlsli).
    struct Scene {
        D3D12_GPU_VIRTUAL_ADDRESS frame = 0;       // b0
        D3D12_GPU_VIRTUAL_ADDRESS items = 0;       // t1
        std::array<D3D12_GPU_VIRTUAL_ADDRESS, 9> meshes{};  // t21 to t29
        D3D12_GPU_DESCRIPTOR_HANDLE textures{};    // t0 up in space 1
    };
    virtual Scene scene() = 0;
    // What throws a shadow, all of the scene about the eye and beyond the picture's edges too: no map is drawn of what is
    // not here. An item without a mesh is not a caster. As `scene`, good from the renderer's first step on.
    virtual std::span<const GpuCaster> casters() = 0;
    // Before and after each pass, for its time.
    virtual void mark(ID3D12GraphicsCommandList*, GpuPart, bool) {}
};

// A program's DXIL by its file and its entry; empty: this build has none.
using ShaderBytes = std::function<std::span<const std::byte>(std::string_view file, std::string_view entry)>;

class SkyPostD3D12 {
public:
    // The root signatures, and every program's pipeline. False, with why: the device refused one.
    bool start(ID3D12Device* device, const ShaderBytes& shaders, std::string& why);
    void stop(D3D12Host& host);
    // Lets go of the images alone: the picture's mode is off, or another SkyPostGpu's lists come next.
    void forget(D3D12Host& host);
    bool started() const { return device_ != nullptr; }

    // A frame's list, in stretches, for the renderer draws its glass between some of these passes and its interface between
    // others. `begin` makes the list's images; `plan` then stays as it is until the frame's last stretch. `next` records on
    // to the renderer's next step and gives it in `step`, its images in the use the step has for them: the renderer records
    // that step and calls `next` again. A null step: the list is done. False, with why: the device has no memory for an
    // image or the host none for an upload. What was recorded of the frame is then thrown away, and the next list comes
    // after SkyPostGpu::forget and forget here.
    bool begin(const GpuPlan& plan, D3D12Host& host, std::string& why);
    bool next(ID3D12GraphicsCommandList* list, D3D12Host& host, const GpuPass*& step, std::string& why);

    // An image of the list's, for the renderer's own steps; null: it is not made.
    ID3D12Resource* image(GpuImage image) const;

private:
    struct Made {
        GpuTarget target{};
        Microsoft::WRL::ComPtr<ID3D12Resource> resource;
    };
    bool make(const GpuTarget& target, Made& out) const;
    void view(D3D12_CPU_DESCRIPTOR_HANDLE at, const GpuBind& bind, D3D12Host& host) const;
    void change(ID3D12GraphicsCommandList* list, const GpuPass& pass) const;
    bool fill(ID3D12GraphicsCommandList* list, const GpuFill& fill, D3D12Host& host) const;
    void shadows(ID3D12GraphicsCommandList* list, const float4 (&clip)[4], GpuFormat format, D3D12Host& host) const;

    ID3D12Device* device_ = nullptr;
    std::uint32_t step_ = 0;                                 // from one view to the next
    Microsoft::WRL::ComPtr<ID3D12RootSignature> plain_, scene_, casts_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> casters_[2][2];  // of 16 bits; with holes
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> depths_;    // the sun's maps, then the lamps' atlas
    std::uint32_t depth_step_ = 0;
    std::map<std::pair<std::string, std::string>, Microsoft::WRL::ComPtr<ID3D12PipelineState>, std::less<>> programs_;
    std::map<GpuImage, Made> made_;
    const GpuPlan* plan_ = nullptr;                          // the frame's, and how far it is recorded
    std::size_t at_ = 0;
    D3D12Host::Room constants_{};
};

}  // namespace galaxy::pbr
