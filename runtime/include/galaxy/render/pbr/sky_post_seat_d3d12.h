// SPDX-License-Identifier: GPL-3.0-only
// The list's walker (sky_post_d3d12.h) in the Direct3D 12 renderer: its views from the renderer's descriptor ring, its
// uploads from one of its upload rings, and what it lets go of to the renderer's retired resources.
#pragma once

#include <functional>
#include <string>

#include "galaxy/render/pbr/sky_post_d3d12.h"
#include "galaxy/render/pbr/sky_post_seat.h"

namespace galaxy::render {
class DescriptorRing;
class UploadRing;
}  // namespace galaxy::render

namespace galaxy::pbr {

class SkyPostSeatD3D12 final : private D3D12Host {
public:
    struct Renderer {
        ID3D12Device* device = nullptr;
        render::DescriptorRing* views = nullptr;    // its texture slots are the scene's textures
        render::UploadRing* uploads = nullptr;
        std::function<void(Microsoft::WRL::ComPtr<ID3D12Resource>)> retire;  // gone once the GPU is past the frame being recorded
    };
    explicit SkyPostSeatD3D12(Renderer renderer) : renderer_(std::move(renderer)) {}

    // Every pipeline, once, out of `shaders` (pbr_shader_dxil): some hundred milliseconds where the driver has not seen them.
    bool start(const ShaderBytes& shaders, std::string& why) { return walker_.start(renderer_.device, shaders, why); }
    bool started() const { return walker_.started(); }
    // SkyPostD3D12::begin and next. `scene` stays as it is until the list is done; its images are asked for when a pass binds
    // them, so one made or turned during a step of the renderer's may be put into it then.
    bool begin(const GpuPlan& plan, const SkyPostScene& scene, std::string& why);
    bool next(ID3D12GraphicsCommandList* list, const GpuPass*& step, std::string& why);
    // An image of the list's; null: it is not made.
    ID3D12Resource* made(GpuImage image) const { return walker_.image(image); }
    void forget() { walker_.forget(*this); }
    // The GPU is past every frame.
    void stop() { walker_.stop(*this); }

private:
    Views views(std::uint32_t count) override;
    Room upload(std::size_t bytes, std::size_t align) override;
    void release(Microsoft::WRL::ComPtr<IUnknown> object) override;
    D3D12Image image(GpuImage image) override;
    Scene scene() override;
    std::span<const GpuCaster> casters() override { return scene_->casters; }

    Renderer renderer_;
    SkyPostD3D12 walker_;
    const SkyPostScene* scene_ = nullptr;
    ID3D12GraphicsCommandList* list_ = nullptr;
};

}  // namespace galaxy::pbr
