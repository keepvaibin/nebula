// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#include "galaxy/render/gpu_texture_backend.h"
#include "galaxy/render/gpu_memory_error.h"

#include <algorithm>
#include <cstring>
#include <new>
#include <string>
#include <vector>

namespace galaxy::render {

bool TextureBackend::initialize(gpu::Device* device, std::uint32_t view_capacity) {
    device_ = device;
    views_.clear();
    views_.reserve(view_capacity);
    null_texture_ = d3d11::Context::get().create_texture(1u, 1u, 1u, DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_BIND_SHADER_RESOURCE,
                                                        "null texture");
    if (null_texture_ == nullptr) {
        return false;
    }
    const std::uint32_t black = 0u;
    d3d11::Context::get().immediate()->UpdateSubresource(null_texture_->texture.Get(), 0u, nullptr, &black, 4u, 4u);
    return true;
}

void TextureBackend::shutdown() {
    views_.clear();
    forms_.clear();
    null_texture_.reset();
    upload_list_ = nullptr;
    device_ = nullptr;
}

void TextureBackend::write_view(std::uint32_t index, d3d11::Texture* texture, unsigned, std::uint8_t form) {
    ensure_view(index);
    views_[index] = texture != nullptr ? texture->view.Get() : nullptr;
    const DXGI_FORMAT format = texture != nullptr ? texture->format : DXGI_FORMAT_UNKNOWN;
    forms_[index] = form != 0u                           ? form
                    : format == DXGI_FORMAT_R8_UNORM     ? kViewFormRed
                    : format == DXGI_FORMAT_R8G8_UNORM   ? kViewFormRedGreen
                                                         : 0u;
}

void TextureBackend::ensure_view(std::uint32_t index) {
    if (index >= views_.size()) {
        views_.resize(static_cast<std::size_t>(index) + 1u, nullptr);
        forms_.resize(views_.size(), 0u);
    }
}

void TextureBackend::release_view(std::uint32_t index) {
    if (index < views_.size()) {
        views_[index] = nullptr;
        forms_[index] = 0u;
    }
}

TextureBackend::UploadChunk TextureBackend::create_upload_chunk(std::uint64_t size) {
    UploadChunk chunk;
    chunk.resource = std::shared_ptr<std::uint8_t[]>(new (std::nothrow) std::uint8_t[size]);
    if (chunk.resource != nullptr) {
        chunk.cpu_base = chunk.resource.get();
        chunk.size = size;
    }
    return chunk;
}

void TextureBackend::release_upload_chunk(UploadChunk& chunk) noexcept {
    chunk = UploadChunk{};
}

gpu::TextureRef TextureBackend::create_texture(std::uint32_t width, std::uint32_t height, unsigned levels,
                                               std::uint64_t& allocation_bytes, TexelFormat format, bool writable) {
    MadeTexture made = make_texture(width, height, levels, format, writable);
    if (made.texture == nullptr) {
        // 2D: never a null texture in the store (its view and draws would read nothing).
        if (made.no_memory) {
            throw gpu::OutOfVideoMemory("out of memory: the device refused a " + std::to_string(width) + "x" +
                                        std::to_string(height) + " texture (E_OUTOFMEMORY)");
        }
        throw std::runtime_error("[TextureStore] create default texture failed");
    }
    adopt_texture(made);
    allocation_bytes = made.allocation_bytes;
    return std::move(made.texture);
}

TextureBackend::MadeTexture TextureBackend::make_texture(std::uint32_t width, std::uint32_t height, unsigned levels,
                                                         TexelFormat format, bool, const Levels* fill) const {
    // One and two channels as they are staged, read as rrrr and rrrg through the view's form (write_view).
    const DXGI_FORMAT dxgi = format == TexelFormat::Bc1   ? DXGI_FORMAT_BC1_UNORM
                             : format == TexelFormat::Bc7 ? DXGI_FORMAT_BC7_UNORM
                             : format == TexelFormat::R8  ? DXGI_FORMAT_R8_UNORM
                             : format == TexelFormat::Rg8 ? DXGI_FORMAT_R8G8_UNORM
                             : format == TexelFormat::R16 ? DXGI_FORMAT_R16_UNORM
                                                          : DXGI_FORMAT_R8G8B8A8_UNORM;
    MadeTexture made;
    const bool fills = fill != nullptr && fill->staging != nullptr && fill->staging->cpu_base != nullptr && levels != 0u;
    std::vector<D3D11_SUBRESOURCE_DATA> initial;
    if (fills) {
        initial.resize(levels);
        for (unsigned l = 0; l < levels; ++l) {
            initial[l].pSysMem = fill->staging->cpu_base + fill->offset + fill->offsets[l];
            initial[l].SysMemPitch = fill->pitches[l];
        }
    }
    std::shared_ptr<d3d11::Texture> texture = d3d11::Context::get().create_texture(
        width, height, levels, dxgi, D3D11_BIND_SHADER_RESOURCE, "store texture", 1u, fills ? initial.data() : nullptr,
        &made.no_memory);
    if (texture == nullptr) {
        return made;
    }
    made.allocation_bytes = texture->allocation_bytes;
    made.texture = std::move(texture);
    made.filled = fills;
    return made;
}

void TextureBackend::adopt_texture(const MadeTexture& made) noexcept {
    if (made.texture != nullptr) {
        stats_.placed += 1u;
    }
}

bool TextureBackend::poolable(d3d11::Texture* texture, std::uint32_t& width, std::uint32_t& height, std::uint32_t& levels) {
    if (texture == nullptr || texture->format != DXGI_FORMAT_R8G8B8A8_UNORM || texture->target != nullptr) {
        return false;
    }
    width = texture->width;
    height = texture->height;
    levels = texture->levels;
    return true;
}

void TextureBackend::record_upload(d3d11::Texture* texture, bool, const UploadChunk& staging, std::uint64_t offset,
                                   std::uint32_t, std::uint32_t height, unsigned levels, const std::uint64_t* offsets,
                                   const std::uint32_t* pitches) {
    if (texture == nullptr || upload_list_ == nullptr || staging.cpu_base == nullptr) {
        return;
    }
    const bool blocks = texture->format == DXGI_FORMAT_BC1_UNORM;
    for (unsigned level = 0; level < levels; ++level) {
        const std::uint32_t h = std::max(1u, height >> level);
        const std::uint8_t* source = staging.cpu_base + offset + offsets[level];
        const std::uint32_t pitch = pitches[level];
        const std::uint32_t rows = blocks ? (h + 3u) / 4u : h;
        upload_list_->UpdateSubresource(texture->texture.Get(), level, nullptr, source, pitch, pitch * rows);
    }
}

}  // namespace galaxy::render
