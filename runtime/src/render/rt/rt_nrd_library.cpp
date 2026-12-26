// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#include "galaxy/render/rt/rt_nrd_library.h"

#include "galaxy/nrd_library.h"
#include "galaxy/path_text.h"

#include <algorithm>
#include <cstdio>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#if defined(_WIN32)
#include "render/locked_file.h"
#else
#include <dlfcn.h>
#endif

namespace galaxy::render::rt {
namespace {

bool g_tried = false;
NrdLibrary g_loaded{};
const NrdLibrary* g_library = nullptr;

// The pinned library of the first folder that has it, loaded.
void* open_library() {
    const NrdPackage* const package = nrd_package();
    for (const std::filesystem::path& folder : package != nullptr ? nrd_directories() : std::array<std::filesystem::path, 2>{}) {
        std::error_code error;
        const std::filesystem::path file = folder / (package != nullptr ? package->files[0].name : "");
        if (folder.empty() || !std::filesystem::is_regular_file(file, error)) {
            continue;
        }
#if defined(_WIN32)
        const std::wstring path = ::galaxy::windows::library_path(file.wstring());
        const LockedFile held(path.c_str());  // no other program writes to it between the look and the load
        void* const library = held.held() && nrd_library_is_pinned(file)
                                  ? reinterpret_cast<void*>(LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32))
                                  : nullptr;  // what it imports comes from the system alone
#else
        void* const library = nrd_library_is_pinned(file) ? dlopen(file.c_str(), RTLD_NOW | RTLD_LOCAL) : nullptr;
#endif
        std::fprintf(stderr, "[nrd] the denoiser's plug-in in %s %s\n", ::galaxy::path_text(folder).c_str(),
                     library != nullptr ? "is loaded" : "is not the one this Nebula knows, or does not load: not used");
        if (library != nullptr) {
            return library;
        }
    }
    return nullptr;
}

template <typename Function>
bool take(void* library, const char* name, Function& out) {
#if defined(_WIN32)
    out = reinterpret_cast<Function>(GetProcAddress(static_cast<HMODULE>(library), name));
#else
    out = reinterpret_cast<Function>(dlsym(library, name));
#endif
    return out != nullptr;
}

}  // namespace

const NrdLibrary* nrd_library() {
    if (std::exchange(g_tried, true)) {
        return g_library;
    }
    void* const library = open_library();
    if (library == nullptr) {
        return nullptr;
    }
    NrdLibrary& l = g_loaded;
    if (!take(library, "nebula_nrd_abi_version", l.abi_version) || l.abi_version() != NEBULA_NRD_ABI_VERSION) {
        std::fprintf(stderr, "[nrd] the plug-in is of another version: not used\n");
        return nullptr;
    }
    if (!take(library, "nebula_nrd_create", l.create) || !take(library, "nebula_nrd_destroy", l.destroy) ||
        !take(library, "nebula_nrd_get_desc", l.get_desc) || !take(library, "nebula_nrd_set_common", l.set_common) ||
        !take(library, "nebula_nrd_set_reblur", l.set_reblur) || !take(library, "nebula_nrd_set_sigma", l.set_sigma) ||
        !take(library, "nebula_nrd_get_dispatches", l.get_dispatches) || !take(library, "nebula_nrd_get_metal_library", l.get_metal_library)) {
        std::fprintf(stderr, "[nrd] the plug-in lacks a function: not used\n");
        return nullptr;
    }
    g_library = &g_loaded;
    return g_library;
}

void use_nrd_library(const NrdLibrary* library) noexcept {
    g_tried = true;
    g_library = library;
}

ProgramCode nrd_program_code(const NrdLibrary& library, const NebulaNrdDesc& desc, const NebulaNrdPipeline& pipeline) {
    ProgramCode code;
    code.name = pipeline.name;
    code.reads = pipeline.reads;
    code.writes = pipeline.writes;
    code.group_x = pipeline.group_x;
    code.group_y = pipeline.group_y;
    code.picture_space = desc.picture_space;
    code.other_space = desc.constants_sampler_space;
    const auto bytes = [](const void* at, std::uint64_t size) {
        return at != nullptr ? std::span<const std::uint8_t>(static_cast<const std::uint8_t*>(at), static_cast<std::size_t>(size))
                             : std::span<const std::uint8_t>{};
    };
#if defined(NEBULA_GPU_METAL)
    const void* library_bytes = nullptr;
    std::uint64_t library_size = 0u;
    if (library.get_metal_library(&library_bytes, &library_size) == NEBULA_NRD_OK) {
        code.bytes = bytes(library_bytes, library_size);
    }
    code.entry = pipeline.metal_function;
    code.read_at = desc.metal_read_texture;
    code.write_at = desc.metal_write_texture;
    code.constants_at = desc.metal_constants_buffer;
    code.sampler_at = desc.metal_sampler;
#elif defined(NEBULA_GPU_VULKAN)
    (void)library;
    code.bytes = bytes(pipeline.spirv.bytes, pipeline.spirv.size);
    code.entry = desc.entry_point;
    code.read_at = desc.read_register + desc.spirv_read_offset;
    code.write_at = desc.write_register + desc.spirv_write_offset;
    code.constants_at = desc.constants_register + desc.spirv_constants_offset;
    code.sampler_at = desc.sampler_register + desc.spirv_sampler_offset;
#else
    (void)library;
    code.bytes = bytes(pipeline.dxil.bytes, pipeline.dxil.size);
    code.entry = desc.entry_point;
    code.read_at = desc.read_register;
    code.write_at = desc.write_register;
    code.constants_at = desc.constants_register;
    code.sampler_at = desc.sampler_register;
#endif
    return code;
}

void nrd_programs_at_start() {
    static std::vector<ProgramCode> programs;  // what g_start_codes names
    const NrdLibrary* const library = nrd_library();
    if (library == nullptr || !programs.empty()) {
        return;
    }
    // A small instance of each mode says what the programs are. They stay: the descriptions are theirs.
    for (const std::uint32_t flags : {NEBULA_NRD_CHECKERBOARD, NEBULA_NRD_CHECKERBOARD | NEBULA_NRD_PERFORMANCE_MODE}) {
        NebulaNrdInstance* instance = nullptr;
        NebulaNrdDesc desc{};
        desc.struct_size = sizeof(desc);
        if (library->create(64u, 64u, flags, &instance) != NEBULA_NRD_OK || library->get_desc(instance, &desc) != NEBULA_NRD_OK) {
            std::fprintf(stderr, "[nrd] the plug-in names no programs\n");
            return;
        }
        for (std::uint32_t at = 0; at < desc.pipeline_count; ++at) {
            const NebulaNrdPipeline& pipeline = desc.pipelines[at];
            const std::string_view name = pipeline.name;
            const bool rare = name.find("validation") != std::string_view::npos || name.find("5x5") != std::string_view::npos;
            const bool known = std::any_of(programs.begin(), programs.end(), [name](const ProgramCode& other) { return name == other.name; });
            if (!rare && !known && programs.size() < kStartCodesMost) {
                programs.push_back(nrd_program_code(*library, desc, pipeline));
            }
        }
    }
    g_start_codes = programs;
}

bool nrd_image_format(std::uint32_t format, ImageFormat& out) noexcept {
    switch (format) {
    case NEBULA_NRD_FORMAT_R8_UNORM: out = ImageFormat::R8; return true;
    case NEBULA_NRD_FORMAT_RG8_UNORM: out = ImageFormat::Rg8; return true;
    case NEBULA_NRD_FORMAT_RGBA8_UNORM: out = ImageFormat::Rgba8; return true;
    case NEBULA_NRD_FORMAT_R16_UINT: out = ImageFormat::R16ui; return true;
    case NEBULA_NRD_FORMAT_R16_SFLOAT: out = ImageFormat::R16f; return true;
    case NEBULA_NRD_FORMAT_RG16_UNORM: out = ImageFormat::Rg16; return true;
    case NEBULA_NRD_FORMAT_RG16_SFLOAT: out = ImageFormat::Rg16f; return true;
    case NEBULA_NRD_FORMAT_RGBA16_UNORM: out = ImageFormat::Rgba16; return true;
    case NEBULA_NRD_FORMAT_RGBA16_SFLOAT: out = ImageFormat::Rgba16f; return true;
    case NEBULA_NRD_FORMAT_R32_UINT: out = ImageFormat::R32ui; return true;
    case NEBULA_NRD_FORMAT_R32_SFLOAT: out = ImageFormat::R32f; return true;
    case NEBULA_NRD_FORMAT_RG32_UINT: out = ImageFormat::Rg32ui; return true;
    case NEBULA_NRD_FORMAT_RG32_SFLOAT: out = ImageFormat::Rg32f; return true;
    case NEBULA_NRD_FORMAT_RGBA32_UINT: out = ImageFormat::Rgba32ui; return true;
    case NEBULA_NRD_FORMAT_RGBA32_SFLOAT: out = ImageFormat::Rgba32f; return true;
    case NEBULA_NRD_FORMAT_R10G10B10A2_UNORM: out = ImageFormat::Rgb10a2; return true;
    case NEBULA_NRD_FORMAT_R11G11B10_SFLOAT: out = ImageFormat::R11g11b10f; return true;
    default: return false;  // (none of the plug-in's pictures has another)
    }
}

}  // namespace galaxy::render::rt
