// SPDX-License-Identifier: GPL-3.0-only
#include "galaxy/render/gpu_texture_backend.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <new>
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
    null_texture_.reset();
    upload_list_ = nullptr;
    device_ = nullptr;
}

void TextureBackend::write_view(std::uint32_t index, d3d11::Texture* texture, unsigned) {
    ++d3d11::Context::get().diag.views_written;
    ensure_view(index);
    views_[index] = texture != nullptr ? texture->view.Get() : nullptr;
}

void TextureBackend::ensure_view(std::uint32_t index) {
    if (index >= views_.size()) {
        views_.resize(static_cast<std::size_t>(index) + 1u, nullptr);
    }
}

void TextureBackend::release_view(std::uint32_t index) {
    ++d3d11::Context::get().diag.views_released;
    if (index < views_.size()) {
        views_[index] = nullptr;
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
    adopt_texture(made);
    allocation_bytes = made.allocation_bytes;
    return std::move(made.texture);
}

TextureBackend::MadeTexture TextureBackend::make_texture(std::uint32_t width, std::uint32_t height, unsigned levels,
                                                         TexelFormat format, bool, const Levels* fill) const {
    const DXGI_FORMAT dxgi = format == TexelFormat::Bc1 ? DXGI_FORMAT_BC1_UNORM : DXGI_FORMAT_R8G8B8A8_UNORM;
    MadeTexture made;
    // R8 and Rg8 are widened to four channels as record_upload writes them, so those are not made with their levels.
    const bool fills = fill != nullptr && fill->staging != nullptr && fill->staging->cpu_base != nullptr && levels != 0u &&
                       format != TexelFormat::R8 && format != TexelFormat::Rg8;
    std::vector<D3D11_SUBRESOURCE_DATA> initial;
    if (fills) {
        initial.resize(levels);
        for (unsigned l = 0; l < levels; ++l) {
            initial[l].pSysMem = fill->staging->cpu_base + fill->offset + fill->offsets[l];
            initial[l].SysMemPitch = fill->pitches[l];
        }
    }
    std::shared_ptr<d3d11::Texture> texture = d3d11::Context::get().create_texture(
        width, height, levels, dxgi, D3D11_BIND_SHADER_RESOURCE, "store texture", 1u, fills ? initial.data() : nullptr);
    if (texture == nullptr) {
        return made;
    }
    texture->widened = format == TexelFormat::R8 ? 1u : format == TexelFormat::Rg8 ? 2u : 0u;
    {
        d3d11::Context::Diagnostics& diagnostics = d3d11::Context::get().diag;
        ++diagnostics.textures_made;
        diagnostics.textures_filled += fills ? 1u : 0u;
        static int said = 0;
        if (said++ < 80) {
            std::cout << "[tex] made " << width << 'x' << height << " levels=" << levels << (format == TexelFormat::Bc1 ? " bc1" : " rgba8")
                      << (texture->widened != 0u ? " widened" : "") << (fills ? " filled" : " empty") << '\n';
        }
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
    if (texture == nullptr || texture->format != DXGI_FORMAT_R8G8B8A8_UNORM || texture->widened != 0u ||
        texture->target != nullptr) {
        return false;
    }
    width = texture->width;
    height = texture->height;
    levels = texture->levels;
    return true;
}

namespace {

// Diagnostic (NEBULA_D3D11_VERIFY_TEXTURES=1): reads a just-uploaded level of `texture` back and compares it with the bytes that
// were uploaded; says what differs. Slow (it waits for the GPU).
void verify_texture_level(d3d11::Texture* texture, unsigned level, std::uint32_t w, std::uint32_t h, bool blocks,
                          const std::uint8_t* source, std::uint32_t pitch) {
    static int checked = 0, bad = 0, said = 0;
    if (checked >= 400) {
        return;
    }
    d3d11::Context& context = d3d11::Context::get();
    D3D11_TEXTURE2D_DESC desc{};
    texture->texture->GetDesc(&desc);
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0u;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    desc.MiscFlags = 0u;
    d3d11::ComPtr<ID3D11Texture2D> staging;
    if (FAILED(context.device()->CreateTexture2D(&desc, nullptr, &staging))) {
        return;
    }
    context.immediate()->CopyResource(staging.Get(), texture->texture.Get());
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(context.immediate()->Map(staging.Get(), D3D11CalcSubresource(level, 0u, desc.MipLevels), D3D11_MAP_READ, 0u, &mapped))) {
        return;
    }
    const std::uint32_t row_bytes = blocks ? ((w + 3u) / 4u) * 8u : w * 4u;
    const std::uint32_t rows = blocks ? (h + 3u) / 4u : h;
    std::uint64_t different = 0u;
    std::uint32_t first_row = 0u, first_byte = 0u;
    const auto* video = static_cast<const std::uint8_t*>(mapped.pData);
    for (std::uint32_t y = 0; y < rows; ++y) {
        const std::uint8_t* a = video + static_cast<std::size_t>(y) * mapped.RowPitch;
        const std::uint8_t* b = source + static_cast<std::size_t>(y) * pitch;
        for (std::uint32_t x = 0; x < row_bytes; ++x) {
            if (a[x] != b[x]) {
                if (different == 0u) {
                    first_row = y;
                    first_byte = x;
                }
                ++different;
            }
        }
    }
    ++checked;
    if (different != 0u) {
        ++bad;
        if (said++ < 30) {
            const std::uint8_t* a = video + static_cast<std::size_t>(first_row) * mapped.RowPitch + first_byte;
            const std::uint8_t* b = source + static_cast<std::size_t>(first_row) * pitch + first_byte;
            std::printf("[verify-tex] %ux%u level %u %s: %llu of %llu bytes differ, first at row %u byte %u video=%02x%02x%02x%02x source=%02x%02x%02x%02x\n", w, h,
                        level, blocks ? "bc1" : "rgba8", static_cast<unsigned long long>(different),
                        static_cast<unsigned long long>(row_bytes) * rows, first_row, first_byte, a[0], a[1], a[2], a[3], b[0], b[1], b[2], b[3]);
        }
    }
    context.immediate()->Unmap(staging.Get(), D3D11CalcSubresource(level, 0u, desc.MipLevels));
    if (checked % 50 == 0) {
        std::printf("[verify-tex] %d of %d level uploads differed\n", bad, checked);
    }
}

}  // namespace

void TextureBackend::record_upload(d3d11::Texture* texture, bool, const UploadChunk& staging, std::uint64_t offset,
                                   std::uint32_t width, std::uint32_t height, unsigned levels, const std::uint64_t* offsets,
                                   const std::uint32_t* pitches) {
    if (texture == nullptr || upload_list_ == nullptr || staging.cpu_base == nullptr) {
        return;
    }
    const bool blocks = texture->format == DXGI_FORMAT_BC1_UNORM;
    std::vector<std::uint32_t> wide;
    for (unsigned level = 0; level < levels; ++level) {
        const std::uint32_t w = std::max(1u, width >> level);
        const std::uint32_t h = std::max(1u, height >> level);
        const std::uint8_t* source = staging.cpu_base + offset + offsets[level];
        std::uint32_t pitch = pitches[level];
        if (texture->widened != 0u) {
            // One or two channels to four, as the other renderers' views read them: rrrr, rrrg.
            wide.resize(static_cast<std::size_t>(w) * h);
            const unsigned step = texture->widened;
            for (std::uint32_t y = 0; y < h; ++y) {
                const std::uint8_t* row = source + static_cast<std::size_t>(y) * pitch;
                std::uint32_t* out = wide.data() + static_cast<std::size_t>(y) * w;
                for (std::uint32_t x = 0; x < w; ++x) {
                    const std::uint32_t r = row[x * step];
                    const std::uint32_t a = step == 2u ? row[x * 2u + 1u] : r;
                    out[x] = r | (r << 8u) | (r << 16u) | (a << 24u);
                }
            }
            source = reinterpret_cast<const std::uint8_t*>(wide.data());
            pitch = w * 4u;
        }
        const std::uint32_t rows = blocks ? (h + 3u) / 4u : h;
        upload_list_->UpdateSubresource(texture->texture.Get(), level, nullptr, source, pitch, pitch * rows);
        static const bool verify = GetEnvironmentVariableA("NEBULA_D3D11_VERIFY_TEXTURES", nullptr, 0u) != 0u;
        if (verify) {
            verify_texture_level(texture, level, w, h, blocks, source, pitch);
        }
    }
}

}  // namespace galaxy::render
