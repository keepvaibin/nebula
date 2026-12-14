// SPDX-License-Identifier: GPL-3.0-only
#include "galaxy/render/pbr/sky_post_seat_d3d12.h"

#include <utility>

#include "galaxy/render/gpu_upload_ring.h"
#include "galaxy/render/renderer_d3d12.h"

namespace galaxy::pbr {

using Microsoft::WRL::ComPtr;

bool SkyPostSeatD3D12::begin(const GpuPlan& plan, const SkyPostScene& scene, std::string& why) {
    scene_ = &scene;
    return walker_.begin(plan, *this, why);
}

bool SkyPostSeatD3D12::next(ID3D12GraphicsCommandList* list, const GpuPass*& step, std::string& why) {
    list_ = list;
    renderer_.views->bind(list);
    return walker_.next(list, *this, step, why);
}

D3D12Host::Views SkyPostSeatD3D12::views(std::uint32_t count) {
    const render::DescriptorRing::Table table = renderer_.views->allocate(count);
    // A segment that grew is in a new heap.
    renderer_.views->bind(list_);
    return {table.cpu, table.gpu};
}

D3D12Host::Room SkyPostSeatD3D12::upload(std::size_t bytes, std::size_t align) {
    if (bytes <= kSkyPostRingPiece) {
        const render::UploadRing::Allocation at = renderer_.uploads->try_allocate(bytes, align);
        if (at.cpu != nullptr) {
            return {at.cpu, renderer_.uploads->resource_of(at), at.offset, at.gpu};
        }
    }
    const D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_UPLOAD, {}, {}, 0, 0};
    D3D12_RESOURCE_DESC d{};
    d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    d.Width = bytes;
    d.Height = d.DepthOrArraySize = d.MipLevels = 1;
    d.SampleDesc.Count = 1;
    d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ComPtr<ID3D12Resource> made;
    void* cpu = nullptr;
    const D3D12_RANGE none{0, 0};
    if (FAILED(renderer_.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&made))) ||
        FAILED(made->Map(0, &none, &cpu))) {
        return {};
    }
    const Room room{static_cast<std::byte*>(cpu), made.Get(), 0, made->GetGPUVirtualAddress()};
    renderer_.retire(std::move(made));
    return room;
}

void SkyPostSeatD3D12::release(ComPtr<IUnknown> object) {
    // A pipeline goes with the walker alone, when the GPU is past every frame (stop).
    ComPtr<ID3D12Resource> resource;
    if (object != nullptr && SUCCEEDED(object.As(&resource))) {
        renderer_.retire(std::move(resource));
    }
}

D3D12Image SkyPostSeatD3D12::image(GpuImage image) {
    const render::rt::TextureView& v = scene_->image(image);
    return {static_cast<ID3D12Resource*>(v.texture), static_cast<DXGI_FORMAT>(v.format)};
}

D3D12Host::Scene SkyPostSeatD3D12::scene() {
    const render::rt::PassBinds& t = scene_->tables;
    Scene s{t.constants.at, t.buffers[0].at, {}, renderer_.views->texture_gpu_start()};
    static_assert(std::tuple_size_v<decltype(s.meshes)> == render::rt::kPassMeshBuffers);
    for (std::size_t n = 0; n < s.meshes.size(); ++n) {
        s.meshes[n] = t.mesh[n].at;
    }
    return s;
}

}  // namespace galaxy::pbr
