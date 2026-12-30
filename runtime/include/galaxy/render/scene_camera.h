#pragma once

#include "galaxy/windows_api.h"
#include <d3d12.h>
#include <wrl/client.h>

#include <array>
#include <cstdint>

namespace galaxy::render {

class DescriptorRing;

// The wide 3D scene's camera (scene_camera.hlsl; numbers in scene_camera_shape.h). While the enhanced lighting is on the
// scene's colour stays past white in a float target; at the scene's end this meters the picture for the eye's exposure
// and writes it to the scene target through the exposure and the shoulder, every sample of a multisampled one. Widen is
// the other way, at the scene's begin: what the scene target already holds, into the wide target.
class SceneCamera {
public:
    SceneCamera() = default;
    SceneCamera(const SceneCamera&) = delete;
    SceneCamera& operator=(const SceneCamera&) = delete;
    ~SceneCamera() { shutdown(); }

    bool initialize(ID3D12Device* device);
    // svc.display: the eye (the exposure it has settled at) traded for a display's own, made here when it has none. False:
    // it cannot be made, and nothing was traded.
    struct Targets {
        Microsoft::WRL::ComPtr<ID3D12Resource> exposure;
        bool exposure_ready = false;
    };
    [[nodiscard]] bool swap_targets(Targets& other);
    void shutdown();
    // Every pipeline of the pass for each sample count up to `max_samples` (a power of two, at most 8) while the renderer
    // starts (P-052), so a frame never makes one; one the device refuses is not tried again. On any thread, while no
    // frame records with the pass.
    void prepare_pipelines(unsigned max_samples);
    [[nodiscard]] bool ready() const noexcept { return ready_; }
    // Asked before the scene goes into the wide colour: every pipeline that brings it back out is there at this sample count.
    // Without one the scene would stay in the wide target and the picture be black behind the game's own 2D; so the camera stays
    // off, as where it has no meter. One the device refused is not asked for again.
    [[nodiscard]] bool can_show(unsigned samples);

    struct Inputs {
        ID3D12Resource* wide = nullptr;     // single-sample, resolved, in RENDER_TARGET
        ID3D12Resource* wide_ms = nullptr;  // the multisampled target, or null, in RENDER_TARGET
        ID3D12Resource* depth = nullptr;     // the scene's single-sample depth, in the depth-write state
        D3D12_CPU_DESCRIPTOR_HANDLE rtv{};  // the scene target
        unsigned width = 0u, height = 0u, samples = 1u;
        float seconds = 0.0f;  // since the last meter; below zero the eye starts open
        bool resolve = false;  // tone-map MSAA samples directly into a single-sample output
    };
    // The pipeline state is left set for this pass; the caller binds its own again.
    bool record(ID3D12GraphicsCommandList* list, DescriptorRing& ring, const Inputs& in);

    struct WidenInputs {
        ID3D12Resource* picture = nullptr;  // the scene target's single-sample colour, in RENDER_TARGET
        D3D12_CPU_DESCRIPTOR_HANDLE rtv{};  // the wide target
        unsigned width = 0u, height = 0u, samples = 1u;
    };
    bool widen(ID3D12GraphicsCommandList* list, DescriptorRing& ring, const WidenInputs& in);

private:
    [[nodiscard]] bool make_exposure(Microsoft::WRL::ComPtr<ID3D12Resource>& out);
    [[nodiscard]] ID3D12PipelineState* camera_pipeline(unsigned samples, bool resolve);
    [[nodiscard]] ID3D12PipelineState* widen_pipeline(unsigned samples);

    ID3D12Device* device_ = nullptr;
    Microsoft::WRL::ComPtr<ID3D12RootSignature> root_signature_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> meter_;
    std::array<Microsoft::WRL::ComPtr<ID3D12PipelineState>, 4> camera_{};
    Microsoft::WRL::ComPtr<ID3D12PipelineState> camera_resolve_;
    std::array<Microsoft::WRL::ComPtr<ID3D12PipelineState>, 4> widen_{};
    unsigned failed_ = 0u;  // the device would not make: bits 0-3 camera_, 4 camera_resolve_, 5-8 widen_ (not tried again)
    Microsoft::WRL::ComPtr<ID3D12Resource> exposure_;
    bool exposure_ready_ = false;
    bool ready_ = false;
};

}  // namespace galaxy::render
