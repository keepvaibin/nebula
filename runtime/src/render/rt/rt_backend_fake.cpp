// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#include "render/rt/rt_backend_fake.h"

#include "galaxy/render/rt/rt_active.h"
#include "galaxy/render/rt/rt_backend.h"

#include <algorithm>
#include <cstdint>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace galaxy::render::rt {

namespace {

fake::Log g_log;

}  // namespace

fake::Log& fake::log() noexcept { return g_log; }

void fake::reset_log() noexcept { g_log = fake::Log{}; }

fake::ScopedRtOn::ScopedRtOn() : caps_(rt_caps()), wanted_(rt_wanted()) {
    RtCaps on;
    on.ray_queries = on.acceleration_structures = on.bindless = on.shaders = on.enabled = true;
    set_rt_caps(on);
    set_rt_wanted(true);
}

fake::ScopedRtOn::~ScopedRtOn() {
    set_rt_caps(caps_);
    set_rt_wanted(wanted_);
}

std::uint64_t fake::structure_bytes(std::uint32_t triangles) noexcept { return std::uint64_t{triangles} * 64u + 1000u; }

std::uint64_t fake::compacted_bytes(std::uint64_t bytes) noexcept { return bytes * 2u / 5u; }

std::uint64_t fake::scene_bytes(std::uint32_t instances) noexcept { return std::uint64_t{instances} * 100u + 1000u; }

bool shaders_load(gpu::Device*) { return true; }

struct Backend::State {
    std::vector<std::uint64_t> pages;                  // bytes, 0: freed
    std::unordered_set<std::uint64_t> alive;           // structure names
    std::unordered_set<std::uint64_t> finished;        // of them, built before a barrier
    std::unordered_set<std::uint64_t> building;        // built since the last barrier
    std::vector<std::pair<std::uint64_t, std::uint64_t>> scratch;  // (page << 48 | offset, size) since the last barrier
    std::uint64_t answers[kFramesInFlight][kSizeSlots]{};
    unsigned frame_slot = 0u;
    // The stand-in's timestamps (fake::Log::tick_ms): each stretch's two and the async submission's, a frame slot.
    std::uint64_t marks[kFramesInFlight][kTimedStretches][2]{};
    bool timed[kFramesInFlight][kTimedStretches]{};
    std::uint64_t async_marks[kFramesInFlight][kAsyncLanes][2]{};
    bool async_timed[kFramesInFlight][kAsyncLanes]{};
    unsigned async_slot = 0u, async_lane = 0u;
    // Who has an image or a buffer (kBufferKey) now: written by the graphics queue since its commands were last sent; read or written by the
    // walk's async passes since the last wait for them. The images in a use of the raster's, and those whose change was begun ahead (for a write).
    static constexpr std::uint32_t kBufferKey = 0x80000000u;
    std::unordered_set<std::uint32_t> graphics_wrote, async_read, async_wrote, raster_use;
    std::unordered_map<std::uint32_t, bool> begun;
    const void* graphics_commands = nullptr;
    std::uint32_t sends_met = 0u;
    void queue_touch(std::uint32_t key, bool write) {
        if (std::exchange(sends_met, g_log.sends) != g_log.sends) {
            graphics_wrote.clear();
        }
        if (async_recording) {
            g_log.async_races += graphics_wrote.contains(key) ? 1u : 0u;
            g_log.faults += graphics_wrote.contains(key) ? 1u : 0u;
            (write ? async_wrote : async_read).insert(key);
            return;
        }
        const bool races = async_wrote.contains(key) || (write && async_read.contains(key));
        g_log.async_races += races ? 1u : 0u;
        g_log.faults += races ? 1u : 0u;
        if (write) {
            graphics_wrote.insert(key);
        }
    }
    // An image comes to the use a pass has for it, as rt_backend_d3d12.cpp State::take: a change begun ahead ends.
    void take(std::uint32_t image, bool write) {
        if (const auto at = begun.find(image); at != begun.end()) {
            ++(at->second == write ? g_log.ahead_met : g_log.ahead_missed);
            begun.erase(at);
        }
        if (raster_use.erase(image) != 0u && async_recording) {
            ++g_log.async_raster_uses;
            ++g_log.faults;
        }
    }
    [[nodiscard]] static std::uint64_t now() noexcept {
        return std::uint64_t{g_log.passes} * 2u + g_log.async_submits + g_log.marks_written;
    }
    // A begin without descriptors leaves the passes none: Direct3D 12 records no pass then (rt_backend_d3d12.cpp
    // dispatch). True until the first begin, for a test that dispatches alone.
    bool descriptors = true;
    bool recording = false;      // between a begin and its end
    std::vector<bool> read_use;  // a tracer buffer's use: read (buffer_for(true)) or written (the start)
    std::vector<bool> alive_buffers;
    // Placed images: each one's heap and byte range, and whether its memory is its own now (made over memory no other
    // image of the heap shares, or begun by alias since the last image over its bytes was).
    struct Placed {
        std::uint32_t heap = kNoHeap;
        std::uint64_t offset = 0u, bytes = 0u;
        bool valid = false;
    };
    std::vector<std::uint64_t> heaps;  // bytes, 0: freed
    std::unordered_map<std::uint32_t, Placed> placed;  // by image
    std::uint64_t async_value = 0u;
    bool async_open = false;
    bool async_recording = false;  // the commands begun last are the async queue's
    // Programs (make_program): each one's name and layout; program images: each one's description, alive or not.
    std::vector<std::string> program_names;
    std::vector<std::vector<ProgramBinding>> program_layouts;
    std::vector<ProgramImageDesc> program_images;
    std::vector<ProgramCode> codes;  // the programs from outside (make_program_bytecode)
    std::vector<bool> program_image_alive;
    [[nodiscard]] bool overlap(const Placed& a, const Placed& b) const noexcept {
        return a.heap == b.heap && a.offset < b.offset + b.bytes && b.offset < a.offset + a.bytes;
    }
    // A pass touches `image`: a placed image whose memory another image took since it was begun is a fault.
    void touch(std::uint32_t image) const noexcept {
        const auto at = placed.find(image);
        if (at != placed.end() && !at->second.valid) {
            ++g_log.faults;
            ++g_log.alias_faults;
        }
    }
};

Backend::Backend() = default;

Backend::~Backend() { stop(); }

bool Backend::started() const noexcept { return state_ != nullptr; }
bool Backend::failed() const noexcept { return false; }
bool Backend::poll() noexcept { return started(); }  // (its start makes everything at once)
void rt_release_left() noexcept {}
void Backend::wait() noexcept {}
std::uint32_t Backend::make_every_pass() {
    // Its start makes every pass at once: none is missing once started; without a start every pass of the table is
    // (the micromaps' pass is never the fake's).
    std::uint32_t missing = 0u;
    for (unsigned index = 0; index < static_cast<unsigned>(RtShader::Count); ++index) {
        missing += started() || index == static_cast<unsigned>(RtShader::Probe) || index == static_cast<unsigned>(RtShader::Omm) ? 0u : 1u;
    }
    return missing;
}

bool Backend::start(gpu::Device*, void*) {
    stop();
    if (!rt_start_allowed("fake")) {
        return false;  // as every back end: the setting is off or the device cannot trace, nothing is made
    }
    state_ = new State{};
    g_log = fake::Log{};
    note_backend_started();
    return true;
}

void Backend::stop() noexcept {
    if (state_ != nullptr) {
        note_backend_stopped();
    }
    delete state_;
    state_ = nullptr;
}

BuildSizes Backend::sizes(const TriangleInput& input, BuildKind) const {
    const std::uint32_t triangles = input.triangles();
    g_log.sizes_held += g_log.sizes_wait != 0u ? 1u : 0u;
    return {fake::structure_bytes(triangles), std::uint64_t{triangles} * 16u + 100u, std::uint64_t{triangles} * 4u + 100u};
}

std::uint32_t Backend::make_page(std::uint64_t bytes, bool scratch) {
    if (scratch ? g_log.refuse_scratch : g_log.refuse_pages) {
        g_log.refused_structures += scratch ? 0u : 1u;
        return ~0u;
    }
    state_->pages.push_back(bytes);
    ++g_log.pages;
    return static_cast<std::uint32_t>(state_->pages.size() - 1u);
}

void Backend::free_page(std::uint32_t page) noexcept {
    if (state_ != nullptr && page < state_->pages.size() && state_->pages[page] != 0u) {
        state_->pages[page] = 0u;
        --g_log.pages;
    }
}

Structure Backend::make_structure(const Range& range, bool) {
    if (g_log.refuse_triangles != 0u && range.size == (fake::structure_bytes(g_log.refuse_triangles) + kRangeAlign - 1u) / kRangeAlign * kRangeAlign) {
        ++g_log.refused_structures;
        return {};
    }
    Structure out;
    out.range = range;
    out.name = (std::uint64_t{range.page} + 1u) << 48u | range.offset;
    if (range.page >= state_->pages.size() || range.offset + range.size > state_->pages[range.page] || !state_->alive.insert(out.name).second) {
        ++g_log.faults;  // outside its page, or over a structure that is still there
    }
    ++g_log.structures;
    return out;
}

void Backend::free_structure(Structure& structure) noexcept {
    if (state_ != nullptr && structure.name != 0u) {
        g_log.faults += state_->alive.erase(structure.name) == 1u ? 0u : 1u;
        state_->finished.erase(structure.name);
        state_->building.erase(structure.name);
        --g_log.structures;
    }
    structure = Structure{};
}

void Backend::frame(unsigned) noexcept {
    if (state_ != nullptr) {  // the frame before is sent whole
        state_->graphics_wrote.clear();
        state_->async_read.clear();
        state_->async_wrote.clear();
    }
}

void Backend::begin(void* commands, unsigned frame_slot, void* descriptors) noexcept {
    state_->recording = true;
    g_log.commands = commands;
    state_->async_recording = state_->async_open && commands == reinterpret_cast<void*>(std::uintptr_t{0xA5C0u});
    if (!state_->async_recording && commands != state_->graphics_commands) {
        state_->graphics_commands = commands;  // the commands before these were sent
        state_->graphics_wrote.clear();
    }
    state_->frame_slot = frame_slot % kFramesInFlight;
    state_->descriptors = descriptors != nullptr;
    // A frame's commands follow the frame before's: what that built is whole.
    barrier();
    --g_log.barriers;
}

void Backend::end() noexcept {
    if (state_ != nullptr) {
        state_->recording = false;
    }
}

void Backend::build(const TriangleInput& input, BuildKind, const Structure& to, const Range& scratch, bool refit) {
    ++(refit ? g_log.refits : g_log.builds);
    if (input.micromap != 0u && (!state_->alive.contains(input.micromap) || input.micromap_buffer == kNoBuffer)) {
        ++g_log.faults;  // over a micromap that is not there, or without its indices
    }
    const std::uint64_t need = refit ? std::uint64_t{input.triangles()} * 4u + 100u : std::uint64_t{input.triangles()} * 16u + 100u;
    if (!state_->alive.contains(to.name) || scratch.size < need || scratch.page >= state_->pages.size() ||
        scratch.offset + scratch.size > state_->pages[scratch.page]) {
        ++g_log.faults;
    }
    if (refit && !state_->finished.contains(to.name)) {
        ++g_log.faults;  // a refit of what no barrier finished
    }
    const std::uint64_t at = std::uint64_t{scratch.page} << 48u | scratch.offset;
    for (const auto& [other, size] : state_->scratch) {
        if (at < other + size && other < at + scratch.size) {
            ++g_log.faults;  // two builds in one scratch range with no barrier between
        }
    }
    state_->scratch.emplace_back(at, scratch.size);
    if (!state_->building.insert(to.name).second) {
        ++g_log.faults;  // one structure built twice with no barrier between
    }
    state_->finished.erase(to.name);
}

BuildSizes Backend::scene_sizes(std::uint32_t instances) const {
    return {fake::scene_bytes(instances), std::uint64_t{instances} * 20u + 100u, 0u};
}

void Backend::build_scene(gpu::Address instances, std::uint32_t count, const Structure& to, const Range& scratch) {
    ++g_log.scenes;
    g_log.scene_instances = count;
    if (instances == 0u || count == 0u || !state_->alive.contains(to.name) || to.range.size < fake::scene_bytes(count) ||
        scratch.size < std::uint64_t{count} * 20u + 100u || scratch.page >= state_->pages.size() ||
        scratch.offset + scratch.size > state_->pages[scratch.page] || !state_->building.empty()) {
        ++g_log.faults;  // no room, or over structures no barrier finished
    }
    // The scene holds structures refitted from what the async queue wrote: it is built behind the wait for it.
    g_log.faults += state_->async_open || g_log.async_wait < state_->async_value ? 1u : 0u;
    state_->building.insert(to.name);
}

void Backend::barrier() {
    ++g_log.barriers;
    state_->finished.insert(state_->building.begin(), state_->building.end());
    state_->building.clear();
    state_->scratch.clear();
}

void Backend::ask_compacted_size(const Structure& structure, std::uint32_t slot) {
    ++g_log.asks;
    if (slot >= kSizeSlots || !state_->finished.contains(structure.name)) {
        ++g_log.faults;
        return;
    }
    state_->answers[state_->frame_slot][slot] = fake::compacted_bytes(structure.range.size);
}

void Backend::end_size_asks() {}

std::uint64_t Backend::compacted_size(std::uint32_t slot, unsigned frame_slot) const {
    return state_->answers[frame_slot % kFramesInFlight][slot];
}

void Backend::compact(const Structure& from, const Structure& to) {
    ++g_log.compactions;
    if (!state_->finished.contains(from.name) || !state_->alive.contains(to.name) || to.range.size < fake::compacted_bytes(from.range.size)) {
        ++g_log.faults;
    }
    state_->building.insert(to.name);
}

std::uint32_t Backend::make_image(ImageFormat, std::uint32_t width, std::uint32_t height, const char*, std::uint32_t) {
    return width != 0u && height != 0u ? g_log.images++ : kNoImage;
}

void Backend::free_image(std::uint32_t image) noexcept {
    if (state_ != nullptr) {
        state_->placed.erase(image);
    }
}

Backend::Live Backend::live() const noexcept {
    Live live;
    if (state_ != nullptr) {
        for (const std::uint64_t bytes : state_->heaps) {
            live.heaps += bytes != 0u ? 1u : 0u;
            live.heap_bytes += bytes;
        }
    }
    return live;
}

ImageFootprint Backend::image_footprint(ImageFormat format, std::uint32_t width, std::uint32_t height, std::uint32_t depth) const {
    const std::uint64_t bytes = std::uint64_t{image_texel_bytes(format)} * width * height * (depth > 1u ? depth : 1u);
    return width == 0u || height == 0u ? ImageFootprint{} : ImageFootprint{(bytes + 65535u) & ~std::uint64_t{65535u}, 65536u};
}

bool Backend::sizes_ready() const {
    if (g_log.sizes_wait == 0u) {
        return true;
    }
    --g_log.sizes_wait;
    return false;
}

bool Backend::heap_ready(std::uint64_t bytes) {
    if (bytes == 0u || g_log.heap_wait == 0u) {
        return true;
    }
    --g_log.heap_wait;
    return false;
}

std::uint32_t Backend::make_heap(std::uint64_t bytes, const char*) {
    if (state_ == nullptr || bytes == 0u || g_log.refuse_heap) {
        return kNoHeap;
    }
    ++g_log.heaps;
    state_->heaps.push_back(bytes);
    return static_cast<std::uint32_t>(state_->heaps.size() - 1u);
}

void Backend::free_heap(std::uint32_t heap) noexcept {
    if (state_ == nullptr || heap >= state_->heaps.size()) {
        return;
    }
    for (const auto& [image, placed] : state_->placed) {
        g_log.faults += placed.heap == heap ? 1u : 0u;  // a heap freed under a placed image still alive
    }
    state_->heaps[heap] = 0u;
}

std::uint32_t Backend::make_placed_image(std::uint32_t heap, std::uint64_t offset, ImageFormat format, std::uint32_t width,
                                         std::uint32_t height, const char*, std::uint32_t depth) {
    if (state_ == nullptr || heap >= state_->heaps.size() || state_->heaps[heap] == 0u) {
        return kNoImage;
    }
    const ImageFootprint footprint = image_footprint(format, width, height, depth);
    if (footprint.bytes == 0u || offset % footprint.alignment != 0u || offset + footprint.bytes > state_->heaps[heap]) {
        ++g_log.faults;  // misaligned or past the heap's end: a real device refuses it
        return kNoImage;
    }
    State::Placed placed{heap, offset, footprint.bytes, true};
    for (const auto& [other, its] : state_->placed) {
        placed.valid = placed.valid && !state_->overlap(placed, its);
    }
    const std::uint32_t image = g_log.images++;
    ++g_log.placed_images;
    state_->placed[image] = placed;
    return image;
}

void Backend::alias(std::uint32_t image) {
    if (state_ == nullptr || !state_->recording) {
        ++g_log.faults;  // outside a begin: nothing to record it into
        return;
    }
    const auto next = state_->placed.find(image);
    unsigned shared = 0u;
    if (next != state_->placed.end()) {
        for (auto& [other, placed] : state_->placed) {
            if (other != image && state_->overlap(placed, next->second)) {
                placed.valid = false;
                ++shared;
            }
        }
        next->second.valid = true;
    }
    if (shared == 0u) {
        ++g_log.faults;  // an aliasing barrier for an image that shares no memory
        return;
    }
    ++g_log.aliases;
}

bool Backend::async_compute() const noexcept { return state_ != nullptr && g_log.async_queue; }

void* Backend::begin_async(unsigned frame_slot, unsigned lane) {
    if (!async_compute() || lane >= kAsyncLanes) {
        return nullptr;
    }
    state_->async_open = true;
    state_->async_slot = frame_slot % kFramesInFlight;
    state_->async_lane = lane;
    state_->async_marks[state_->async_slot][lane][0] = State::now();
    return reinterpret_cast<void*>(std::uintptr_t{0xA5C0u});
}

std::uint64_t Backend::end_async() {
    if (state_ == nullptr || !state_->async_open) {
        return 0u;
    }
    state_->async_open = false;
    ++g_log.async_submits;
    g_log.async_walks += state_->async_lane == kAsyncWalk ? 1u : 0u;
    state_->async_marks[state_->async_slot][state_->async_lane][1] = State::now();
    state_->async_timed[state_->async_slot][state_->async_lane] = g_log.tick_ms > 0.0;
    return ++state_->async_value;
}

void Backend::async_follows(void*) {
    ++g_log.async_follows;
    g_log.faults += state_ == nullptr || !state_->async_open ? 1u : 0u;  // no async commands open
}

void Backend::wait_async(void*, std::uint64_t value) {
    if (state_ == nullptr) {
        return;
    }
    g_log.async_wait = value;
    ++g_log.async_waits;
    g_log.faults += value == 0u || value > state_->async_value ? 1u : 0u;  // a wait for nothing submitted
    if (value == state_->async_value) {
        state_->async_read.clear();
        state_->async_wrote.clear();
    }
}

void Backend::use_async_queue(void*, std::uint32_t) noexcept {}

void* Backend::async_semaphore(std::uint64_t& value) const noexcept {
    value = 0u;
    return nullptr;
}
std::uint64_t Backend::memory_budget() const noexcept { return state_ != nullptr ? g_log.memory_budget : 0u; }

void* Backend::image_to_copy(std::uint32_t) { return nullptr; }

// A made-up texture, never null for an image the walk made (the fake makes none it can tell apart).
void* Backend::image_to_sample(std::uint32_t image) {
    if (image != kNoImage && state_ != nullptr) {
        state_->take(image, false);
        state_->raster_use.insert(image);
    }
    return image != kNoImage && state_ != nullptr ? reinterpret_cast<void*>(std::uintptr_t{image} + 1u) : nullptr;
}
void* Backend::image_to_write(std::uint32_t image) { return image_to_sample(image); }
TextureView Backend::image_to_read(std::uint32_t image) {
    (void)image_to_sample(image);
    return image != kNoImage && state_ != nullptr ? TextureView{reinterpret_cast<void*>(std::uintptr_t{image} + 1u), 0u} : TextureView{};
}

bool Backend::dispatch(RtShader shader, const PassBinds& binds, std::uint32_t groups_x, std::uint32_t groups_y) {
    if (state_ == nullptr || !state_->descriptors || g_log.refuse_shader == static_cast<unsigned>(shader)) {
        return false;
    }
    ++g_log.passes;
    g_log.async_passes += state_->async_recording ? 1u : 0u;
    g_log.last_shader = static_cast<unsigned>(shader);
    for (const std::uint32_t image : binds.reads) {
        if (image != kNoImage) {
            state_->touch(image);
            state_->take(image, false);
            state_->queue_touch(image, false);
        }
    }
    for (const std::uint32_t image : binds.writes) {
        if (image != kNoImage) {
            state_->touch(image);
            state_->take(image, true);
            state_->queue_touch(image, true);
        }
    }
    if (static_cast<unsigned>(shader) < static_cast<unsigned>(RtShader::Count)) {
        ++g_log.shader_passes[static_cast<unsigned>(shader)];
        g_log.shader_constants[static_cast<unsigned>(shader)] = binds.constants.at;
        g_log.shader_pass_constants[static_cast<unsigned>(shader)] = binds.pass_constants.at;
        g_log.shader_groups[static_cast<unsigned>(shader)][0] = groups_x;
        g_log.shader_groups[static_cast<unsigned>(shader)][1] = groups_y;
    }
    const std::uint32_t reads[2] = {binds.sharc_hash_read, binds.sharc_data_read};
    const std::uint32_t writes[2] = {binds.sharc_hash_write, binds.sharc_data_write};
    if (static_cast<unsigned>(shader) < static_cast<unsigned>(RtShader::Count)) {
        std::uint32_t(&cache)[4] = g_log.shader_cache[static_cast<unsigned>(shader)];
        cache[0] = reads[0];
        cache[1] = reads[1];
        cache[2] = writes[0];
        cache[3] = writes[1];
    }
    const auto there = [&](std::uint32_t buffer) { return buffer < state_->read_use.size(); };
    for (const std::uint32_t read : reads) {
        if (read == kNoBuffer) {
            continue;
        }
        ++g_log.sharc_reads;
        state_->queue_touch(read | State::kBufferKey, false);
        g_log.faults += !there(read) || !state_->read_use[read] ? 1u : 0u;  // t30, t31: a buffer in read use
    }
    for (const std::uint32_t write : writes) {
        if (write == kNoBuffer) {
            continue;
        }
        ++g_log.sharc_writes;
        state_->queue_touch(write | State::kBufferKey, true);
        g_log.faults += !there(write) || state_->read_use[write] ? 1u : 0u;  // u10, u11: a buffer in write use
        for (const std::uint32_t read : reads) {
            g_log.faults += read == write ? 1u : 0u;  // one buffer both read and written in a pass
        }
    }
    return true;
}

void Backend::end_counters() {}

void Backend::read_counters(unsigned, std::uint32_t out[kCounters]) const {
    for (unsigned i = 0; i < kCounters; ++i) {
        out[i] = 0u;
    }
}

void Backend::count_occluders(bool) noexcept {}

void Backend::read_occluders(unsigned, std::uint32_t out[2u * kOccluderBins]) const {
    for (unsigned i = 0; i < 2u * kOccluderBins; ++i) {
        out[i] = 0u;
    }
}

void Backend::time_mark(unsigned stretch, bool end) {
    if (state_ == nullptr || g_log.tick_ms <= 0.0 || stretch >= kTimedStretches) {
        return;
    }
    state_->marks[state_->frame_slot][stretch][end ? 1 : 0] = State::now();
    state_->timed[state_->frame_slot][stretch] = end;
    g_log.marks_written += g_log.mark_tick ? 1u : 0u;
}

std::uint64_t Backend::timed_ticks(unsigned stretch, unsigned frame_slot) const {
    const unsigned slot = frame_slot % kFramesInFlight;
    if (state_ == nullptr || stretch >= kTimedStretches || !state_->timed[slot][stretch]) {
        return 0u;
    }
    state_->timed[slot][stretch] = false;
    const std::uint64_t* const at = state_->marks[slot][stretch];
    return at[1] > at[0] ? at[1] - at[0] : 0u;
}

std::uint64_t Backend::timed_since(unsigned from, unsigned to, unsigned frame_slot) const {
    const unsigned slot = frame_slot % kFramesInFlight;
    if (state_ == nullptr || from >= kTimedStretches || to >= kTimedStretches || !state_->timed[slot][from] || !state_->timed[slot][to]) {
        return ~std::uint64_t{0};
    }
    const std::uint64_t first = state_->marks[slot][from][0], last = state_->marks[slot][to][1];
    return last >= first ? last - first : ~std::uint64_t{0};
}

double Backend::ms_per_tick() const noexcept { return state_ != nullptr ? g_log.tick_ms : 0.0; }

bool Backend::queue_times(unsigned frame_slot, void*, QueueTimes& out) const {
    const unsigned slot = frame_slot % kFramesInFlight;
    out = {};
    if (state_ == nullptr || g_log.tick_ms <= 0.0 || !state_->timed[slot][kTimedTracer]) {
        return false;
    }
    const std::uint64_t* const graphics = state_->marks[slot][kTimedTracer];
    out.graphics_begin_ms = static_cast<double>(graphics[0]) * g_log.tick_ms;
    out.graphics_end_ms = static_cast<double>(graphics[1]) * g_log.tick_ms;
    const auto async_span = [&](unsigned lane, double& begin_ms, double& end_ms) {
        begin_ms = static_cast<double>(state_->async_marks[slot][lane][0]) * g_log.tick_ms;
        end_ms = static_cast<double>(state_->async_marks[slot][lane][1]) * g_log.tick_ms;
        return std::exchange(state_->async_timed[slot][lane], false);
    };
    out.async = async_span(kAsyncWater, out.async_begin_ms, out.async_end_ms);
    out.aside = async_span(kAsyncWalk, out.aside_begin_ms, out.aside_end_ms);
    if (state_->timed[slot][kTimedAhead]) {
        state_->timed[slot][kTimedAhead] = false;
        out.ahead = true;
        out.ahead_begin_ms = static_cast<double>(state_->marks[slot][kTimedAhead][0]) * g_log.tick_ms;
        out.ahead_end_ms = static_cast<double>(state_->marks[slot][kTimedAhead][1]) * g_log.tick_ms;
    }
    return true;
}
void Backend::prepare(const PassBinds* passes, std::size_t count, std::span<const ImageUse> ahead) {
    if (state_ == nullptr || passes == nullptr) {
        return;
    }
    if (count >= 2u) {
        ++fake::log().prepares;
        fake::log().prepared_passes += static_cast<std::uint32_t>(count);
    }
    for (std::size_t p = 0; p < count; ++p) {
        for (const std::uint32_t image : passes[p].reads) {
            state_->take(image, false);
        }
        for (const std::uint32_t image : passes[p].writes) {
            state_->take(image, true);
        }
    }
    for (const ImageUse& later : ahead) {
        if (later.image != kNoImage && state_->begun.emplace(later.image, later.write).second) {
            ++g_log.ahead_begun;
            const bool races = !state_->async_recording && (state_->async_read.contains(later.image) || state_->async_wrote.contains(later.image));
            g_log.async_races += races ? 1u : 0u;  // a change is a write: not beside passes of the other queue that have the image
            g_log.faults += races ? 1u : 0u;
        }
    }
}

void Backend::change(std::span<const ImageUse> uses) {
    if (state_ == nullptr) {
        return;
    }
    for (const ImageUse& next : uses) {
        state_->take(next.image, next.write);
    }
    g_log.ahead_closed += static_cast<std::uint32_t>(state_->begun.size());
    state_->begun.clear();
}

std::uint32_t Backend::make_buffer(std::uint64_t bytes, const char*) {
    if (bytes == 0u || state_ == nullptr) {
        return kNoBuffer;
    }
    state_->read_use.push_back(false);  // made in write use, as the real back ends make them
    state_->alive_buffers.push_back(true);
    ++g_log.buffers;
    return static_cast<std::uint32_t>(state_->read_use.size() - 1u);
}

std::uint32_t Backend::make_filled_buffer(std::span<const std::uint8_t> bytes, const char* name) {
    if (state_ == nullptr || bytes.empty()) {
        return kNoBuffer;
    }
    if (!state_->recording) {
        ++g_log.faults;  // a copy needs the frame's commands
        return kNoBuffer;
    }
    const std::uint32_t buffer = make_buffer(bytes.size(), name);
    ++g_log.filled_buffers;
    g_log.async_fills += state_->async_recording ? 1u : 0u;
    g_log.filled_bytes += bytes.size();
    g_log.last_filled.assign(bytes.begin(), bytes.end());
    return buffer;
}

std::uint32_t Backend::make_filled_image(ImageFormat format, std::uint32_t width, std::uint32_t height,
                                         std::span<const std::uint8_t> texels, const char* name) {
    if (state_ == nullptr || width == 0u || height == 0u || texels.size() != std::uint64_t{width} * height * image_texel_bytes(format)) {
        return kNoImage;
    }
    if (!state_->recording) {
        ++g_log.faults;  // a copy needs the frame's commands
        return kNoImage;
    }
    const std::uint32_t image = make_image(format, width, height, name, 1u);
    ++g_log.filled_images;
    g_log.async_fills += state_->async_recording ? 1u : 0u;
    g_log.last_image_format = format;
    g_log.last_image_width = width;
    g_log.last_image_height = height;
    g_log.last_image_texels.assign(texels.begin(), texels.end());
    return image;
}

bool Backend::micromaps() const noexcept { return state_ != nullptr; }

BuildSizes Backend::micromap_sizes(const MicromapInput& input) const {
    return {std::uint64_t{input.triangles} * 64u + 100u, std::uint64_t{input.triangles} * 8u + 100u, 0u};
}

Structure Backend::make_micromap(const Range& range) {
    Structure out = make_structure(range, false);
    out.handle = out.name;
    --g_log.structures;
    ++g_log.micromaps;
    return out;
}

void Backend::free_micromap(Structure& micromap) noexcept {
    if (state_ != nullptr && micromap.name != 0u) {
        ++g_log.structures;
        --g_log.micromaps;
    }
    free_structure(micromap);
}

void Backend::build_micromap(const MicromapInput& input, const Structure& to, const Range& scratch) {
    ++g_log.micromap_builds;
    if (!state_->alive.contains(to.name) || input.buffer == kNoBuffer || scratch.size < std::uint64_t{input.triangles} * 8u + 100u ||
        input.triangles_at % kRangeAlign != 0u || input.indices_at % kRangeAlign != 0u) {
        ++g_log.faults;
    }
}

void Backend::free_buffer(std::uint32_t buffer) noexcept {
    if (state_ == nullptr || buffer >= state_->alive_buffers.size()) {
        return;  // not one of the stand-in's (a test's made-up number)
    }
    if (!state_->alive_buffers[buffer]) {
        ++g_log.faults;  // freed twice
        return;
    }
    state_->alive_buffers[buffer] = false;
    ++g_log.freed_buffers;
}

// The instances pass writes the rows Direct3D 12 and Vulkan build from (rt_scene.h Instance).
InstanceForm Backend::instance_form() const noexcept { return InstanceForm::Rows; }

// A made-up address, distinct a buffer and never 0.
gpu::Address Backend::buffer_address(std::uint32_t buffer) const noexcept {
    return state_ != nullptr && buffer < state_->read_use.size() ? (gpu::Address{buffer} + 1u) << 32u : 0u;
}

void Backend::buffer_for(std::uint32_t buffer, bool builds) {
    if (state_ != nullptr && buffer < state_->read_use.size()) {
        state_->read_use[buffer] = builds;
    }
}

BufferView Backend::view_of(gpu::Address at, std::uint64_t bytes, std::uint32_t& offset) const {
    offset = 0u;
    return {at, bytes};
}

// ---- Programs of their own layout: checked as the real back ends check them (rt_program.cpp), recorded in order.

std::uint32_t Backend::make_program(std::string_view name, std::span<const ProgramBinding> layout) {
    if (state_ == nullptr || g_log.refuse_programs || name.empty() || !program_layout_fault(layout).empty()) {
        ++g_log.program_refusals;
        return kNoProgram;
    }
    state_->program_names.emplace_back(name);
    state_->program_layouts.emplace_back(layout.begin(), layout.end());
    ++g_log.programs;
    return static_cast<std::uint32_t>(state_->program_names.size() - 1u);
}

std::uint32_t Backend::make_program_image(const ProgramImageDesc& desc, const char*) {
    if (state_ == nullptr || !program_image_fault(desc).empty()) {
        return kNoImage;
    }
    state_->program_images.push_back(desc);
    state_->program_image_alive.push_back(true);
    ++g_log.program_images;
    return static_cast<std::uint32_t>(state_->program_images.size() - 1u);
}

std::uint32_t Backend::make_filled_program_image(const ProgramImageDesc& desc, std::span<const std::uint8_t> texels, const char* name) {
    if (state_ == nullptr || !program_image_fault(desc).empty() || texels.size() != program_image_bytes(desc)) {
        return kNoImage;
    }
    if (!state_->recording) {
        ++g_log.faults;  // a copy needs the frame's commands
        return kNoImage;
    }
    const std::uint32_t image = make_program_image(desc, name);
    ++g_log.filled_program_images;
    g_log.async_fills += state_->async_recording ? 1u : 0u;
    g_log.last_program_texels.assign(texels.begin(), texels.end());
    return image;
}

void Backend::free_program_image(std::uint32_t image) noexcept {
    if (state_ != nullptr && image < state_->program_image_alive.size() && state_->program_image_alive[image]) {
        state_->program_image_alive[image] = false;
        --g_log.program_images;
    }
}

bool Backend::dispatch_program(std::uint32_t program, const ProgramBinds& binds, std::uint32_t groups_x, std::uint32_t groups_y,
                               std::uint32_t groups_z) {
    if (state_ == nullptr || program >= state_->program_names.size() || groups_x == 0u || groups_y == 0u || groups_z == 0u) {
        ++g_log.dispatch_refusals;
        return false;
    }
    if (!state_->recording) {
        ++g_log.faults;  // a dispatch needs commands
        return false;
    }
    if (!state_->descriptors) {
        return false;  // as Direct3D 12: no descriptors, no dispatch
    }
    const ProgramCheck check = program_check(
        state_->program_layouts[program], binds, state_,
        [](const void* context, std::uint32_t handle) -> const ProgramImageDesc* {
            const State& s = *static_cast<const State*>(context);
            return handle < s.program_images.size() && s.program_image_alive[handle] ? &s.program_images[handle] : nullptr;
        },
        [](const void* context, std::uint32_t handle) {
            const State& s = *static_cast<const State*>(context);
            return handle < s.alive_buffers.size() && s.alive_buffers[handle];
        });
    if (!check.ok) {
        ++g_log.dispatch_refusals;
        g_log.last_dispatch_refusal = state_->program_names[program] + " binding " + std::to_string(check.binding) + ": " +
                                      (check.why != nullptr ? check.why : "?");
        return false;
    }
    g_log.program_dispatches.push_back(fake::ProgramDispatch{state_->program_names[program], {groups_x, groups_y, groups_z}, state_->async_recording, binds});
    return true;
}

std::uint32_t Backend::make_program_bytecode(const ProgramCode& code) {
    if (state_ == nullptr || g_log.refuse_codes || !program_code_fault(code).empty()) {
        return kNoProgram;
    }
    const auto known = std::find_if(state_->codes.begin(), state_->codes.end(), [&code](const ProgramCode& other) { return std::string_view(code.name) == other.name; });
    if (known == state_->codes.end()) {
        state_->codes.push_back(code);
        ++g_log.codes;
        return static_cast<std::uint32_t>(state_->codes.size() - 1u);
    }
    return static_cast<std::uint32_t>(known - state_->codes.begin());
}

bool Backend::dispatch_bytecode(std::uint32_t program, std::span<const std::uint32_t> images, const BufferView& constants, std::uint32_t groups_x,
                                std::uint32_t groups_y) {
    if (state_ == nullptr || program >= state_->codes.size() || groups_x == 0u || groups_y == 0u || constants.at == 0u || !state_->recording) {
        return false;
    }
    const ProgramCode& code = state_->codes[program];
    if (images.size() != std::size_t{code.reads} + code.writes || std::any_of(images.begin(), images.end(), [](std::uint32_t image) { return image >= g_log.images; })) {
        return false;
    }
    if (constants.bytes > kCodeConstantsMost || constants.at % 256u != 0u) {
        ++g_log.faults;
    }
    for (std::size_t i = 0; i < images.size(); ++i) {
        state_->touch(images[i]);
        state_->take(images[i], i >= code.reads);
        state_->queue_touch(images[i], i >= code.reads);
    }
    fake::CodeDispatch one{code.name, std::vector<std::uint32_t>(images.begin(), images.end()), code.reads, {groups_x, groups_y}, constants};
    g_log.code_dispatches.push_back(std::move(one));
    return true;
}

void Backend::program_reads(std::span<const std::uint32_t>, std::span<const std::uint32_t> buffers) {
    if (state_ == nullptr) {
        return;
    }
    if (!state_->recording) {
        ++g_log.faults;  // the barriers need commands
        return;
    }
    ++g_log.program_reads;
    for (const std::uint32_t buffer : buffers) {
        buffer_for(buffer, true);
    }
}

TextureView Backend::program_image_to_read(std::uint32_t image) {
    if (state_ == nullptr || image >= state_->program_image_alive.size() || !state_->program_image_alive[image]) {
        return {};
    }
    return TextureView{reinterpret_cast<void*>(std::uintptr_t{0x100000u} + image), static_cast<std::uint32_t>(state_->program_images[image].format)};
}

std::uint32_t Backend::program_images_live(std::uint64_t& bytes) const noexcept {
    bytes = 0u;
    std::uint32_t count = 0u;
    for (std::size_t i = 0; state_ != nullptr && i < state_->program_images.size(); ++i) {
        if (state_->program_image_alive[i]) {
            ++count;
            bytes += program_image_bytes(state_->program_images[i]);
        }
    }
    return count;
}

}  // namespace galaxy::render::rt
