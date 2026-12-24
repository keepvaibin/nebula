// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// The tracer's passes' set on Vulkan (rt_vk_backend.cpp): every binding of set 0 but the fixed sampler, in one order.
// The set layout is made from it, the update template that fills a pass's set in one call follows it, and a dispatch
// writes each slot at its place in it. Registers as compile_rt_shaders.py places them (rt_bindings.hlsli): t at its
// number, u at 200 up, b at 300 up, s at 100 up.

#include "galaxy/render/rt/rt_backend.h"

#include <volk.h>

#include <array>
#include <cstdint>

namespace galaxy::render::rt::vk_pass {

inline constexpr std::uint32_t kMeshBinding = 1u + kPassBuffers + kPassTextures + kPassReads;  // t21 up
inline constexpr std::uint32_t kSamplerBinding = 100u;                                         // s0
inline constexpr std::uint32_t kImageBinding = 200u;                                           // u0 up
inline constexpr std::uint32_t kCountersBinding = kImageBinding + kPassWrites;                 // u8
inline constexpr std::uint32_t kWriteBufferBinding = kCountersBinding + 1u;                    // u9
inline constexpr std::uint32_t kConstantsBinding = 300u, kPassConstantsBinding = 301u;         // b0, b1
// The SHaRC cache: t30 and t31 keep their numbers, u10 and u11 sit at 200 + 10 and 200 + 11.
inline constexpr std::uint32_t kSharcBindings[4] = {kSharcHashReadRegister, kSharcDataReadRegister,
                                                    200u + kSharcHashWriteRegister, 200u + kSharcDataWriteRegister};
static_assert(kSharcBindings[2] > kWriteBufferBinding && kSharcBindings[3] < kConstantsBinding, "u10 and u11 follow u9 below b0's 300");

// Each slot's place: the scene (t0), the pass's buffers (t1 up), its textures, then the images it reads (sampled), the
// images it writes (u0 up), the counters (u8), the written buffer (u9), the two constant blocks, the mesh memory, the
// SHaRC cache, the sea's images (t32 up), the images it reads past the twelve (t36 up).
inline constexpr std::uint32_t kSlotScene = 0u;
inline constexpr std::uint32_t kSlotBuffers = kSlotScene + 1u;
inline constexpr std::uint32_t kSlotTextures = kSlotBuffers + kPassBuffers;
inline constexpr std::uint32_t kSlotReads = kSlotTextures + kPassTextures;
inline constexpr std::uint32_t kSlotWrites = kSlotReads + kPassReads;
inline constexpr std::uint32_t kSlotCounters = kSlotWrites + kPassWrites;
inline constexpr std::uint32_t kSlotWriteBuffer = kSlotCounters + 1u;
inline constexpr std::uint32_t kSlotConstants = kSlotWriteBuffer + 1u;
inline constexpr std::uint32_t kSlotPassConstants = kSlotConstants + 1u;
inline constexpr std::uint32_t kSlotMesh = kSlotPassConstants + 1u;
inline constexpr std::uint32_t kSlotSharc = kSlotMesh + kPassMeshBuffers;
inline constexpr std::uint32_t kSlotSea = kSlotSharc + 4u;
inline constexpr std::uint32_t kSlotMore = kSlotSea + kPassSea;
inline constexpr std::uint32_t kSlotCount = kSlotMore + kPassMore;

struct Slot {
    std::uint32_t binding = 0u;
    VkDescriptorType type = VK_DESCRIPTOR_TYPE_SAMPLER;
};

[[nodiscard]] constexpr std::array<Slot, kSlotCount> slots() noexcept {
    std::array<Slot, kSlotCount> table{};
    table[kSlotScene] = {0u, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR};
    for (std::uint32_t i = 0; i < kPassBuffers; ++i) {
        table[kSlotBuffers + i] = {1u + i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER};
    }
    for (std::uint32_t i = 0; i < kPassTextures + kPassReads; ++i) {  // the textures and the read images are adjacent
        table[kSlotTextures + i] = {1u + kPassBuffers + i, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE};
    }
    for (std::uint32_t i = 0; i < kPassWrites; ++i) {
        table[kSlotWrites + i] = {kImageBinding + i, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE};
    }
    table[kSlotCounters] = {kCountersBinding, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER};
    table[kSlotWriteBuffer] = {kWriteBufferBinding, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER};
    table[kSlotConstants] = {kConstantsBinding, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER};
    table[kSlotPassConstants] = {kPassConstantsBinding, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER};
    for (std::uint32_t i = 0; i < kPassMeshBuffers; ++i) {
        table[kSlotMesh + i] = {kMeshBinding + i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER};
    }
    for (std::uint32_t i = 0; i < 4u; ++i) {
        table[kSlotSharc + i] = {kSharcBindings[i], VK_DESCRIPTOR_TYPE_STORAGE_BUFFER};
    }
    for (std::uint32_t i = 0; i < kPassSea; ++i) {
        table[kSlotSea + i] = {kPassSeaRegister + i, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE};
    }
    for (std::uint32_t i = 0; i < kPassMore; ++i) {
        table[kSlotMore + i] = {kPassMoreRegister + i, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE};
    }
    return table;
}

// How many slots of a type a pass's set holds: the pools' sizes and the device's per-stage limits read it.
[[nodiscard]] constexpr std::uint32_t count_of(VkDescriptorType type) noexcept {
    std::uint32_t count = 0u;
    for (const Slot& slot : slots()) {
        count += slot.type == type ? 1u : 0u;
    }
    return count;
}

// One slot's descriptor as the update template reads it: a buffer's range, an image's view and layout, or the scene's
// handle, every slot the same size apart (the template's stride).
union Descriptor {
    VkDescriptorBufferInfo buffer;
    VkDescriptorImageInfo image;
    VkAccelerationStructureKHR scene;
};

// What a slot the pass leaves empty holds: a null descriptor of its type (the device has them: rt_caps.h empty_slots), as
// Direct3D 12's null views, which read zero. Left alone it would hold what an earlier set from the reset pool held.
[[nodiscard]] constexpr Descriptor empty(VkDescriptorType type) noexcept {
    Descriptor descriptor{};
    switch (type) {
    case VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR: descriptor.scene = VK_NULL_HANDLE; break;
    case VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE:
    case VK_DESCRIPTOR_TYPE_STORAGE_IMAGE: descriptor.image = {VK_NULL_HANDLE, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED}; break;
    default: descriptor.buffer = {VK_NULL_HANDLE, 0u, VK_WHOLE_SIZE}; break;
    }
    return descriptor;
}

// Every slot empty: a dispatch starts from this and writes what its pass binds.
[[nodiscard]] constexpr std::array<Descriptor, kSlotCount> empty_set() noexcept {
    std::array<Descriptor, kSlotCount> set{};
    const std::array<Slot, kSlotCount> table = slots();
    for (std::uint32_t i = 0; i < kSlotCount; ++i) {
        set[i] = empty(table[i].type);
    }
    return set;
}

// A pass's set from its binds: every slot empty, then each slot the pass binds at its place. The device's side comes
// through three lookups, so a test can give its own: `image(index, view, layout)` an image of the tracer's (false: none
// made), `own(buffer, info)` a buffer of the tracer's, whole (false: none), `resolve(view)` a range of the renderer's
// buffers; `counters` the counters' buffer (u8). An image a pass writes is in the general layout; one it reads as it lies.
template <class Image, class Own, class Resolve>
void fill(std::array<Descriptor, kSlotCount>& set, const PassBinds& binds, Image&& image, Own&& own, Resolve&& resolve,
          const VkDescriptorBufferInfo& counters) {
    static constexpr std::array<Descriptor, kSlotCount> kEmptySet = empty_set();
    set = kEmptySet;
    VkImageView view = VK_NULL_HANDLE;
    VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkDescriptorBufferInfo info{};
    if (binds.scene.handle != 0u) {
        set[kSlotScene].scene = reinterpret_cast<VkAccelerationStructureKHR>(binds.scene.handle);
    }
    for (std::uint32_t i = 0; i < kPassBuffers; ++i) {
        if (binds.buffers[i].at != 0u) {
            set[kSlotBuffers + i].buffer = resolve(binds.buffers[i]);
        }
    }
    for (std::uint32_t i = 0; i < kPassTextures; ++i) {
        if (binds.textures[i].texture != nullptr) {
            set[kSlotTextures + i].image = {VK_NULL_HANDLE, static_cast<VkImageView>(binds.textures[i].texture),
                                            static_cast<VkImageLayout>(binds.textures[i].format)};
        }
    }
    for (std::uint32_t i = 0; i < kPassSea; ++i) {
        if (binds.sea[i].texture != nullptr) {
            set[kSlotSea + i].image = {VK_NULL_HANDLE, static_cast<VkImageView>(binds.sea[i].texture), static_cast<VkImageLayout>(binds.sea[i].format)};
        }
    }
    for (std::uint32_t i = 0; i < kPassReadsAll; ++i) {
        if (image(binds.reads[i], view, layout)) {
            set[i < kPassReads ? kSlotReads + i : kSlotMore + i - kPassReads].image = {VK_NULL_HANDLE, view, layout};  // the general layout, or read-only once drawn from
        }
    }
    // u7 is the renderer's image where the pass names one (as on Direct3D 12, it takes writes[7]'s place).
    for (std::uint32_t i = 0; i < kPassWrites; ++i) {
        if ((i + 1u < kPassWrites || binds.write_texture.texture == nullptr) && image(binds.writes[i], view, layout)) {
            set[kSlotWrites + i].image = {VK_NULL_HANDLE, view, VK_IMAGE_LAYOUT_GENERAL};
        }
    }
    if (binds.write_texture.texture != nullptr) {
        set[kSlotWrites + kPassWrites - 1u].image = {VK_NULL_HANDLE, static_cast<VkImageView>(binds.write_texture.texture),
                                                     VK_IMAGE_LAYOUT_GENERAL};
    }
    if (binds.counters) {
        set[kSlotCounters].buffer = counters;
    }
    if (own(binds.write_buffer, info)) {
        set[kSlotWriteBuffer].buffer = info;
    }
    if (binds.constants.at != 0u) {
        set[kSlotConstants].buffer = resolve(binds.constants);
    }
    if (binds.pass_constants.at != 0u) {
        set[kSlotPassConstants].buffer = resolve(binds.pass_constants);
    }
    for (std::uint32_t i = 0; i < kPassMeshBuffers; ++i) {
        if (binds.mesh[i].at != 0u) {
            set[kSlotMesh + i].buffer = resolve(binds.mesh[i]);
        }
    }
    const std::uint32_t sharc[4] = {binds.sharc_hash_read, binds.sharc_data_read, binds.sharc_hash_write, binds.sharc_data_write};
    for (std::uint32_t i = 0; i < 4u; ++i) {
        if (own(sharc[i], info)) {
            set[kSlotSharc + i].buffer = info;
        }
    }
}

// The template's entries: slot i at i descriptors into the block dispatch fills.
[[nodiscard]] inline std::array<VkDescriptorUpdateTemplateEntry, kSlotCount> template_entries() noexcept {
    std::array<VkDescriptorUpdateTemplateEntry, kSlotCount> entries{};
    const std::array<Slot, kSlotCount> table = slots();
    for (std::uint32_t i = 0; i < kSlotCount; ++i) {
        entries[i].dstBinding = table[i].binding;
        entries[i].dstArrayElement = 0u;
        entries[i].descriptorCount = 1u;
        entries[i].descriptorType = table[i].type;
        entries[i].offset = std::size_t{i} * sizeof(Descriptor);
        entries[i].stride = sizeof(Descriptor);
    }
    return entries;
}

}  // namespace galaxy::render::rt::vk_pass

namespace galaxy::render::rt::vk_async {

// The async compute queue's submissions, in their order on its timeline: each waits for the one before it (`last`, its value;
// 0 for the first, which waits for nothing) and signals the next value. Nothing else orders two submissions on one queue, and
// a frame's water work takes the same FFT rows, mip counters and ripple state the one before it used (Backend::end_async).
struct Step {
    std::uint64_t wait = 0u, signal = 0u;
};
[[nodiscard]] constexpr Step chain(std::uint64_t last) noexcept {
    return {last, last + 1u};
}

// The command streams programs are recorded into, and for each whether a program wrote since its last memory dependency after
// programs. One flag a stream: a dependency recorded on the graphics queue (program_reads) orders nothing on the async queue,
// so it never clears the async stream's flag, and the async stream's writes never stand in for the graphics stream's.
enum class Stream : std::uint8_t { Graphics = 0u, Async = 1u };

class Written {
public:
    // A new async submission: its commands start with nothing of their own written (the wait on the submission before orders
    // them after that one's writes, chain()).
    void begin_async() noexcept { written_[static_cast<std::size_t>(Stream::Async)] = false; }
    void use(Stream s) noexcept { now_ = s; }
    [[nodiscard]] Stream now() const noexcept { return now_; }
    // Before a dispatch in the stream being recorded: whether it needs the memory dependency after what programs wrote there,
    // which the caller then records.
    [[nodiscard]] bool before_dispatch() noexcept {
        const bool needed = written_[at()];
        written_[at()] = false;
        return needed;
    }
    void after_dispatch(bool wrote) noexcept { written_[at()] = written_[at()] || wrote; }
    // A dependency after programs recorded in the stream being recorded.
    void depended() noexcept { written_[at()] = false; }
    [[nodiscard]] bool written(Stream s) const noexcept { return written_[static_cast<std::size_t>(s)]; }

private:
    [[nodiscard]] std::size_t at() const noexcept { return static_cast<std::size_t>(now_); }
    std::array<bool, 2> written_{};
    Stream now_ = Stream::Graphics;
};

}  // namespace galaxy::render::rt::vk_async
