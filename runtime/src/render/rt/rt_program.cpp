// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The checks every back end makes of a program's layout and of its images before it asks its API for them
// (rt_backend.h, "Programs of their own layout").
#include "galaxy/render/rt/rt_backend.h"

#include <algorithm>
#include <bit>

namespace galaxy::render::rt {

namespace {

// The register class a binding takes: t, u, b or s (compile_rt_shaders.py shifts each by its own amount on Vulkan).
enum class RegisterClass : std::uint8_t { T, U, B, S, None };

[[nodiscard]] RegisterClass class_of(ProgramBind kind) noexcept {
    switch (kind) {
    case ProgramBind::Constants: return RegisterClass::B;
    case ProgramBind::Texture:
    case ProgramBind::Buffer: return RegisterClass::T;
    case ProgramBind::RwTexture:
    case ProgramBind::RwBuffer: return RegisterClass::U;
    case ProgramBind::Sampler: return RegisterClass::S;
    }
    return RegisterClass::None;
}

}  // namespace

std::string_view program_layout_fault(std::span<const ProgramBinding> layout) noexcept {
    if (layout.empty()) {
        return "no bindings";
    }
    if (layout.size() > kProgramBindingsMost) {
        return "more bindings than a program takes";
    }
    for (std::size_t i = 0; i < layout.size(); ++i) {
        const ProgramBinding& b = layout[i];
        const RegisterClass cls = class_of(b.kind);
        if (cls == RegisterClass::None) {
            return "a binding of no known kind";
        }
        if (b.space >= kProgramSpaces) {
            return "a register space past the programs' spaces";
        }
        if (b.count == 0u || b.count > kProgramMipsMost || (b.count > 1u && b.kind != ProgramBind::RwTexture)) {
            return "a count that is not one, nor a read-write texture's mip array";
        }
        const bool texture = b.kind == ProgramBind::Texture || b.kind == ProgramBind::RwTexture;
        if (texture != (b.dim != ProgramDim::None)) {
            return texture ? "a texture without its dimension" : "a dimension on a binding that is no texture";
        }
        if (b.kind == ProgramBind::RwTexture && b.dim == ProgramDim::Cube) {
            return "a cube written (a program writes 2D, array or volume images)";
        }
        if ((b.kind == ProgramBind::Sampler) != (b.sampler != ProgramSampler::None)) {
            return b.kind == ProgramBind::Sampler ? "a sampler without its filter" : "a filter on a binding that is no sampler";
        }
        if (b.stride != 0u && b.kind != ProgramBind::Buffer && b.kind != ProgramBind::RwBuffer) {
            return "an element size on a binding that is no buffer";
        }
        if (b.stride % 4u != 0u) {
            return "a buffer's element size that is not whole 32-bit words";
        }
        // Registers b.reg .. b.reg + count - 1 in its class and space, met by no other binding's.
        for (std::size_t j = 0; j < i; ++j) {
            const ProgramBinding& o = layout[j];
            if (class_of(o.kind) == cls && o.space == b.space && b.reg < o.reg + o.count && o.reg < b.reg + b.count) {
                return "a register taken twice";
            }
        }
        if (b.reg + b.count > 100u) {
            return "a register past its class's 100 (the next class's Vulkan shift)";
        }
    }
    return {};
}

std::string_view program_image_fault(const ProgramImageDesc& desc) noexcept {
    if (desc.width == 0u || desc.height == 0u) {
        return "no size";
    }
    switch (desc.dim) {
    case ProgramDim::Tex2D:
        if (desc.layers != 1u || desc.depth != 1u) {
            return "a 2D image with layers or slices";
        }
        break;
    case ProgramDim::Tex2DArray:
        if (desc.layers == 0u || desc.layers > 2048u || desc.depth != 1u) {
            return "an array without layers (1 to 2048), or with slices";
        }
        break;
    case ProgramDim::Cube:
        if (desc.layers != 6u || desc.depth != 1u || desc.width != desc.height) {
            return "a cube that is not six square layers";
        }
        break;
    case ProgramDim::Tex3D:
        if (desc.depth == 0u || desc.depth > 2048u || desc.layers != 1u) {
            return "a volume without slices (1 to 2048), or with layers";
        }
        break;
    case ProgramDim::None: return "no dimension";
    }
    std::uint32_t largest = std::max(desc.width, desc.height);
    if (desc.dim == ProgramDim::Tex3D) {
        largest = std::max(largest, desc.depth);
    }
    const std::uint32_t chain = static_cast<std::uint32_t>(std::bit_width(largest));  // levels until 1 texel
    if (desc.mips == 0u || desc.mips > kProgramMipsMost || desc.mips > chain) {
        return "mips that are none, past the most, or past the size's own chain";
    }
    return {};
}

ProgramCheck program_check(std::span<const ProgramBinding> layout, const ProgramBinds& binds, const void* context, ProgramImageOf image_of,
                           ProgramBufferIs buffer_is) noexcept {
    ProgramCheck check;
    const auto refuse = [&check](std::size_t at, const char* why) {
        check.why = why;
        check.binding = static_cast<std::uint32_t>(at);
        return check;
    };
    if (layout.size() > kProgramBindingsMost) {
        return refuse(0u, "more bindings than a program takes");
    }
    // The mips each read-write binding writes, and no mip written twice.
    for (std::size_t i = 0; i < layout.size(); ++i) {
        const ProgramBinding& b = layout[i];
        const ProgramRef& r = binds.refs[i];
        if (r.kind == ProgramRef::Kind::None) {
            continue;
        }
        switch (b.kind) {
        case ProgramBind::Constants:
        case ProgramBind::Sampler: return refuse(i, "a reference on a constants or sampler binding");  // binds.constants; the layout's
        case ProgramBind::Buffer:
        case ProgramBind::RwBuffer:
            if (r.kind != ProgramRef::Kind::Buffer || !buffer_is(context, r.handle)) {
                return refuse(i, "no buffer of the back end's where a buffer is bound");
            }
            break;
        case ProgramBind::Texture:
            if (r.kind == ProgramRef::Kind::View) {
                if (r.view.texture == nullptr) {
                    return refuse(i, "an empty view");
                }
                break;
            }
            if (r.kind != ProgramRef::Kind::Image || r.layer != ProgramRef::kAllLayers) {
                return refuse(i, "a texture read given no image, or one layer of one");
            }
            if (const ProgramImageDesc* image = image_of(context, r.handle); image == nullptr || image->dim != b.dim || r.mip >= image->mips) {
                return refuse(i, "a texture read of no image, another dimension, or a mip past its own");
            }
            break;
        case ProgramBind::RwTexture: {
            if (r.kind == ProgramRef::Kind::View) {
                // A view of the renderer's (its target, already in write use: the renderer's to put there and back), one
                // whole image, mip 0: nothing here tracks it.
                if (r.view.texture == nullptr || b.count != 1u || r.mip != 0u || r.layer != ProgramRef::kAllLayers) {
                    return refuse(i, "a write of an empty view, or of a mip, layer or array of a renderer's view");
                }
                break;
            }
            const ProgramImageDesc* image = r.kind == ProgramRef::Kind::Image ? image_of(context, r.handle) : nullptr;
            if (image == nullptr || r.mip >= image->mips) {
                return refuse(i, "a texture write of no image, or a mip past its own");
            }
            if (r.layer != ProgramRef::kAllLayers ? b.dim != ProgramDim::Tex2D || image->dim != ProgramDim::Tex2DArray ||
                                                        r.layer >= image->layers || b.count != 1u
                                                  : image->dim != b.dim) {
                return refuse(i, "a texture write of another dimension, or a layer of what is no 2D array");
            }
            const std::uint32_t end = std::min(r.mip + b.count, image->mips);  // mips <= kProgramMipsMost (16)
            const std::uint32_t mask = ((1u << end) - 1u) & ~((1u << r.mip) - 1u);
            for (std::size_t j = 0; j < i; ++j) {
                if (layout[j].kind == ProgramBind::RwTexture && binds.refs[j].kind == ProgramRef::Kind::Image &&
                    binds.refs[j].handle == r.handle && (check.written[j] & mask) != 0u) {
                    return refuse(i, "a mip written by two bindings");
                }
            }
            check.written[i] = mask;
            break;
        }
        }
    }
    // A texture reads from its mip to the first mip written here; its own mip written is refused.
    for (std::size_t i = 0; i < layout.size(); ++i) {
        const ProgramRef& r = binds.refs[i];
        if (layout[i].kind != ProgramBind::Texture || r.kind != ProgramRef::Kind::Image) {
            continue;
        }
        std::uint32_t written = 0u;
        for (std::size_t j = 0; j < layout.size(); ++j) {
            if (layout[j].kind == ProgramBind::RwTexture && binds.refs[j].kind == ProgramRef::Kind::Image && binds.refs[j].handle == r.handle) {
                written |= check.written[j];
            }
        }
        const std::uint32_t mips = image_of(context, r.handle)->mips;
        std::uint32_t end = r.mip;
        while (end < mips && (written & (1u << end)) == 0u) {
            ++end;
        }
        if (end == r.mip) {
            return refuse(i, "a mip both read and written");
        }
        check.read_end[i] = end;
    }
    check.ok = true;
    return check;
}

std::string_view program_code_fault(const ProgramCode& code) noexcept {
    if (code.name == nullptr || code.name[0] == '\0' || code.entry == nullptr || code.entry[0] == '\0') {
        return "no name";
    }
    if (code.bytes.empty()) {
        return "no code for this renderer";
    }
    if (code.writes == 0u || code.writes > kCodeWritesMost || code.reads > kCodeReadsMost) {
        return "more images than a program from outside may have, or none written";
    }
    if (code.group_x == 0u || code.group_y == 0u) {
        return "a group without threads";
    }
    return {};
}

}  // namespace galaxy::render::rt
