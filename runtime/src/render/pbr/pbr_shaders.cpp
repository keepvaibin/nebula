// SPDX-License-Identifier: GPL-3.0-only
#include "galaxy/render/pbr/pbr_shaders.h"

namespace galaxy::pbr {
namespace {

#if defined(GALAXY_PBR_DXIL)
namespace dxil {
#include "pbr_shaders_dxil.h"
}
#endif
#if defined(GALAXY_PBR_SPIRV)
namespace spirv {
#include "pbr_shaders_spirv.h"
}
#endif
#if defined(GALAXY_PBR_MSL)
namespace msl {
#include "pbr_shaders_msl.h"
}
#endif

template <class Table>
[[maybe_unused]] std::span<const std::byte> find(const Table& table, std::string_view file, std::string_view entry) {
    for (const auto& one : table) {
        if (file == one.file && entry == one.entry) {
            return std::as_bytes(std::span(one.data, one.size));
        }
    }
    return {};
}

}  // namespace

std::span<const std::byte> pbr_shader_dxil([[maybe_unused]] std::string_view file, [[maybe_unused]] std::string_view entry) {
#if defined(GALAXY_PBR_DXIL)
    return find(dxil::kPbrShaders, file, entry);
#else
    return {};
#endif
}

std::span<const std::byte> pbr_shader_spirv([[maybe_unused]] std::string_view file, [[maybe_unused]] std::string_view entry) {
#if defined(GALAXY_PBR_SPIRV)
    return find(spirv::kPbrShaders, file, entry);
#else
    return {};
#endif
}

std::optional<PbrMsl> pbr_shader_msl([[maybe_unused]] std::string_view file, [[maybe_unused]] std::string_view entry) {
#if defined(GALAXY_PBR_MSL)
    for (const auto& one : msl::kPbrShaders) {
        if (file == one.file && entry == one.entry) {
            return PbrMsl{{one.data, one.size}, {one.threads[0], one.threads[1], one.threads[2]}, {one.bindings, one.binding_count}};
        }
    }
#endif
    return std::nullopt;
}

}  // namespace galaxy::pbr
