#pragma once
// The renderer's own pipelines on Direct3D 12 (post-process, bloom, ambient occlusion, the scene camera, the mod post pass,
// present and conversion) through the driver cache the game's pipelines use (pipelines_d3d12.cpp, ID3D12PipelineLibrary):
// loaded when a run on this driver made the same pipeline before, made and stored otherwise. A pipeline is named by a hash
// of every field of its description, of its programs' bytes and of its root signature where make_root_signature made it (of
// any other, one that alone changed fails to load, is made, and its store is refused, as for any name already stored). Safe
// from any thread.
#include "galaxy/windows_api.h"
#include <d3d12.h>

#include <cstdint>

namespace galaxy::render::core {

HRESULT utility_pipeline(ID3D12Device* device, const D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc,
                         ID3D12PipelineState** out);
HRESULT utility_pipeline(ID3D12Device* device, const D3D12_COMPUTE_PIPELINE_STATE_DESC& desc,
                         ID3D12PipelineState** out);

// A pipeline compiled past the cache. A creation holds every Present of its device (present_gate.h), so it is compiled on a
// second device of the card, which presents nothing, and `device` takes it from its blob, a load of a fraction of a
// millisecond. That needs the factory `device` came from, kept on it as private data (Windows' own runtime gives a card one
// device alone), and a root signature of make_root_signature. Without them `device` compiles it, its Presents held.
inline constexpr GUID kDeviceFactory = {0x5d1c8a52, 0x3f0b, 0x4c61, {0x9b, 0x7e, 0x21, 0x4a, 0x6f, 0x0c, 0x5e, 0x01}};
HRESULT compile_pipeline(ID3D12Device* device, const D3D12_COMPUTE_PIPELINE_STATE_DESC& desc, ID3D12PipelineState** out);
// A root signature with its serialized form kept on it. A static sampler is refused: a compiled pipeline holds the sampler's
// number on the device that made it, and NVIDIA's driver looks it up among the samplers of the device that takes the blob, a
// second one or a later start's. It then reads through another sampler until the driver has compiled it again behind the game.
HRESULT make_root_signature(ID3D12Device* device, const D3D12_ROOT_SIGNATURE_DESC& desc, ID3D12RootSignature** out);

// Pipelines loaded from the cache and made (compiled) by utility_pipeline since the start: tests and diagnostics.
struct UtilityPipelineCounts {
    std::uint64_t loaded = 0u;
    std::uint64_t made = 0u;
};
[[nodiscard]] UtilityPipelineCounts utility_pipeline_counts() noexcept;

}  // namespace galaxy::render::core
