// Native sampler precision, descriptors, table identity and heap-page growth.
#include "galaxy/render/dxgi_blocks.h"
#include "galaxy/render/render_core.h"
#include <nebula_clip.h>
#include <nebula_model.h>
#include <cmath>
#include <cstring>
#include <map>
#include "render/core/pipelines.h"
#include "render/core/present_gate.h"
#include "render/core/rt_draw_maps.h"
#include "render/core/sampler_renewal.h"
#include "galaxy/render/release_worker.h"
#include "galaxy/render/idle_clock.h"
#include "galaxy/windows_power.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <initializer_list>
#include <iostream>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>
#if defined(_WIN32)
#include <tlhelp32.h>
#endif

namespace galaxy::render::core {
struct PipelinesTests {
    // The form made, as a worker's publish leaves it. Never drawn with, and the cells own nothing.
    static void made(Pipelines& of, std::uint32_t id, unsigned variant, unsigned aux) {
        static int pipeline = 0;
        of.cell(id, variant, aux)->store(reinterpret_cast<gpu::Pipeline*>(&pipeline), std::memory_order_release);
    }
    // Whether the queue's last `count` jobs are the traced forms, and no other is.
    static bool ends_with_vis(const Pipelines& of, std::size_t count) {
        std::size_t at = of.jobs_.size();
        return std::all_of(of.jobs_.begin(), of.jobs_.end(), [&](const auto& job) { return job.vis == (at-- <= count); });
    }
    // The start's set lies in the driver's cache (decide_warm), and the id a job names at a place in the queue.
    static void warm(Pipelines& of) { of.warm_.store(true, std::memory_order_release); }
    static std::uint32_t queued_id(const Pipelines& of, std::size_t at) { return of.jobs_.at(at).id; }
    // The queue's `count` first jobs done, as the workers leave it: the last one says what is whole.
    static void done(Pipelines& of, std::uint32_t count) {
        if (of.pending_.fetch_sub(count) == count) {
            of.note_whole();
        }
    }
    static std::size_t whole(const Pipelines& of) { return of.whole_settings_.size(); }
    // The id's texture target form left in the driver's cache, as the start leaves one no run has drawn.
    static void left(Pipelines& of, std::uint32_t id) { of.defer({id, std::make_shared<const PipelineEntry>(), kSceneVariantTarget, 0u}); }
    // The urgent job of that form done, as its worker ends it.
    static void loaded(Pipelines& of, std::uint32_t id) {
        made(of, id, kSceneVariantTarget, 0u);
        {
            const std::lock_guard guard(of.lock_);
            of.urgent_.erase(std::uint64_t{id} << 9u | Pipelines::key_of(kSceneVariantTarget, 0u));
        }
        of.made_.notify_all();
    }
};
struct RegistriesTests {
    // The byte the GPU reads at `address`, in the page that holds it.
    static unsigned byte_at(Registries& of, gpu::Address address) {
        const std::lock_guard guard(of.lock_);
        for (const auto& arena : of.arenas_) {
            if (arena.memory && address >= arena.memory.gpu && address < arena.memory.gpu + arena.bytes) {
                return std::to_integer<unsigned>(arena.memory.cpu[address - arena.memory.gpu]);
            }
        }
        return 256u;
    }
};
}  // namespace galaxy::render::core

namespace {
bool expect(bool value, const char* reason) {
    if (!value) { std::cerr << "FAILED: " << reason << '\n'; }
    return value;
}

// A model file of `meshes` meshes and `geometry` bytes, each `fill`; every mesh's positions are the geometry's first byte
// plus its number times 16. With `forms`, one material has them, their map numbers in `maps`, and every mesh is of it.
std::vector<std::uint32_t> model_file(std::uint32_t meshes, std::uint32_t geometry, unsigned char fill,
                                      const std::vector<NebulaModelFormEntry>& forms = {}, const std::vector<std::uint8_t>& maps = {}) {
    const std::uint32_t materials = forms.empty() ? 0u : 1u;
    std::vector<unsigned char> bytes(sizeof(NebulaModelHeader));
    std::vector<NebulaModelSection> table;
    for (std::uint32_t k = 0; k < NEBULA_MODEL_SECTION_COUNT; ++k) {
        const NebulaModelSectionUse& use = kNebulaModelSections[k];
        const std::uint32_t count = use.name == NEBULA_MODEL_SECTION('M', 'E', 'S', 'H')   ? meshes
                                    : use.name == NEBULA_MODEL_SECTION('G', 'E', 'O', 'M') ? geometry
                                    : use.name == NEBULA_MODEL_SECTION('M', 'O', 'D', 'L') ? 1u
                                    : use.name == NEBULA_MODEL_SECTION('M', 'A', 'T', 'L') ? materials
                                    : use.name == NEBULA_MODEL_SECTION('M', 'S', 'R', 'C') ? materials
                                    : use.name == NEBULA_MODEL_SECTION('F', 'O', 'R', 'M') ? static_cast<std::uint32_t>(forms.size())
                                    : use.name == NEBULA_MODEL_SECTION('F', 'T', 'E', 'X') ? static_cast<std::uint32_t>(maps.size())
                                                                                           : 0u;
        const std::uint32_t stride = use.name == NEBULA_MODEL_SECTION('M', 'E', 'S', 'H')   ? sizeof(NebulaModelMesh)
                                     : use.name == NEBULA_MODEL_SECTION('M', 'A', 'T', 'L') ? sizeof(NebulaModelMatl)
                                     : use.name == NEBULA_MODEL_SECTION('M', 'S', 'R', 'C') ? sizeof(NebulaModelSources)
                                     : use.name == NEBULA_MODEL_SECTION('F', 'O', 'R', 'M') ? sizeof(NebulaModelFormEntry)
                                                                                            : use.stride;
        bytes.resize((bytes.size() + 15u) & ~std::size_t{15u});
        table.push_back({use.name, NEBULA_MODEL_SECTION_REQUIRED, static_cast<std::uint32_t>(bytes.size()), count * stride, count, stride});
        bytes.resize(bytes.size() + std::size_t{count} * stride);
    }
    const auto section = [&](std::uint32_t name) {
        return *std::find_if(table.begin(), table.end(), [&](const NebulaModelSection& s) { return s.name == name; });
    };
    const NebulaModelSection geom = section(NEBULA_MODEL_SECTION('G', 'E', 'O', 'M'));
    const NebulaModelSection mesh = section(NEBULA_MODEL_SECTION('M', 'E', 'S', 'H'));
    std::memset(bytes.data() + geom.at, fill, geom.size);
    for (std::uint32_t m = 0; m < meshes; ++m) {
        NebulaModelMesh one{};
        one.positions_at = geom.at + m * 16u;
        one.single_matrix = 0u;
        one.material = materials != 0u ? 0u : NEBULA_MODEL_NONE;
        one.index_bytes = 4u;
        std::memcpy(bytes.data() + mesh.at + std::size_t{m} * mesh.stride, &one, sizeof(one));
    }
    if (materials != 0u) {
        NebulaModelMatl matl{};
        matl.form_count = static_cast<std::uint32_t>(forms.size());
        std::memcpy(bytes.data() + section(NEBULA_MODEL_SECTION('M', 'A', 'T', 'L')).at, &matl, sizeof(matl));
        std::memcpy(bytes.data() + section(NEBULA_MODEL_SECTION('F', 'O', 'R', 'M')).at, forms.data(), forms.size() * sizeof(forms[0]));
        std::copy(maps.begin(), maps.end(), bytes.begin() + section(NEBULA_MODEL_SECTION('F', 'T', 'E', 'X')).at);
    }
    bytes.resize((bytes.size() + 15u) & ~std::size_t{15u});
    NebulaModelHeader header{};
    header.magic = NEBULA_MODEL_MAGIC;
    header.version = NEBULA_MODEL_VERSION;
    header.sections_at = static_cast<std::uint32_t>(bytes.size());
    header.section_count = static_cast<std::uint32_t>(table.size());
    bytes.resize(bytes.size() + table.size() * sizeof(NebulaModelSection));
    header.size = static_cast<std::uint32_t>(bytes.size());
    std::memcpy(bytes.data() + header.sections_at, table.data(), table.size() * sizeof(NebulaModelSection));
    std::memcpy(bytes.data(), &header, sizeof(header));
    std::vector<std::uint32_t> words((bytes.size() + 3u) / 4u);
    std::memcpy(words.data(), bytes.data(), bytes.size());
    return words;
}

// The look-ups of a walk (texture_lists.h walk_list) without a renderer: texture t's slot is t + 100.
struct MapWalk {
    using Handle = std::uint32_t;
    galaxy::render::core::TextureLists lists;
    galaxy::render::core::TargetSlots targets;
    std::vector<std::unique_ptr<std::uint32_t[]>> chunks;
    std::vector<Handle> handles;
    std::vector<std::uint32_t> pairs;
    std::uint64_t serial = 1u;  // the walk
    unsigned lookups = 0u;

    [[nodiscard]] std::uint64_t walk() const { return serial; }
    [[nodiscard]] std::uint64_t state() const { return serial; }
    [[nodiscard]] std::uint32_t generation() const { return 0u; }
    [[nodiscard]] std::uint64_t revision() const { return 0u; }
    [[nodiscard]] static bool is_target(std::uint32_t texture) { return (texture & 0x80000000u) != 0u; }
    Handle handle(std::uint32_t texture) {
        ++lookups;
        return texture + 100u;
    }
    [[nodiscard]] static std::uint32_t texture_slot(Handle handle) { return handle; }
    [[nodiscard]] static std::uint32_t sampler_slot(const NebulaFrameTexture&, Handle) { return 0u; }
    [[nodiscard]] static std::uint32_t target_slot(std::uint32_t) { return 7u; }
    [[nodiscard]] static std::uint64_t completed() { return 0u; }
    [[nodiscard]] static std::uint64_t submitted() { return 0u; }
    galaxy::render::core::TextureLists::Chunk make(std::uint32_t room) {
        chunks.push_back(std::make_unique<std::uint32_t[]>(std::size_t{room} * 2u));
        galaxy::render::core::TextureLists::Chunk chunk;
        chunk.mapped = chunks.back().get();
        chunk.address = std::uint64_t{chunks.size()} << 32u;
        chunk.pairs = room;
        return chunk;
    }
    // RenderCore::walk_tables, at game frame `frame`.
    bool operator()(galaxy::render::core::TextureTable& table, std::uint64_t frame) {
        table.last_frame = frame;
        table.retired = false;
        std::uint32_t first = 0u;
        return galaxy::render::core::walk_list(table, *this, lists, targets, handles, pairs, first);
    }
};

// The maps ray tracing reads of a draw (rt_draw_maps.h), from the registries' own tables: of a solid or a cutout the raster
// never walked or stopped walking, and of a particle whose pass comes after the tracer's point. Without them a reflection
// had no texture, a cutout's shadow was a solid sheet and a mirrored particle a plain white square.
bool traced_maps(ID3D12Device* device) {
    using namespace galaxy::render;
    constexpr std::uint32_t kMost = 0x000FFFFFu, kNoMap = ~0u, kTarget = 0x80000005u;
    bool passed = true;
    DeviceGate gate;
    gate.set_device(device);
    core::Registries registry;
    registry.initialize(device, gate);
    NebulaFrameTexture cutout[2]{}, particle[2]{}, unseen[2]{};
    cutout[0].texture = 5u; cutout[1].texture = 6u;
    particle[0].texture = 7u; particle[1].texture = 8u;
    unseen[0].texture = 9u; unseen[1].texture = kTarget;
    const std::uint32_t cut = registry.texture_table(cutout, 2u), spark = registry.texture_table(particle, 2u), hidden = registry.texture_table(unseen, 2u);
    core::RegistryOps ops = registry.take_ops();
    registry.apply(ops, 1u);
    MapWalk walker;
    std::uint64_t frame = 1u;
    bool walked = true;
    const auto walk = [&](std::uint32_t id) { walked &= walker(registry.table(id), frame); };
    // The map at `entry` of `table` as a ray reads it.
    const auto read = [&](std::uint32_t table, std::uint32_t entry) {
        return core::rt_table_map(core::rt_walked_table(registry, table, walk), entry, kMost, kNoMap);
    };

    // A table registered and never walked: a solid beyond the camera's sight, a new effect's particles.
    passed &= expect(registry.table(hidden).list_pairs.empty() && registry.table(spark).list_pairs.empty(), "a table no walk has named has no pairs");
    passed &= expect(read(hidden, 0u) == 109u, "a solid draw the raster never walked has its map in the traced scene");
    passed &= expect(read(hidden, 1u) == kNoMap, "a target's picture is no map of a ray");
    passed &= expect(read(spark, 0u) == 107u && read(spark, 1u) == 108u, "a new particle's maps are found before its own pass is walked");
    passed &= expect(read(hidden, 2u) == kNoMap && read(0u, 0u) == kNoMap, "an entry past the list and a draw with no table have no map");

    // A cutout the raster walked, then out of sight for the registries' idle frames: the table retires, and the tracer walks it.
    walk(cut);
    frame += core::Registries::kTableIdleFrames + 1u;
    ++walker.serial;
    std::vector<gpu::Table> retired;
    registry.retire_idle_tables(frame, retired);
    for (const std::uint32_t id : {cut, spark}) {
        passed &= expect(registry.table(id).retired && registry.table(id).list_pairs.empty(), "a table idle past its frames gives its pairs up");
    }
    passed &= expect(read(cut, 0u) == 105u && read(cut, 1u) == 106u, "an idle-retired cutout has its maps again in the traced scene");
    passed &= expect(read(spark, 0u) == 107u, "an idle-retired particle has its map again");
    passed &= expect(!registry.table(cut).retired && registry.table(cut).last_frame == frame, "a table the tracer reads is in use");
    registry.retire_idle_tables(frame + core::Registries::kTableIdleFrames, retired);
    passed &= expect(!registry.table(cut).list_pairs.empty() && !registry.table(spark).list_pairs.empty(), "and stays for its idle frames");

    // Read again in the same walk, by the tracer or by the raster after it: nothing is looked up or written again.
    const unsigned lookups = walker.lookups;
    const std::uint64_t writes = walker.lists.writes();
    for (int i = 0; i < 8; ++i) {
        passed &= expect(read(cut, 1u) == 106u, "the same map");
    }
    passed &= expect(walker.lookups == lookups && walker.lists.writes() == writes, "a table walked in this walk costs no second look-up");
    passed &= expect(walked, "every walk made its list");

    registry.shutdown();
    return passed;
}

// The forms a model keeps for ray tracing (registries.cpp form_maps_of): one whose stages take only a map's alpha names no
// colour map and no painted reflection, but its surface record still reads its maps by its entries.
bool alpha_only_forms(ID3D12Device* device) {
    using namespace galaxy::render;
    bool passed = true;
    DeviceGate gate;
    gate.set_device(device);
    core::Registries registry;
    registry.initialize(device, gate);
    registry.restart(device);
    std::vector<NebulaModelFormEntry> forms(3u);
    for (std::uint32_t f = 0; f < 3u; ++f) {
        forms[f].vertex = 10u + f;
        forms[f].pixel = 20u + f;
        forms[f].base_slot = forms[f].glow_row = 0xFFu;  // none
    }
    forms[0].first_texture = 0u; forms[0].texture_count = 2u;  // its maps 2 and 0, for their alpha
    forms[1].first_texture = 2u; forms[1].texture_count = 1u; forms[1].base_slot = 1u;
    // forms[2] reads no map at all.
    const std::vector<std::uint32_t> file = model_file(1u, 4096u, 0x11u, forms, {2u, 0u, 1u});
    std::uint32_t first = 0u;
    const std::uint32_t model = registry.model_register(file.data(), &first);
    core::RegistryOps ops = registry.take_ops();
    passed &= expect(model != 0u && ops.models.size() == 1u && ops.meshes.size() == 1u, "a model with three forms registers");
    if (ops.models.size() == 1u && ops.meshes.size() == 1u) {
        const std::vector<core::FormMap>& kept = ops.models.front().second.form_maps;
        const core::GpuMesh& mesh = ops.meshes.front().second;
        passed &= expect(mesh.form_maps_first == 0u && mesh.form_maps_count == 2u && kept.size() == 2u, "the two forms that read a map are kept, the one that reads none is not");
        if (kept.size() == 2u) {
            passed &= expect(kept[0].vertex == 10u && kept[0].pixel == 20u && kept[0].map == 0xFFu && kept[0].environment == 0xFFu,
                             "a form that takes only a map's alpha has no colour map and no painted reflection");
            passed &= expect(kept[0].entries[2] == 0u && kept[0].entries[0] == 1u && kept[0].entries[1] == 0xFFu, "and its maps by their entries");
            passed &= expect(kept[0].cutoff == 0.0f && kept[0].alpha == NEBULA_FORM_ALPHA_NONE, "and it cuts nothing out of a ray");
            passed &= expect(kept[1].vertex == 11u && kept[1].map == 0u && kept[1].entries[1] == 0u, "a form with a colour map is as before");
        }
    }
    registry.apply(ops, 1u);
    registry.shutdown();
    return passed;
}

// Every level's copy as Direct3D itself counts it: whole blocks for a block format, also where the level is smaller than
// one. A footprint of 2 by 2 texels breaks the rule, and a driver may then copy nothing.
bool level_copies(ID3D12Device* device) {
    using galaxy::render::dxgi_copy_rows, galaxy::render::dxgi_copy_texels;
    bool passed = true;
    for (const DXGI_FORMAT format : {DXGI_FORMAT_BC1_UNORM, DXGI_FORMAT_BC7_UNORM, DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R8_UNORM}) {
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width = 64;
        desc.Height = 24;
        desc.DepthOrArraySize = 1;
        desc.MipLevels = 7;
        desc.Format = format;
        desc.SampleDesc.Count = 1;
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT asked[7]{};
        UINT rows[7]{};
        UINT64 total = 0;
        device->GetCopyableFootprints(&desc, 0, 7, 0, asked, rows, nullptr, &total);
        for (unsigned level = 0; level < 7u; ++level) {
            const std::uint32_t w = std::max(1u, 64u >> level), h = std::max(1u, 24u >> level);
            passed &= expect(dxgi_copy_texels(format, w) == asked[level].Footprint.Width &&
                                 dxgi_copy_texels(format, h) == asked[level].Footprint.Height && dxgi_copy_rows(format, h) == rows[level],
                             "a level is copied in the blocks Direct3D counts");
        }
    }
    return passed;
}

// What ray tracing holds of the registries' meshes past a frame (Registries::follow_meshes): no address of memory given
// back, nor one whose bytes are not written yet. The first hung the graphics card in a structure's build (0x887a0006).
bool followed_meshes(ID3D12Device* device) {
    using namespace galaxy::render;
    bool passed = true;
    DeviceGate gate;
    gate.set_device(device);
    core::Registries registry;
    registry.initialize(device, gate);
    registry.restart(device);
    std::map<std::uint32_t, gpu::Address> held;  // the follower's, as the tracer's queue and structures
    std::uint64_t fence = 0u;                    // the work submitted so far
    const auto hand_over = [&] {
        core::RegistryOps ops = registry.take_ops();
        registry.follow_meshes(
            ops, [&](std::uint32_t id) { held.erase(id); },
            [&](std::uint32_t id, const core::GpuMesh& mesh) { held[id] = mesh.positions; });
        registry.apply(ops, ++fence);
    };
    const std::vector<std::uint32_t> stage = model_file(3u, 4096u, 0x11u), next = model_file(3u, 4096u, 0x22u);
    const std::uint32_t own_indices[3] = {0u, 1u, 2u};
    const float own_vertices[9]{};
    NebulaFrameMesh own{};
    own.vertices = own_vertices;
    own.vertex_bytes = sizeof(own_vertices);
    own.stride = 12u;
    own.indices = own_indices;
    own.index_count = 3u;
    std::uint32_t first = 0u, second = 0u;
    const std::uint32_t model = registry.model_register(stage.data(), &first);
    const std::uint32_t single = registry.mesh_register(own);
    hand_over();
    passed &= expect(model != 0u && first != 0u && held.size() == 4u && held.contains(first + 2u) && held.contains(single),
                     "each mesh a list brings is wanted");
    const gpu::Address place = held[first];
    registry.model_free(model);
    registry.mesh_free(single);
    hand_over();  // the list that came with the frees: it may draw them still
    passed &= expect(held.size() == 4u, "a list's own frees are kept while it walks");
    std::uint32_t placed = 0u;
    registry.for_each_placed_mesh([&](std::uint32_t, const core::GpuMesh&) { ++placed; });
    passed &= expect(placed == 4u, "and are placed still");
    hand_over();  // the next list: the one before has walked for good
    passed &= expect(held.empty(), "a freed model's meshes are forgotten with it, as a mesh of its own is");
    placed = 0u;
    registry.for_each_placed_mesh([&](std::uint32_t, const core::GpuMesh&) { ++placed; });
    passed &= expect(placed == 0u, "a tracer started before their memory is given back is not told of them");
    registry.reclaim(fence);
    const std::uint32_t after = registry.model_register(next.data(), &second);
    hand_over();
    passed &= expect(after == model && second == first && held.size() == 3u && held[second] == place &&
                         core::RegistriesTests::byte_at(registry, held[second]) == 0x22u,
                     "another model in the same place, under the same ids, is wanted anew");
    registry.model_free(after);
    hand_over();
    hand_over();
    registry.reclaim(fence);
    // Registered beside the hand-over (a load's thread): told only once its bytes are written.
    constexpr std::uint32_t kBig = 96u << 20u;
    const std::vector<std::uint32_t> big = model_file(1u, kBig, 0x33u);
    for (unsigned round = 0; round < 4u && passed; ++round) {
        std::uint32_t id = 0u;
        std::thread load([&] { id = registry.model_register(big.data(), nullptr); });
        core::RegistryOps ops;
        while ((ops = registry.take_ops()).meshes.empty()) {
            std::this_thread::yield();
        }
        const gpu::Address at = ops.meshes.front().second.positions;
        passed &= expect(core::RegistriesTests::byte_at(registry, at + kBig - 1u) == 0x33u, "a model is told once its bytes are written");
        load.join();
        registry.apply(ops, ++fence);
        registry.model_free(id);
        hand_over();
        hand_over();
        registry.reclaim(fence);
    }
    registry.shutdown();
    return passed;
}
}
int main() {
    using namespace galaxy::render;
    bool passed = true;
    struct PatternFile { NebulaClipHeader header; std::uint32_t indices[3]; } pattern{};
    pattern.header.values_at = offsetof(PatternFile, indices);
    pattern.indices[0] = 0x01000001u; pattern.indices[1] = 0x80000001u; pattern.indices[2] = NEBULA_NONE32;
    NebulaClipTrack track{}; track.count = 3u; track.stride = NEBULA_TRACK_STEP;
    passed &= expect(nebula_clip_pattern_value(&pattern.header, &track, -1.0f) == 0x01000001u &&
                     nebula_clip_pattern_value(&pattern.header, &track, 1.1f) == 0x80000001u &&
                     nebula_clip_pattern_value(&pattern.header, &track, 4.0f) == NEBULA_NONE32,
                     "pattern sampling retains full-width indices and clamps endpoints");
    track.stride = NEBULA_TRACK_STEP_NEAREST;
    passed &= expect(nebula_clip_pattern_value(&pattern.header, &track, 0.6f) == 0x80000001u,
                     "nearest-frame pattern sampling retains full-width indices");
    TextureSampler mode{};
    mode.wrap_s = TexWrap::Repeat; mode.wrap_t = TexWrap::Mirror;
    mode.mag_linear = mode.min_linear = true; mode.mip = 2;
    mode.min_lod = 0.001f; mode.max_lod = 23.75f; mode.lod_bias = -7.12345f;
    const auto key = make_sampler_key(mode, 32);
    RenderConfig cfg{}; cfg.anisotropic_filtering = 1; cfg.texture_lod_bias = 0;
    const auto desc = build_sampler_desc_from_key(key, cfg);
    passed &= expect(desc.MinLOD == mode.min_lod && desc.MaxLOD == mode.max_lod && desc.MipLODBias == mode.lod_bias,
                     "LOD values survive to the native descriptor without byte ranges or fixed-point rounding");
    passed &= expect(desc.AddressU == D3D12_TEXTURE_ADDRESS_MODE_WRAP && desc.AddressV == D3D12_TEXTURE_ADDRESS_MODE_MIRROR,
                     "authored wrapping reaches the descriptor");
    cfg.anisotropic_filtering = 16;
    passed &= expect(build_sampler_desc_from_key(key, cfg).Filter == D3D12_FILTER_ANISOTROPIC,
                     "linear filtering between authored levels uses configured anisotropy");
    cfg.texture_lod_bias = 2u;
    const auto biased = build_sampler_desc_from_key(key, cfg);
    passed &= expect(biased.MaxAnisotropy == 16u && std::fabs(biased.MipLODBias - (key.lod_bias + 1.0f)) < 1e-6f,
                     "configured anisotropy and bias reach the descriptor");
    cfg.anisotropic_filtering = 1u;
    passed &= expect(build_sampler_desc_from_key(key, cfg).MaxAnisotropy == 1u,
                     "disabling anisotropy restores one sample");
    {
        // Levels drawn by hand: the level the game showed, whatever anisotropy and LOD bias the settings ask for.
        const auto drawn = make_sampler_key(mode, 32, 0.5f, false, true);
        RenderConfig sharp{}; sharp.anisotropic_filtering = 16u; sharp.texture_lod_bias = 2u;
        const auto drawn_desc = build_sampler_desc_from_key(drawn, sharp);
        passed &= expect(drawn_desc.Filter == D3D12_FILTER_MIN_MAG_MIP_LINEAR && drawn_desc.MaxAnisotropy == 1u &&
                             std::fabs(drawn_desc.MipLODBias - (mode.lod_bias - 0.5f)) < 1e-5f,
                         "levels drawn by hand take no anisotropy or settings bias, and their replacement's shift");
        // P-048: the frame's part of the bias is the programs', by kind: the key is the same at every frame height,
        // window and upscaler, so they make no new samplers.
        passed &= expect(sampler_frame_bias(mode, false, true) == SamplerFrameBias::lines &&
                             sampler_frame_bias(mode, true, false) == SamplerFrameBias::lines &&
                             sampler_frame_bias(mode, false, false) == SamplerFrameBias::scene,
                         "levels drawn by hand follow the frame's lines, the game's levels the scene's bias");
        auto flat = mode;
        flat.mip = 0;
        passed &= expect(sampler_frame_bias(flat, true, true) == SamplerFrameBias::none,
                         "a sampler without levels takes no frame bias");
        passed &= expect(make_sampler_key(mode, 32).lod_bias == mode.lod_bias,
                         "the game's levels keep the game's bias in the key, the scene's is the programs'");
    }
    auto unmipped = mode;
    unmipped.mip = 0; unmipped.max_lod = 0; unmipped.mag_linear = false;
    const auto unmipped_key = make_sampler_key(unmipped, 6u);
    passed &= expect(unmipped_key.max_lod == 0.0f && ((unmipped_key.filter >> 5u) & 7u) == 4u,
                     "a sampler without mip filtering keeps to the first level, whatever levels the texture has");
    const auto a = make_sampler_slot_key(key, cfg);
    auto biased_key = key;
    biased_key.lod_bias += 0.0001f;
    const auto b = make_sampler_slot_key(biased_key, cfg);
    auto maximum_cfg = cfg;
    maximum_cfg.anisotropic_filtering = 16u;
    maximum_cfg.texture_lod_bias = 8u;
    auto excessive_cfg = maximum_cfg;
    excessive_cfg.anisotropic_filtering = 100u;
    excessive_cfg.texture_lod_bias = 100u;
    passed &= expect(make_sampler_slot_key(key, maximum_cfg) == make_sampler_slot_key(key, excessive_cfg),
                     "cache equality follows device-clamped settings");
    passed &= expect(!(a == b) && !(make_sampler_slot_key(biased_key, maximum_cfg) == b),
                     "cache identity includes the sampler and live configuration");
    struct SameBucket { std::size_t operator()(const SamplerSlotKey&) const { return 0; } };
    std::unordered_map<SamplerSlotKey, unsigned, SameBucket> collisions;
    collisions.emplace(a, 1); collisions.emplace(b, 2);
    passed &= expect(collisions.size() == 2 && collisions.at(b) == 2,
                     "sub-fixed-point LOD changes remain distinct under hash collisions");
    SamplerSlotCache cache;
    const auto first = cache.get_or_allocate(a);
    const auto again = cache.get_or_allocate(a);
    passed &= expect(first.created && !again.created && first.index == again.index, "slots are reused by complete identity");
    passed &= expect(first.index == kSamplerReservedSlots, "the first slot follows the reserved ones");
    auto changed = a;
    unsigned previous = first.index;
    for (unsigned i = 0; i < 3000; ++i) {
        changed.sampler.lod_bias = static_cast<float>(i);
        const auto allocation = cache.get_or_allocate(changed);
        passed &= expect(allocation.index >= kSamplerReservedSlots, "no sampler takes the default slot");
        passed &= expect(allocation.created && allocation.index == previous + 1u, "each new sampler takes the next slot");
        previous = allocation.index;
    }
    passed &= expect(cache.used() == previous + 1u && cache.used() > kSamplerHeapSlots,
                     "the cache counts past the array: the renderer starts again before it is full");
    cache.reset();
    passed &= expect(cache.get_or_allocate(a).index == kSamplerReservedSlots, "reset reclaims slot space");
    {
        // P-056, P-066, P-061: the samplers start again between frames beside the ones in flight, and nothing waits. A
        // fake renderer records frame n in slot n % 2 and releases the slot first, as begin_frame does after its fence;
        // its arrays and samplers are owners that count their destruction, and a GPU wait would count in `waits`.
        struct Fake {
            int waits = 0;
            int arrays_made = 0;
            int arrays_destroyed = 0;
            int in_use = -1;
            std::size_t samplers = 0u;
            std::size_t samplers_destroyed = 0u;
            [[nodiscard]] std::size_t samplers_made() const noexcept { return samplers; }
            void make_samplers(core::RetireRing& ring, unsigned slot, std::uint32_t, bool all) {
                if (in_use >= 0) {
                    ring.retire(slot, [this] { ++arrays_destroyed; });
                }
                if (all) {
                    ring.retire(slot, [this, n = samplers] { samplers_destroyed += n; });
                    samplers = 0u;
                }
                in_use = arrays_made++;
            }
        } fake;
        core::RetireRing ring(2u);
        SamplerSlotCache slots;
        std::uint32_t config = 0u;
        bool ready = false;
        std::uint32_t generation = 0u;
        constexpr unsigned room = 512u;
        constexpr std::size_t crowd = 64u;
        unsigned frame = 0u;
        bool restarted = false;
        const auto next_frame = [&](std::uint32_t settings) {
            const unsigned slot = frame++ % 2u;
            ring.release(slot);
            restarted = false;
            return core::renew_samplers(fake, ring, slot, {&slots, config, ready, generation}, settings, kSamplerHeapSlots,
                                        room, crowd, &restarted);
        };
        passed &= expect(next_frame(5u) && !restarted && fake.in_use == 0 && generation == 1u && config == 5u,
                         "the first frame makes the first array");
        passed &= expect(!next_frame(5u) && fake.arrays_made == 1, "the same settings with room keep the array");
        auto filled = a;
        for (unsigned i = 0; slots.used() + room <= kSamplerHeapSlots; ++i) {
            filled.sampler.lod_bias = 1000.0f + static_cast<float>(i);
            (void)slots.get_or_allocate(filled);
        }
        passed &= expect(next_frame(5u) && restarted && fake.in_use == 1 && slots.used() == kSamplerReservedSlots &&
                             generation == 2u,
                         "a nearly full array is replaced by a new one, and the slots start again");
        passed &= expect(fake.arrays_destroyed == 0, "the old array lives on in the frame that replaced it");
        passed &= expect(!next_frame(5u) && fake.arrays_destroyed == 0, "the other slot's release keeps it");
        passed &= expect(!next_frame(5u) && fake.arrays_destroyed == 1, "its own slot's next release destroys it, once");
        passed &= expect(next_frame(9u) && config == 9u && fake.in_use == 2 && fake.arrays_destroyed == 1,
                         "new settings make a new array beside the old one");
        fake.samplers = crowd;
        passed &= expect(next_frame(9u) && fake.samplers == 0u && fake.samplers_destroyed == 0u && fake.arrays_made == 4,
                         "as many samplers as the device should keep start again beside the old ones");
        (void)next_frame(9u);
        (void)next_frame(9u);
        passed &= expect(fake.samplers_destroyed == crowd && fake.arrays_destroyed == 3 && ring.count() == 0u,
                         "the samplers given up are destroyed after their slot's fence");
        passed &= expect(fake.waits == 0, "nothing waits for the GPU");
    }
    {
        // P-293: a frame that makes more new samplers than the array has left draws the rest with near ones and throws
        // nothing; the made ones keep their slots, and the next frame starts the array again with the asked ones made.
        constexpr unsigned limit = 64u;
        SamplerSlotCache full;
        auto made = a;
        made.sampler.min_lod = 0.0f;
        made.sampler.max_lod = 8.0f;
        unsigned last_index = 0u;
        for (unsigned i = 0; full.used() < limit; ++i) {
            made.sampler.lod_bias = static_cast<float>(i);
            const auto allocation = full.get_within(made, limit);
            passed &= expect(allocation.created && !allocation.stand_in && allocation.index < limit, "a slot is made while there is room");
            last_index = allocation.index;
        }
        auto asked = made;
        asked.sampler.lod_bias = 2.25f;  // nearest the one made with a bias of 2
        const auto nearest = full.get_within(asked, limit);
        made.sampler.lod_bias = 2.0f;
        const auto two = full.get_within(made, limit);
        passed &= expect(nearest.stand_in && !nearest.created && nearest.index == two.index && full.used() == limit,
                         "a full array gives the made sampler of the same filter with the nearest bias, and makes nothing");
        asked.sampler.lod_bias = 1000.0f;
        const auto far_bias = full.get_within(asked, limit);
        passed &= expect(far_bias.stand_in && far_bias.index == last_index, "past the last bias made, the last one is nearest");
        auto other_filter = asked;
        other_filter.sampler.filter ^= 16u;
        const auto fallback = full.get_within(other_filter, limit);
        passed &= expect(fallback.stand_in && fallback.index == kSamplerReservedSlots - 1u,
                         "no made sampler of the same filter: the default sampler's slot");
        auto other_settings = made;
        other_settings.config ^= 1u;
        passed &= expect(full.get_within(other_settings, limit).index == kSamplerReservedSlots - 1u,
                         "a made sampler of other settings is never given");
        passed &= expect(!two.stand_in && !two.created, "a made sampler is found as before");
        passed &= expect(full.nears() == 4u && full.get_within(asked, limit).stand_in, "a near key is not kept, so it is asked again");
        unsigned within = 0u;
        for (unsigned i = 0; i < 4u * kSamplerHeapSlots; ++i) {
            asked.sampler.max_lod = static_cast<float>(i) * 0.5f;
            within += full.get_within(asked, limit).index < limit ? 1u : 0u;
        }
        passed &= expect(within == 4u * kSamplerHeapSlots, "every slot given lies inside the array, however many are asked");
        full.reset();
        const auto renewed = full.get_within(asked, limit);
        passed &= expect(renewed.created && !renewed.stand_in && full.nears() == 0u, "after the array starts again the asked one is made");
    }
    {
        // A bound table's key: its length and settings count.
        const SamplerKey two[2] = {key, biased_key};
        const auto table = make_sampler_table_key(two, 2u, cfg);
        passed &= expect(!(table == make_sampler_table_key(two, 1u, cfg)) && !(table == make_sampler_table_key(two, 2u, maximum_cfg)) &&
                             table == make_sampler_table_key(two, 2u, cfg),
                         "a bound table's identity includes its length and live configuration");
    }
    Microsoft::WRL::ComPtr<ID3D12Device> device;
    passed &= expect(SUCCEEDED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device))), "descriptor test device");
    if (device) {
        DescriptorRing ring;
        const UINT increment = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        passed &= expect(ring.initialize(device.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 16u, 2u, 32u, 8u), "small descriptor heap");
        const auto p0 = ring.allocate_persistent(16u);
        const auto p1 = ring.allocate_persistent(16u);
        passed &= expect(p0.index == 0u && p1.index == 16u, "persistent descriptors are named by their index in the persistent region");
        ring.begin_frame(0);
        const auto t0 = ring.allocate(16u);
        passed &= expect(t0.gpu.ptr == ring.gpu_at(32u).ptr, "a frame segment follows the persistent region");
        // A full persistent region doubles: the earlier descriptors keep their indices and the frame segments move up.
        const auto heap_before = ring.heap();
        const auto p2 = ring.allocate_persistent(1u);
        passed &= expect(p2.index == 32u && ring.persistent_capacity() >= 33u && ring.heap() != heap_before,
                         "a full persistent region grows into a new heap");
        passed &= expect(p0.index == 0u && ring.persistent_cpu(p0.index).ptr != 0u && ring.persistent_cpu(p1.index).ptr != 0u,
                         "the earlier persistent descriptors keep their indices");
        passed &= expect(ring.take_replaced().size() == 1u, "the replaced heap is handed back");
        passed &= expect(ring.take_replaced().empty(), "a heap handed back is not kept (P-029)");
        // A full frame segment doubles into a new heap: this frame's tables so far move with it, at the same place in
        // the segment.
        const auto heap_full = ring.heap();
        const auto t1 = ring.allocate(1u);
        passed &= expect(ring.heap() != heap_full && t1.gpu.ptr == ring.gpu_at(ring.persistent_capacity() + 16u).ptr,
                         "a full frame segment grows into a new heap and keeps the frame's tables");
        passed &= expect(ring.take_replaced().size() == 1u, "the heap the segment outgrew is handed back");
        ring.begin_frame(1);
        const auto t2 = ring.allocate(16u);
        passed &= expect(t2.gpu.ptr != t0.gpu.ptr, "another frame slot never overwrites in-flight descriptors");
        ring.flush();
        const auto p1_before = ring.gpu_at(p1.index).ptr - ring.texture_gpu_start().ptr;
        ID3D12DescriptorHeap* const first_heap = ring.heap();
        auto replaced = ring.resize_textures(24u);
        passed &= expect(replaced.Get() == first_heap && ring.heap() != first_heap && ring.texture_slots() == 24u,
                         "a larger texture region replaces the heap and returns the old one");
        passed &= expect(ring.gpu_at(p1.index).ptr - ring.texture_gpu_start().ptr == p1_before + 16u * increment,
                         "a persistent index keeps its place in the ring part when the heap is replaced");
        passed &= expect(!ring.resize_textures(24u), "a region that is not larger changes nothing");
    }
    {
        // A draw's pipeline that is not made is never built on the draw's thread (Pipelines::missing; an empty entry's build
        // would be refused and counted in failures): null, counted once, and queued for the workers. No worker runs here.
        // Before play (no picture with a scene) the draw waits for its worker instead, and is let go when the workers stop.
        const core::PipelineEntry missing{};
        const std::uint64_t narrow = 0xFFFF0000u;
        const std::uint64_t wide = (std::uint64_t{1} << 32u) | 0xFFFF0000u;
        {
            core::Pipelines starting;
            std::atomic<bool> returned{false};
            std::thread draw([&] {
                (void)starting.get(narrow, missing, 0, 0);
                returned.store(true);
            });
            for (int i = 0; i < 2000 && starting.misses() == 0u; ++i) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            const bool waited = starting.misses() == 1u && starting.pending() == 1u && !returned.load();
            starting.shutdown();
            draw.join();
            passed &= expect(waited && returned.load() && starting.failures() == 0u,
                             "before play a draw waits for its missing pipeline's worker, and is let go when the workers stop");
        }
#if defined(_WIN32)
        {
            // DUO1/F-003: the workers start at the lowest priority, and a draw that waits for its pipeline raises every one to
            // the normal priority: beside a busy machine's threads none was free, or run at all, to take the draw's job.
            const auto threads = [] {
                std::vector<DWORD> ids;
                const HANDLE all = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0u);
                THREADENTRY32 entry{};
                entry.dwSize = sizeof(entry);
                for (BOOL more = Thread32First(all, &entry); more != FALSE; more = Thread32Next(all, &entry)) {
                    if (entry.th32OwnerProcessID == GetCurrentProcessId()) ids.push_back(entry.th32ThreadID);
                }
                (void)CloseHandle(all);
                return ids;
            };
            // True when every worker stands at the lowest priority until `wait` waits for them, and at the normal one then.
            const auto raised_by = [&threads](const auto& wait) {
                const std::vector<DWORD> before = threads();
                core::Pipelines pipelines;
                pipelines.initialize(nullptr, {}, nullptr);
                std::vector<DWORD> workers;
                for (const DWORD id : threads()) {
                    if (std::find(before.begin(), before.end(), id) == before.end()) workers.push_back(id);
                }
                const auto all_at = [&workers](int priority) {
                    return std::all_of(workers.begin(), workers.end(), [priority](DWORD id) {
                        const HANDLE thread = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, id);
                        const int now = thread != nullptr ? GetThreadPriority(thread) : THREAD_PRIORITY_ERROR_RETURN;
                        if (thread != nullptr) (void)CloseHandle(thread);
                        return now == priority;
                    });
                };
                bool lowest = false;
                for (int i = 0; i < 2000 && !lowest; ++i) {
                    lowest = all_at(THREAD_PRIORITY_LOWEST);
                    if (!lowest) std::this_thread::sleep_for(std::chrono::milliseconds(1));
                }
                const bool waited = wait(pipelines);
                const bool raised = all_at(THREAD_PRIORITY_NORMAL);
                pipelines.shutdown();
                return !workers.empty() && lowest && waited && raised;
            };
            passed &= expect(raised_by([&](core::Pipelines& of) { return of.get(narrow, missing, 0, 0) == nullptr && of.misses() == 1u; }),
                             "a draw that waits for its pipeline raises every worker from the lowest priority to the normal one");
            passed &= expect(raised_by([](core::Pipelines& of) {
                                 of.set_hurried(true);
                                 return true;
                             }),
                             "a load or a start that waits for the pipelines raises every worker at once, not at its next job");
            // Raised before the workers have begun to run: none may lower itself after that and stay there.
            bool kept = true;
            for (int round = 0; round < 12 && kept; ++round) {
                const std::vector<DWORD> before = threads();
                core::Pipelines starting;
                starting.initialize(nullptr, {}, nullptr);
                starting.set_hurried(true);
                std::this_thread::sleep_for(std::chrono::milliseconds(60));  // each has begun by then
                for (const DWORD id : threads()) {
                    const HANDLE thread = std::find(before.begin(), before.end(), id) == before.end()
                                              ? OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, id) : nullptr;
                    if (thread != nullptr) {
                        kept = kept && GetThreadPriority(thread) == THREAD_PRIORITY_NORMAL;
                        (void)CloseHandle(thread);
                    }
                }
                starting.shutdown();
            }
            passed &= expect(kept, "a worker raised before it has begun to run does not lower itself after");
        }
#endif
        core::Pipelines pipelines;
        pipelines.scene_drawn();
        pipelines.picture_shown();
        const bool left_out = pipelines.get(narrow, missing, 0, 0) == nullptr && pipelines.get(wide, missing, 0, 0) == nullptr;
        passed &= expect(left_out && pipelines.misses() == 2u && pipelines.pending() == 2u && pipelines.failures() == 0u,
                         "a missing pipeline is left out, counted and queued, never built by the draw");
        passed &= expect(pipelines.misses() == 2u, "pipeline IDs past 32 bits reach separate cache cells");
        const bool missed_again = pipelines.get(narrow, missing, 0, 0) == nullptr && pipelines.get(narrow, missing, 8, 0) == nullptr;
        passed &= expect(missed_again && pipelines.misses() == 3u && pipelines.pending() == 3u && pipelines.failures() == 0u,
                         "a form missed again is neither counted nor queued again; another target kind of the id is its own form");
        // With fixed steps a draw waits for its pipeline's worker; when the workers stop it is let go with none.
        pipelines.set_wait_for_missing(true);
        pipelines.shutdown();
        const bool stopped = pipelines.get(narrow, missing, 0, 0) == nullptr && pipelines.get(narrow, missing, 0, 0) == nullptr;
        passed &= expect(stopped && pipelines.failures() == 0u, "a draw that waits for its pipeline is let go when the workers stop");
        passed &= expect(pipelines.later() == 0u, "no form is left for a load where none was prepared");
        pipelines.shutdown();
    }
    {
        // A texture target's form the start left in the driver's cache is a short load: in play its first draw waits for it, so
        // no picture lacks it (a stage's first pictures did, up to some hundred draws an hour). Every other form is left out.
        core::Pipelines pipelines;
        pipelines.scene_drawn();
        pipelines.picture_shown();
        const core::PipelineEntry entry{};
        (void)pipelines.get(7u, entry, 0u, 0u);
        (void)pipelines.get(8u, entry, 0u, 0u);
        core::PipelinesTests::left(pipelines, 7u);
        const bool others = pipelines.get(7u, entry, 0u, 1u) == nullptr && pipelines.get(8u, entry, kSceneVariantTarget, 0u) == nullptr &&
                            pipelines.misses() == 4u;
        std::atomic<bool> returned{false};
        gpu::Pipeline* drawn_with = nullptr;
        std::thread draw([&] {
            drawn_with = pipelines.get(7u, entry, kSceneVariantTarget, 0u);
            returned.store(true);
        });
        for (int i = 0; i < 2000 && pipelines.misses() == 4u && !returned.load(); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        const bool waited = !returned.load();
        core::PipelinesTests::loaded(pipelines, 7u);
        draw.join();
        passed &= expect(waited && drawn_with != nullptr, "in play the first draw of a form left in the driver's cache waits for its load");
        passed &= expect(others, "in play a draw of any other form that is not made is left out, and waits for nothing");
        pipelines.shutdown();
    }
    {
        // prepare() queues no form that is made, at each of its three places: the listed form, the visibility forms, and the
        // narrow variant's motion forms beside the wide one's. The others are queued and counted
        // as before, and a draw's miss of a form not made still is. No worker runs here.
        auto entry = std::make_shared<core::PipelineEntry>();
        entry->desc.state = NEBULA_STATE_COLOR_WRITE | NEBULA_BLEND_REPLACE | (1u << 10u);  // motion form 1
        const auto queued = [&entry](std::initializer_list<std::pair<unsigned, unsigned>> made, const std::vector<unsigned>& variants,
                                     bool motion, bool traced) {
            core::Pipelines pipelines;
            pipelines.set_vis_forms(traced);
            for (const auto& [variant, aux] : made) core::PipelinesTests::made(pipelines, 7u, variant, aux);
            pipelines.prepare({{7u, entry}, {8u, entry}}, variants, motion, false, false, false, true);  // 8: none of its forms made
            const std::pair<std::uint32_t, std::uint32_t> counted{pipelines.pending(), pipelines.later()};
            pipelines.shutdown();
            return counted;
        };
        using Counted = std::pair<std::uint32_t, std::uint32_t>;
        constexpr unsigned wide = kSceneVariantHdr;
        const unsigned vis = aux_with_vis(1u);
        passed &= expect(queued({}, {0u}, false, false) == Counted{2u, 0u} && queued({{0u, 0u}}, {0u}, false, false) == Counted{1u, 0u},
                         "a listed form that is made is not queued again");
        passed &= expect(queued({}, {0u}, false, true) == Counted{4u, 0u} && queued({{0u, vis}}, {0u}, false, true) == Counted{3u, 0u},
                         "nor is a visibility form");
        passed &= expect(queued({}, {0u, wide}, true, true) == Counted{8u, 2u},
                         "the visibility forms come beside the raster's own motion forms, the wide variant's alone");
        passed &= expect(queued({}, {0u, wide}, true, false) == Counted{6u, 2u} &&
                             queued({{0u, 1u}}, {0u, wide}, true, false) == Counted{6u, 1u} &&
                             queued({{wide, 1u}}, {0u, wide}, true, false) == Counted{5u, 2u},
                         "nor a motion form, the wide variant's or the narrow one's left for a load");
        {
            core::Pipelines pipelines;
            pipelines.set_vis_forms(true);
            pipelines.prepare({{7u, entry}}, {0u}, true, false, false, false, true);
            pipelines.prepare({{8u, entry}}, {0u}, true, false, false, false, false);
            passed &= expect(pipelines.vis_left() == 2u && core::PipelinesTests::ends_with_vis(pipelines, 2u),
                             "a later list's raster forms go before the traced ones still queued");
            pipelines.shutdown();
        }
        {
            // Every settings whose whole list was made is told to the targets file, the start's and those changed to in play;
            // none whose list is not whole.
            core::Pipelines pipelines;
            const std::vector<core::Pipelines::Prepared> list{{7u, entry}, {8u, entry}};
            pipelines.prepare(list, {0u}, false, false, false, false, true);
            core::PipelinesTests::done(pipelines, 1u);
            const bool not_yet = core::PipelinesTests::whole(pipelines) == 0u;
            core::PipelinesTests::done(pipelines, 1u);
            passed &= expect(not_yet && core::PipelinesTests::whole(pipelines) == 1u, "a settings is whole with its list's last pipeline");
            pipelines.prepare({{9u, entry}}, {wide}, false, false, false, false, false);
            core::PipelinesTests::done(pipelines, pipelines.pending());
            passed &= expect(core::PipelinesTests::whole(pipelines) == 1u, "a few pipelines registered since make no settings whole");
            pipelines.prepare(list, {wide}, false, false, false, false, true);
            pipelines.prepare(list, {0u}, false, false, false, false, true);
            core::PipelinesTests::done(pipelines, pipelines.pending());
            passed &= expect(core::PipelinesTests::whole(pipelines) == 2u, "settings changed in play are whole too, and named once");
            for (const std::uint32_t id : {7u, 8u}) core::PipelinesTests::made(pipelines, id, kSceneVariantTarget, 0u);
            pipelines.prepare(list, {kSceneVariantTarget}, false, false, false, false, true);
            passed &= expect(pipelines.pending() == 0u && core::PipelinesTests::whole(pipelines) == 3u, "and settings whose every form is made already");
            pipelines.shutdown();
        }
        for (const bool warm : {false, true}) {
            // Ray tracing turned on in play: 9 has been drawn, 7 and 8 have not.
            core::Pipelines pipelines;
            pipelines.scene_drawn();
            pipelines.picture_shown();
            for (const std::uint32_t id : {7u, 8u, 9u}) core::PipelinesTests::made(pipelines, id, 0u, 0u);
            (void)pipelines.get(9u, *entry, 0u, 0u);
            if (warm) core::PipelinesTests::warm(pipelines);
            pipelines.set_vis_forms(true);
            pipelines.prepare({{7u, entry}, {8u, entry}, {9u, entry}}, {0u}, false, false, false, false, true);
            const std::uint32_t each = pipelines.vis_left() / 3u;
            passed &= expect(each != 0u && pipelines.vis_left() == 3u * each && pipelines.vis_needed() == (warm ? each : 3u * each) &&
                                 core::PipelinesTests::queued_id(pipelines, 0u) == (warm ? 9u : 7u),
                             "turned on in play with a warm cache, the tracer waits for the drawn forms alone, and they come first");
            pipelines.shutdown();
        }
        core::Pipelines full;
        full.scene_drawn();
        full.picture_shown();
        core::PipelinesTests::made(full, 7u, 0u, 0u);
        full.prepare({{7u, entry}}, {0u}, false, false, false, false, true);
        const bool none = full.pending() == 0u && full.later() == 0u;
        const bool stood_in = full.get(7u, *entry, 0u, 2u, true) == nullptr && full.misses() == 0u && full.pending() == 1u;
        const bool missed = full.get(7u, *entry, 0u, 1u) == nullptr && full.misses() == 1u && full.pending() == 2u;
        passed &= expect(none && missed, "with every form made nothing is queued, and a draw's miss of another still is");
        passed &= expect(stood_in, "a form another draw stands in for is asked for and not counted as missed");
        full.shutdown();
    }
    {
        // The present gate (Direct3D 12): a Present waits for a creation in flight and runs alone; in play (no load waiting
        // for its pipelines) each such wait is counted and logged, during a load it is not.
        core::PresentGate gate;
        const auto held_present = [&gate](bool in_play) {
            gate.set_in_play(in_play);
            gate.begin_creation();
            std::atomic<bool> presented{false};
            std::thread present([&] {
                gate.begin_present();
                presented.store(true);
                gate.end_present();
            });
            bool held = false;
            for (int i = 0; i < 2000 && !held; ++i) {
                held = gate.present_held();
                if (!held) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            const bool waited = held && !presented.load();
            gate.end_creation();
            present.join();
            return waited && presented.load();
        };
        passed &= expect(held_present(false) && gate.play_waits() == 0u, "a Present held during a load is not play's");
        passed &= expect(held_present(true) && gate.play_waits() == 1u, "a Present held in play is counted");
        gate.begin_present();
        gate.end_present();
        passed &= expect(gate.play_waits() == 1u, "a Present with no creation in flight does not wait");
        {
            // gold6 playtest: in play no more than kInPlayBackground creations nothing waits for are in flight, so a Present
            // finds a few, not the whole crew (30 held one 150 ms); one a draw or a load waits for is never held back, and
            // out of play none is.
            core::PresentGate limited;
            limited.set_in_play(true);
            for (unsigned i = 0; i < 2u; ++i) limited.begin_creation();  // the limit: two
            std::atomic<bool> third{false};
            std::thread background([&] {
                limited.begin_creation();
                third.store(true);
                limited.end_creation();
            });
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
            const bool held_back = !third.load();
            std::atomic<bool> waited_done{false};
            std::thread waited([&] {
                const core::CreationWaitedFor waiting(true);
                limited.begin_creation();
                waited_done.store(true);
                limited.end_creation();
            });
            waited.join();
            passed &= expect(held_back && waited_done.load() && !third.load(),
                             "in play a third background creation waits; one something waits for does not");
            limited.end_creation();
            background.join();
            passed &= expect(third.load(), "the held one starts once one ends");
            limited.end_creation();
            passed &= expect(limited.background_in_flight() == 0u, "and none is left counted");
            limited.set_in_play(false);
            for (unsigned i = 0; i < 6u; ++i) limited.begin_creation();
            passed &= expect(limited.background_in_flight() == 6u, "out of play there is no limit");
            for (unsigned i = 0; i < 6u; ++i) limited.end_creation();
        }
        {
            // TO-PEER 33: out of play a Present waits for a long creation only so long, then is not made, and a creation
            // asked meanwhile is not held by it; one made within the bound presents; none in flight presents at once.
            core::PresentGate bounded;
            bounded.set_in_play(false);
            passed &= expect(bounded.begin_present_within(std::chrono::milliseconds(20)), "a Present with no creation in flight runs");
            bounded.end_present();
            bounded.begin_creation();  // the long one: a tracer's pass on a cold driver cache
            const auto began = std::chrono::steady_clock::now();
            const bool made = bounded.begin_present_within(std::chrono::milliseconds(20));
            const auto waited = std::chrono::steady_clock::now() - began;
            passed &= expect(!made && waited >= std::chrono::milliseconds(15) && waited < std::chrono::seconds(2) &&
                                 bounded.presents_skipped() == 1u,
                             "out of play, a Present held past its bound by a creation is not made");
            std::atomic<bool> second{false};
            std::thread other([&] {
                bounded.begin_creation();  // a Present not made leaves no Present due: this starts at once
                second.store(true);
                bounded.end_creation();
            });
            other.join();
            passed &= expect(second.load() && !bounded.present_held(), "a creation asked after a Present not made is not held");
            std::thread ending([&] {
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
                bounded.end_creation();
            });
            const bool within = bounded.begin_present_within(std::chrono::seconds(5));
            ending.join();
            passed &= expect(within && bounded.presents_skipped() == 1u, "a creation that ends within the bound lets the Present run");
            bounded.end_present();
        }
#if defined(_WIN32)
        // P-333: a Present held by a creation on a lowered worker raises it to the normal priority for the wait, and the
        // worker is told when its creation ends; a worker already at the normal priority is left as it is and not told.
        const auto raised_by_present = [](bool lowered, int& during) {
            core::PresentGate raising;
            std::atomic<int> stage{0};
            bool told = false;
            std::thread creator([&] {
                if (lowered) galaxy::host::lower_current_thread_priority();
                raising.begin_creation();
                stage.store(1);
                while (stage.load() != 2) std::this_thread::sleep_for(std::chrono::milliseconds(1));
                during = GetThreadPriority(GetCurrentThread());
                raising.end_creation();
                told = core::take_present_raise() && !core::take_present_raise();
            });
            while (stage.load() != 1) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            std::thread present([&] {
                raising.begin_present();
                raising.end_present();
            });
            // Held means begin_present is in its wait: the raise came before it, under the gate's lock.
            for (int i = 0; i < 2000 && !raising.present_held(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            stage.store(2);
            creator.join();
            present.join();
            return told;
        };
        int during_lowered = THREAD_PRIORITY_ERROR_RETURN, during_normal = THREAD_PRIORITY_ERROR_RETURN;
        const bool told_lowered = raised_by_present(true, during_lowered);
        passed &= expect(told_lowered && during_lowered == THREAD_PRIORITY_NORMAL,
                         "a Present waiting for a lowered worker's creation raises it to the normal priority and tells it");
        const bool told_normal = raised_by_present(false, during_normal);
        passed &= expect(!told_normal && during_normal == THREAD_PRIORITY_NORMAL,
                         "a worker already at the normal priority is not told of a raise");
#endif
    }
    {
        // texture_table: one id per list content, from the lookup or this thread's remembered answer alike.
        NebulaFrameTexture la[2]{}, lb[2]{}, wide[9]{};
        la[0].texture = 5u; la[1].texture = 6u; la[1].lod_bias = -0.5f;
        lb[0] = la[0]; lb[1] = la[1]; lb[1].wrap_s = 1u;
        for (std::uint32_t i = 0; i < 9u; ++i) wide[i].texture = 10u + i;
        core::Registries regs, other;
        const std::uint32_t ta = regs.texture_table(la, 2u);
        const std::uint32_t tb = regs.texture_table(lb, 2u);
        passed &= expect(ta != 0u && tb != 0u && ta != tb, "lists differing in one sampler field are two tables");
        passed &= expect(regs.texture_table(la, 2u) == ta && regs.texture_table(lb, 2u) == tb && regs.texture_table(la, 2u) == ta,
                         "a list asked again is the same table");
        passed &= expect(regs.texture_table(la, 1u) != ta && regs.texture_table(la, 1u) == regs.texture_table(la, 1u),
                         "a shorter list is its own table");
        const std::uint32_t tw = regs.texture_table(wide, 9u);
        passed &= expect(regs.texture_table(wide, 9u) == tw, "a list longer than the remembered ones is found by the lookup");
        passed &= expect(regs.texture_table(nullptr, 0u) == regs.texture_table(nullptr, 0u), "the empty list is one table");
        const std::uint32_t sb = other.texture_table(lb, 2u);
        passed &= expect(sb == 1u && other.texture_table(la, 2u) == 2u && regs.texture_table(lb, 2u) == tb,
                         "each registries object keeps its own ids on one thread");
        std::vector<gpu::Table> retired;
        const std::uint32_t freed[] = {6u};
        regs.forget_textures(freed, retired);
        const std::uint32_t anew = regs.texture_table(la, 2u);
        passed &= expect(anew != ta && anew != tb && regs.texture_table(la, 2u) == anew,
                         "a list dropped with its texture is registered anew, not answered from memory");
        const auto ops = regs.take_ops();
        passed &= expect(ops.tables.size() == 6u, "every new table reaches the render thread once");
    }
    if (device) {
        TextureBackend backend;
        passed &= expect(backend.initialize(device.Get(), 65536u), "texture view page setup");
        backend.ensure_view(70000u);
        passed &= expect(backend.srv_cpu(0).ptr != backend.srv_cpu(70000u).ptr, "texture views grow beyond 65536 without overwriting a live view");
        backend.shutdown();
        DeviceGate gate;
        gate.set_device(device.Get());
        core::Registries registry;
        registry.initialize(device.Get(), gate);
        constexpr std::uint32_t rows = 70000;
        std::vector<std::array<float, 4>> large_rows(rows * 2u);
        large_rows.back()[3] = 42.0f;
        const auto slot = registry.material_register(reinterpret_cast<const float (*)[4]>(large_rows.data()), rows, rows);
        const auto operations = registry.take_ops();
        passed &= expect(slot != NEBULA_NONE32 && operations.slots.size() == 1u && registry.memory_bytes() >= std::uint64_t{rows} * 32u,
                         "one material can exceed the initial page without overwriting its allocation");
        if (operations.slots.size() == 1u) {
            const auto& allocation = operations.slots.front();
            const std::uint64_t bytes = std::uint64_t{rows} * 16u;
            passed &= expect(allocation.vertex_rows != 0u && allocation.pixel_rows != 0u &&
                (allocation.vertex_rows + bytes <= allocation.pixel_rows || allocation.pixel_rows + bytes <= allocation.vertex_rows),
                "oversized vertex and pixel constant ranges do not overlap");
        }
        registry.shutdown();
        passed &= level_copies(device.Get());
        passed &= followed_meshes(device.Get());
        passed &= traced_maps(device.Get());
        passed &= alpha_only_forms(device.Get());
        UploadRing ring;
        constexpr std::size_t initial = 1u << 20u, requested = 2u << 20u;
        passed &= expect(ring.initialize(device.Get(), "preflight-test", UploadRing::budget(initial, 2u), 2u, initial), "upload ring setup");
        ring.require_frame_bytes(requested);
        passed &= expect(ring.wants_growth(), "an oversized first frame requests growth before allocation");
        const auto grown = ring.grown_capacity(2u);
        passed &= expect(grown > initial && ring.initialize(device.Get(), "preflight-test", UploadRing::budget(grown, 2u), 2u, grown), "oversized first frame receives a larger ring");
        ring.begin_frame(0u);
        passed &= expect(ring.allocate(requested, 256u).cpu != nullptr && !ring.spilled(), "the first oversized frame fits its segment without a spill failure");
        {
            // A ring without chunks, past its segment and spill: try_allocate answers empty and takes nothing; allocate throws.
            const std::size_t cursor = ring.cursor();
            const UploadRing::Allocation refused = ring.try_allocate(ring.total_bytes() + 1u, 256u);
            passed &= expect(refused.cpu == nullptr && refused.gpu == 0u && refused.resource == nullptr && ring.cursor() == cursor &&
                                 !ring.spilled(),
                             "try_allocate past the segment and the spill is empty and consumes nothing");
            passed &= expect(ring.try_allocate(16u, 3u).cpu == nullptr, "try_allocate with a bad alignment is empty");
            bool threw = false;
            try {
                (void)ring.allocate(ring.total_bytes() + 1u, 256u);
            } catch (const std::runtime_error&) {
                threw = true;
            }
            passed &= expect(threw && ring.cursor() == cursor, "allocate past the segment and the spill still throws");
            const UploadRing::Allocation fits = ring.try_allocate(256u, 256u);
            passed &= expect(fits.cpu != nullptr && ring.cursor() == fits.offset + 256u, "try_allocate places what fits as allocate does");
        }
        ring.reset();
        {
            // R-009: a frame over half the budget that still fits grows the ring on a worker, the old buffer serving until
            // the new one is taken at a boundary (made on the render thread it held a picture past its refresh); one that
            // would fit neither its segment nor the spill grows it at once.
            UploadRing room;
            const std::size_t budget = UploadRing::budget(initial, 2u);
            passed &= expect(room.initialize(device.Get(), "preflight-room", budget, 2u, initial), "upload ring setup for room");
            const UploadRingSlot slots[] = {{&room, "preflight-room", 2u, true}};
            std::vector<gpu::BufferRef> old;
            bool failed = false;
            room.require_frame_bytes(budget * 3u / 4u);
            passed &= expect(room.wants_growth() && !room.must_grow_now(), "a frame over half the budget: growth, not at once");
            passed &= expect(!remake_upload_rings(device.Get(), slots, false, failed, old) && room.making() &&
                                 room.capacity() == initial && old.empty(),
                             "a frame over half the budget: the new buffer is made on a worker, the old one serves");
            bool taken = false;
            for (int i = 0; i < 2000 && !taken; ++i) {
                taken = remake_upload_rings(device.Get(), slots, false, failed, old);
                if (!taken) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                }
            }
            passed &= expect(taken && !room.making() && room.capacity() > initial && old.size() == 1u && !failed,
                             "the worker's buffer is taken at a later boundary, the old one retired");
            const std::size_t grown_budget = room.bytes_per_frame();
            room.require_frame_bytes(room.capacity() - grown_budget * 2u + grown_budget + 1u);
            const std::size_t big = room.requested();
            passed &= expect(room.must_grow_now() && !remake_upload_rings(device.Get(), slots, false, failed, old) &&
                                 room.making() && old.size() == 1u,
                             "a frame that would fit neither its segment nor the spill, in a ring with chunks: the larger buffer "
                             "made by a worker, none on this thread (RC8b: 4 to 32 MB made at once in play)");
            room.begin_frame(0u);
            const UploadRing::Allocation spilled = room.allocate(big, 256u);
            passed &= expect(spilled.cpu != nullptr && spilled.resource != nullptr, "meanwhile the frame's bytes go to a chunk");
            room.drop_made();
            room.reset();
        }
        {
            // TO-PEER 27/32 (the 'matrix' ring, no chunks): a frame's one request past its segment goes to the spill; the
            // spill rewinds only with a new buffer, so the next frame's same request fits neither the segment nor the
            // spill left, and the ring must grow before that frame. By the segment and the spill left added it did not.
            UploadRing line;
            constexpr std::size_t line_cap = 1u << 20u;  // four segments of 192 KB, 256 KB of spill: the crash's ring
            passed &= expect(line.initialize(device.Get(), "contiguous", UploadRing::budget(line_cap, 4u), 4u, line_cap),
                             "upload ring setup for contiguous fit");
            const std::size_t seg = line.bytes_per_frame();
            const std::size_t big = seg + 1680u;  // 198288 B, the crash's request
            line.require_frame_bytes(big);
            passed &= expect(!line.must_grow_now(), "a request past the segment that the whole spill holds: no growth at once");
            line.begin_frame(0u);
            passed &= expect(line.try_allocate(big, 16u).cpu != nullptr && line.spilled(), "the request past the segment is spilled");
            line.begin_frame(1u);
            passed &= expect(line.spill_left() < big && line.must_grow_now(),
                             "the next frame's same request fits neither block: the ring grows before the frame");
            passed &= expect(line.try_allocate(big, 16u).cpu == nullptr, "ungrown, the request would miss (refused, nothing taken)");
            // Exact fit, and one byte of alignment over.
            line.begin_frame(2u);
            passed &= expect(line.try_allocate(seg, 16u).cpu != nullptr && line.cursor() == 3u * seg, "a request of the whole segment fits it");
            line.begin_frame(3u);
            passed &= expect(line.try_allocate(1u, 16u).cpu != nullptr && line.try_allocate(seg - 256u, 256u).cpu != nullptr &&
                                 line.cursor() == 4u * seg,
                             "a request whose alignment pads it to the segment's last byte fits it");
            line.begin_frame(3u);
            passed &= expect(line.try_allocate(1u, 16u).cpu != nullptr && line.try_allocate(seg - 255u, 256u).cpu == nullptr,
                             "one byte more, padded past the segment, goes to the spill, whose rest is too short: refused");
            // Fragmented: many small requests that each fit, then one that fits no block.
            line.begin_frame(0u);
            bool each_fit = true;
            for (int i = 0; i < 12; ++i) {
                each_fit &= line.try_allocate(16000u, 256u).cpu != nullptr;
            }
            passed &= expect(each_fit && line.try_allocate(seg / 2u, 256u).cpu == nullptr,
                             "small requests fill the segment; a larger one fits neither the rest nor the spill left");
            // An undersized worker: a buffer begun for a smaller frame is dropped when the frame asks past its budget, and the
            // ring is made at once at a size that holds it (taken, the frame would not fit it either).
            const UploadRingSlot line_slot[] = {{&line, "contiguous", 4u, false}};
            std::vector<gpu::BufferRef> line_old;
            bool line_failed = false;
            line.make_in_background(device.Get(), line_cap * 2u, gpu::UploadUse::Any);
            line.require_frame_bytes(4u * seg);
            passed &= expect(line.making() && line.must_grow_now() &&
                                 UploadRing::budget(line.making_capacity(), 4u) < line.needed_bytes(),
                             "a frame asks past the budget of the buffer on its worker");
            passed &= expect(remake_upload_rings(device.Get(), line_slot, false, line_failed, line_old) && !line.making() &&
                                 line.bytes_per_frame() >= 4u * seg && !line_failed && line.requested() >= 4u * seg,
                             "the worker's buffer dropped, the ring made at once at a size that holds the frame, its ask kept");
            line_old.clear();
            line.reset();
        }
        {
            // A span limit (Vulkan's largest storage binding, which phones' GPUs hold to 128 MB): growth and the kept region
            // together never pass it; a frame that still fits is served, and the ring asks for nothing it cannot have.
            UploadRing capped;
            constexpr std::size_t limit = 8u << 20u;
            capped.set_span_limit(limit);
            passed &= expect(capped.initialize(device.Get(), "preflight-span", UploadRing::budget(initial, 2u), 2u, initial),
                             "upload ring setup under a span limit");
            capped.require_frame_bytes(2u << 20u);  // unlimited, twice this budget would take a 16 MB ring
            const std::size_t capped_grown = capped.grown_capacity(2u);
            passed &= expect(capped_grown == limit && UploadRing::budget(capped_grown, 2u) >= (2u << 20u),
                             "growth stops at the span limit, whose budget still holds the frame");
            passed &= expect(capped.keep(1u << 20u, 16u).at.cpu == nullptr && capped.kept_short(),
                             "a kept block asks for a region in what the limit leaves past the segments");
            const std::size_t with_kept = capped.grown_capacity(2u);
            passed &= expect(with_kept == limit,
                             "a frame the room beside the kept region cannot hold takes the whole limit (the frame first)");
            passed &= expect(capped.initialize(device.Get(), "preflight-span", UploadRing::budget(with_kept, 2u), 2u, with_kept) &&
                                 capped.capacity() == limit && !capped.kept_short() &&
                                 capped.keep(1u << 20u, 16u).at.cpu == nullptr && !capped.kept_short(),
                             "the next buffer stays inside the limit, its kept region what is left, and asks for no more");
            capped.require_frame_bytes(1u << 20u);
            passed &= expect(UploadRing::budget(capped.capacity(), 2u) >= (2u << 20u), "the frame's budget holds what it asked");
            UploadRing over;
            over.set_span_limit(limit);
            passed &= expect(!over.initialize(device.Get(), "preflight-span-over", UploadRing::budget(limit * 2u, 2u), 2u, limit * 2u),
                             "a ring is never made past its span limit");
            capped.reset();
            passed &= expect(capped.span_limit() == limit, "reset keeps the span limit");
        }
        {
            // The kept region (a frame list's compose inputs): none until a block asks for it, then made with the ring's
            // next buffer; blocks given back first in, first out, each once the frames in flight that read it are done.
            UploadRing kept;
            passed &= expect(kept.initialize(device.Get(), "preflight-kept", UploadRing::budget(initial, 2u), 2u, initial),
                             "upload ring setup for the kept region");
            const UploadRingSlot slots[] = {{&kept, "preflight-kept", 2u, true}};
            std::vector<gpu::BufferRef> old;
            bool failed = false;
            constexpr std::size_t block = 256u << 10u;
            const std::uint64_t first_identity = kept.kept_identity();
            passed &= expect(!kept.kept_fits(block / 8u, 16u), "kept_fits: no region holds no block");
            passed &= expect(kept.keep(block / 8u, 16u).at.cpu == nullptr && kept.kept_short() && kept.wants_new_size(),
                             "a ring with no kept region refuses a block and asks for one");
            bool taken = false;
            for (int i = 0; i < 2000 && !taken; ++i) {
                taken = remake_upload_rings(device.Get(), slots, false, failed, old);
                if (!taken) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                }
            }
            passed &= expect(taken && !failed && !kept.kept_short() && kept.kept_identity() != first_identity,
                             "the next buffer has the kept region, under a new identity");
            unsigned frame_slot = 0u;
            const auto next_frame = [&] {
                frame_slot = (frame_slot + 1u) % 2u;
                kept.begin_frame(frame_slot);
            };
            next_frame();
            const UploadRing::Kept kept_a = kept.keep(block, 16u);
            const UploadRing::Kept kept_b = kept.keep(block, 16u);
            const UploadRing::Kept kept_c = kept.keep(block, 16u);
            const UploadRing::Kept kept_d = kept.keep(block, 16u);
            const bool placed = kept_a.at.cpu != nullptr && kept_b.at.cpu != nullptr && kept_c.at.cpu != nullptr &&
                                kept_d.at.cpu != nullptr;
            passed &= expect(placed && kept_a.at.offset >= kept.capacity() && kept_b.at.offset == kept_a.at.offset + block &&
                                 kept_a.at.gpu == kept.gpu_base() + kept_a.at.offset && kept_a.at.resource == nullptr,
                             "kept blocks lie past the segments and the spill, in the ring's own buffer");
            if (placed) {
                std::memset(kept_a.at.cpu, 0xA5, block);
                std::memset(kept_d.at.cpu, 0x5A, block);
                passed &= expect(static_cast<unsigned char>(kept_a.at.cpu[block - 1u]) == 0xA5u, "a kept block is writable whole");
            }
            kept.release_kept(kept_b.end);
            next_frame();
            next_frame();
            next_frame();
            passed &= expect(!kept.kept_fits(block, 16u), "kept_fits says what keep does: no room behind the oldest held");
            passed &= expect(kept.keep(block, 16u).at.cpu == nullptr,
                             "a block released before an older one still held is not placed over (first in, first out)");
            kept.release_kept(kept_a.end);
            next_frame();
            passed &= expect(kept.keep(block, 16u).at.cpu == nullptr,
                             "a released block stays until the frames in flight that read it are done");
            next_frame();
            passed &= expect(kept.kept_fits(block, 16u) && kept.kept_fits(block, 16u),
                             "kept_fits says what keep does, and takes nothing: room once the oldest is done");
            const UploadRing::Kept kept_e = kept.keep(block, 16u);
            passed &= expect(kept_e.at.cpu != nullptr && kept_a.at.cpu != nullptr && kept_e.at.offset == kept_a.at.offset,
                             "once they are done, the next block takes the oldest's place");
            kept.reset();
        }
    }
    {
        // What a frame's fence has passed goes to the release worker (release_worker.h): released in the order handed
        // over, off the render thread, the lists left empty, all of it done when release_wait returns.
        struct Released {
            std::vector<int>* order;
            std::thread::id* where;
            int id;
            Released(std::vector<int>* o, std::thread::id* w, int i) : order(o), where(w), id(i) {}
            Released(Released&& other) noexcept : order(std::exchange(other.order, nullptr)), where(other.where), id(other.id) {}
            Released& operator=(Released&&) = delete;
            ~Released() {
                if (order != nullptr) {
                    order->push_back(id);
                    *where = std::this_thread::get_id();
                }
            }
        };
        std::vector<int> order;
        std::thread::id where{};
        std::vector<Released> older;
        older.emplace_back(&order, &where, 1);
        older.emplace_back(&order, &where, 2);
        std::vector<Released> newer;
        newer.emplace_back(&order, &where, 3);
        release_all_later(older);
        release_all_later(newer);
        release_wait();
        passed &= expect(older.empty() && newer.empty() && order == std::vector<int>{1, 2, 3} &&
                             where != std::thread::id{} && where != std::this_thread::get_id(),
                         "released on the worker, in order, all done at release_wait");
    }
    {
        // A target slot goes only as a load's wipe covers the screen (TargetSweep, idle_clock.h), when no pass has used
        // it for kIdleSteps nor since the wipe before; in play none goes, however long it sits. Not told: once a second.
        std::uint64_t step = 1000u;
        std::unordered_map<int, std::uint64_t> slots;  // key -> idle_clock() when its pass last ran
        TargetSweep sweep;
        unsigned sweeps = 0u;
        const auto frames = [&](int covered, unsigned count, std::initializer_list<int> used) {
            for (unsigned i = 0u; i < count; ++i) {
                advance_idle_clock(++step);
                for (const int key : used) {
                    slots[key] = idle_clock();
                }
                if (sweep.due(covered)) {
                    ++sweeps;
                    for (auto it = slots.begin(); it != slots.end();) {
                        it = sweep.goes(it->second) ? slots.erase(it) : std::next(it);
                    }
                }
            }
        };
        frames(0, 700u, {1, 2});
        frames(0, 1300u, {1});  // key 2 unused for 1300 steps of play
        passed &= expect(sweeps == 0u && slots.size() == 2u, "no target slot goes in play");
        frames(1, 100u, {});
        passed &= expect(sweeps == 1u && slots.size() == 2u,
                         "the first wipe sweeps once and keeps the slots its scene had (no wipe before it)");
        frames(0, 10u, {1, 3});
        frames(0, 990u, {1});  // key 3 used only at the scene's start, key 2 not at all
        passed &= expect(sweeps == 1u && slots.size() == 3u, "still none in play");
        frames(1, 50u, {});
        passed &= expect(sweeps == 2u && slots.size() == 2u && slots.count(2) == 0u && slots.count(3) == 1u,
                         "the next wipe frees the slot a whole scene went without, keeps the scene's own");
        TargetSweep untold;
        const bool swept_at_once = untold.due(-1);
        const bool swept_twice = untold.due(-1);
        for (unsigned i = 0u; i < TargetSweep::kUntoldSteps; ++i) {
            advance_idle_clock(++step);
        }
        passed &= expect(swept_at_once && !swept_twice && untold.due(-1) && untold.goes(idle_clock() - kIdleSteps - 1u) &&
                             !untold.goes(idle_clock() - 10u),
                         "not told: a sweep a second of the game, any slot unused for kIdleSteps");
    }
    {
        // A spare (kSpareTargetSlot: a slot whose texture the game freed at a scene's end) is kept for the scene after, whose
        // passes take it at their hand-back, and goes once kIdleSteps game steps of play go by with no key taking it, in play
        // too; a keyed slot still goes only at a wipe (TargetSweep::goes(key, used, swept), P-375).
        std::uint64_t step = 50000u;
        std::unordered_map<std::uint64_t, std::uint64_t> slots;  // key -> idle_clock() when its pass last ran (a spare: made)
        TargetSweep sweep;
        const auto frames = [&](int covered, unsigned count, std::initializer_list<std::uint64_t> used) {
            for (unsigned i = 0u; i < count; ++i) {
                advance_idle_clock(++step);
                for (const std::uint64_t key : used) {
                    slots[key] = idle_clock();
                }
                const bool swept = sweep.due(covered);
                for (auto it = slots.begin(); it != slots.end();) {
                    it = sweep.goes(it->first, it->second, swept) ? slots.erase(it) : std::next(it);
                }
            }
        };
        const auto spare = [&](std::uint64_t key, std::uint64_t serial) {  // free_target at the scene's end
            slots.erase(key);
            slots[kSpareTargetSlot | serial] = idle_clock();
        };
        frames(0, 700u, {1u, 2u, 3u});
        frames(1, 20u, {});  // the load's wipe covers the screen; the scene ends under it
        spare(1u, 1u);
        spare(2u, 2u);
        frames(0, 110u, {3u});  // the next scene's hand-back, about 1.8 s in: its pass of key 5 takes spare 1
        const bool kept_for_the_hand_back = slots.count(kSpareTargetSlot | 1u) == 1u && slots.count(kSpareTargetSlot | 2u) == 1u;
        slots.erase(kSpareTargetSlot | 1u);
        slots[5u] = idle_clock();
        frames(0, static_cast<unsigned>(kIdleSteps) - 120u, {3u});
        passed &= expect(kept_for_the_hand_back && slots.count(kSpareTargetSlot | 2u) == 1u && slots.count(5u) == 1u,
                         "spares wait for the next scene's hand-back and kIdleSteps of its play");
        frames(0, 20u, {3u});  // kIdleSteps of play since spare 2 was made and no key took it; key 5 unused since its pass
        passed &= expect(slots.count(kSpareTargetSlot | 2u) == 0u && slots.count(5u) == 1u && slots.count(3u) == 1u,
                         "a spare no key took goes in play after kIdleSteps; keyed slots stay until a wipe");
    }
    if (passed) { std::cout << "Sampler tests passed\n"; }
    return passed ? 0 : 1;
}
