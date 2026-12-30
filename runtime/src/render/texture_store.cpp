// Textures by id: levels staged on the calling thread, created and uploaded on the render thread.

#include "galaxy/thread_wait.h"
#include "galaxy/windows_api.h"
#include "galaxy/windows_power.h"

#include "galaxy/render/texture_store.h"
#include "galaxy/benchmark.h"
#include "galaxy/cpu_count.h"
#include "galaxy/launch_args.h"

#include "galaxy/loss_report.h"
#include "galaxy/platform_paths.h"
#include "galaxy/render/gpu_memory_error.h"
#include "galaxy/render/texture_blocks.h"
#include "galaxy/render/render_config.h"
#include "galaxy/render/idle_clock.h"
#include "galaxy/render/release_worker.h"
#include "galaxy/worker_pool.h"
#include "nebula_cooked_texture.h"
#include "nebula_game_api.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <functional>
#include <iostream>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <thread>
#include <utility>

namespace galaxy::render {

namespace {

thread_local std::uint64_t tConvertNs = 0u;

// The load workers (G3.7, N-1083): threads that write the levels of the cooked images a load registers where the GPU has
// not their block form (each texel widened on the CPU: 35 ms of the 47 ms that the Honeyhive's biggest planet took on
// the game's thread on the tablet, G10.11's records), so the game's step only names them. A quarter of the processors,
// one to four, started with the first image; they wait for the next one for the process's life. The render thread
// writes what none has started yet when it applies the images (TextureStore::apply_ops), and waits for the rest.
class LoadWorkers {
public:
    void post(std::function<void()> work) {
        {
            const std::lock_guard guard(lock_);
            queue_.push_back(std::move(work));
            if (!started_) {
                started_ = true;
                const unsigned threads = std::clamp(galaxy::logical_cores() / 4u, 1u, 4u);
                for (unsigned i = 0; i < threads; ++i) {
                    std::thread([this] { run(); }).detach();
                }
            }
        }
        wake_.notify_one();
    }

private:
    void run() {
#if defined(_WIN32)
        (void)::galaxy::host::set_thread_stack_guarantee();  // ST4: room left for a stack overflow's report
#endif
        for (;;) {
            std::function<void()> work;
            {
                std::unique_lock guard(lock_);
                wake_.wait(guard, [this] { return !queue_.empty(); });
                work = std::move(queue_.front());
                queue_.pop_front();
            }
            work();
        }
    }
    std::mutex lock_;
    std::condition_variable wake_;
    std::deque<std::function<void()>> queue_;
    bool started_ = false;
};

LoadWorkers& load_workers() {
    static LoadWorkers* const workers = new LoadWorkers();  // never freed: its threads wait in it at the process's end
    return *workers;
}

constexpr std::uint8_t kPendingWaiting = 0u, kPendingWriting = 1u, kPendingWritten = 2u;

constexpr std::uint64_t kStagingChunkBytes = 16ull << 20u;
constexpr std::size_t kFreeChunksKept = 4u;
// Game steps without a staging request before a spare chunk goes (kIdleSteps; one more for every kStagingTrimSteps after
// that, the chunk being filled last): a scene's load keeps its chunks for the next scene's, and a run that has stopped
// loading gives them all back.
constexpr std::uint64_t kStagingTrimSteps = 120u;

// The bytes of the store's staging chunks that exist now (allocate_staging's), for the video memory breakdown.
std::atomic<std::uint64_t> g_staging_bytes{0u};
// detail::authored_levels's runs (detail::authored_judgements).
std::atomic<std::uint64_t> g_authored_judgements{0u};

std::uint64_t align_up(std::uint64_t value, std::uint64_t alignment) {
    return (value + alignment - 1u) & ~(alignment - 1u);
}

// sRGB's transfer both ways (IEC 61966-2-1): an 8-bit value to linear light, and linear light to an sRGB value in
// 255ths, read from 4096 steps with linear interpolation (under 0.05 of a 255th from the exact curve).
struct SrgbCurve {
    float to_linear[256];
    float to_srgb[4097];
    SrgbCurve() noexcept {
        for (int c = 0; c < 256; ++c) {
            const double v = c / 255.0;
            to_linear[c] = static_cast<float>(v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4));
        }
        for (int i = 0; i <= 4096; ++i) {
            const double v = i / 4096.0;
            to_srgb[i] = static_cast<float>(255.0 * (v <= 0.0031308 ? v * 12.92 : 1.055 * std::pow(v, 1.0 / 2.4) - 0.055));
        }
    }
    [[nodiscard]] float srgb(float linear) const noexcept {
        const float at = std::clamp(linear, 0.0f, 1.0f) * 4096.0f;
        const int i = std::min(static_cast<int>(at), 4095);
        return to_srgb[i] + (to_srgb[i + 1] - to_srgb[i]) * (at - static_cast<float>(i));
    }
};
const SrgbCurve kSrgbCurve;

}  // namespace

std::uint64_t TextureStore::staging_bytes() noexcept {
    return g_staging_bytes.load(std::memory_order_relaxed);
}

void detail::expand_record_level(std::uint8_t layout, const std::uint8_t* src, std::uint32_t width, std::uint32_t height,
                                 RGBA8* out) {
    const std::size_t count = static_cast<std::size_t>(width) * height;
    switch (layout) {
    case NEBULA_TEXTURE_L8:
        for (std::size_t i = 0; i < count; ++i) {
            out[i] = RGBA8{src[i], src[i], src[i], src[i]};
        }
        break;
    case NEBULA_TEXTURE_LA8:
        for (std::size_t i = 0; i < count; ++i) {
            out[i] = RGBA8{src[i * 2u], src[i * 2u], src[i * 2u], src[i * 2u + 1u]};
        }
        break;
    case NEBULA_TEXTURE_BC1:
    case NEBULA_TEXTURE_ASTC4:
    case NEBULA_TEXTURE_BC7: {
        // As the GPU that samples the blocks shows them (texture_blocks.h, the cook's decoders).
        const bool astc = layout == NEBULA_TEXTURE_ASTC4;
        const bool bc7 = layout == NEBULA_TEXTURE_BC7;
        const std::uint32_t bytes = astc ? texture_blocks::kAstcBytes : bc7 ? texture_blocks::kBc7Bytes : texture_blocks::kBc1Bytes;
        const std::uint32_t blocks_x = (width + 3u) / 4u;
        texture_blocks::Texel texels[16];
        for (std::uint32_t by = 0; by < (height + 3u) / 4u; ++by) {
            for (std::uint32_t bx = 0; bx < blocks_x; ++bx) {
                const std::uint8_t* block = src + (static_cast<std::size_t>(by) * blocks_x + bx) * bytes;
                if (astc) {
                    (void)texture_blocks::astc_texels(block, texels);
                } else if (bc7) {
                    texture_blocks::bc7_texels(block, texels);
                } else {
                    texture_blocks::bc1_texels(block, texels);
                }
                for (std::uint32_t y = 0; y < 4u && by * 4u + y < height; ++y) {
                    for (std::uint32_t x = 0; x < 4u && bx * 4u + x < width; ++x) {
                        const texture_blocks::Texel& t = texels[y * 4u + x];
                        out[static_cast<std::size_t>(by * 4u + y) * width + bx * 4u + x] = RGBA8{t[0], t[1], t[2], t[3]};
                    }
                }
            }
        }
        break;
    }
    default:
        std::memcpy(out, src, count * sizeof(RGBA8));
        break;
    }
}

std::uint64_t detail::authored_judgements() noexcept {
    return g_authored_judgements.load(std::memory_order_relaxed);
}

bool detail::lava_picture(std::uint64_t image_id) noexcept {
    static constexpr std::uint64_t kLavas[] = {
        0xefb7885b915ac15aull,  // LavaSun, 256 texels: thirty-three models, Melty Molten's and Freezeflame's lava among them
        0xc745dded8c9a6b2dull,  // LavaSun, 128 texels: suns of lava
        0x12ac538c2df7d694ull,  // LavaBallLava: Freezeflame's lava plates
        0x8b7ada8e7eedf7b1ull,  // Lava_02: the lava of asteroidblockplanet
    };
    return std::find(std::begin(kLavas), std::end(kLavas), image_id) != std::end(kLavas);
}

bool detail::authored_levels(std::uint8_t layout, const std::uint8_t* texels, std::uint32_t width, std::uint32_t height,
                             std::uint32_t levels) {
    g_authored_judgements.fetch_add(1u, std::memory_order_relaxed);
    if (texels == nullptr || levels < 2u || width == 0u || height == 0u) {
        return false;
    }
    // The first level made smaller by a box filter in the ways tools make levels: colour in sRGB values or in linear
    // light, each straight or premultiplied by alpha. The copies start at the second level's size, made from the first
    // level's texels; each later level halves them in place (a box of boxes is the box of the first level), so
    // `colour[way]` holds the copy of the level being compared.
    enum Way : unsigned { kSrgb, kSrgbPremultiplied, kLinear, kLinearPremultiplied, kWays };
    std::uint32_t w = std::max(1u, width >> 1u), h = std::max(1u, height >> 1u);
    if (std::min(w, h) < 4u || width != w * 2u || height != h * 2u) {
        return false;  // too few texels for a mean that holds, or no box of the first level
    }
    std::vector<RGBA8> expanded(static_cast<std::size_t>(width) * height);
    detail::expand_record_level(layout, texels, width, height, expanded.data());
    bool one_bit = true;  // alpha 0 or 255 only: a tool may cut the copy's alpha at half again
    for (const RGBA8& t : expanded) {
        one_bit = one_bit && (t.a == 0u || t.a == 255u);
    }
    std::size_t count = static_cast<std::size_t>(w) * h;
    std::vector<float> colour[kWays];
    for (std::vector<float>& c : colour) {
        c.resize(count * 3u);
    }
    std::vector<float> alpha(count);
    for (std::uint32_t y = 0; y < h; ++y) {
        for (std::uint32_t x = 0; x < w; ++x) {
            const std::size_t i = static_cast<std::size_t>(y) * w + x;
            float a_sum = 0.0f;
            float sums[kWays][3] = {};
            for (std::uint32_t q = 0; q < 4u; ++q) {
                const RGBA8 t = expanded[static_cast<std::size_t>(y * 2u + q / 2u) * width + x * 2u + q % 2u];
                const float a = static_cast<float>(t.a) / 255.0f;
                a_sum += a;
                const std::uint8_t rgb[3] = {t.r, t.g, t.b};
                for (unsigned k = 0; k < 3u; ++k) {
                    const float value = static_cast<float>(rgb[k]);
                    const float linear = kSrgbCurve.to_linear[rgb[k]];
                    sums[kSrgb][k] += value;
                    sums[kSrgbPremultiplied][k] += value * a;
                    sums[kLinear][k] += linear;
                    sums[kLinearPremultiplied][k] += linear * a;
                }
            }
            alpha[i] = a_sum * 0.25f;
            for (unsigned way = 0; way < kWays; ++way) {
                for (unsigned k = 0; k < 3u; ++k) {
                    colour[way][i * 3u + k] = sums[way][k] * 0.25f;
                }
            }
        }
    }

    const std::uint8_t* level = texels + nebula_texture_level_bytes(width, height, 1u, layout);
    for (std::uint32_t l = 1; l < levels; ++l) {
        if (l > 1u) {
            const std::uint32_t lw = std::max(1u, width >> l);
            const std::uint32_t lh = std::max(1u, height >> l);
            if (std::min(lw, lh) < 4u || w != lw * 2u || h != lh * 2u) {
                break;
            }
            // Halve in place: texel i is written after every texel it reads, and every later read is past it.
            for (std::uint32_t y = 0; y < lh; ++y) {
                for (std::uint32_t x = 0; x < lw; ++x) {
                    const std::size_t i = static_cast<std::size_t>(y) * lw + x;
                    const std::size_t s = static_cast<std::size_t>(y) * 2u * w + x * 2u;
                    alpha[i] = (alpha[s] + alpha[s + 1u] + alpha[s + w] + alpha[s + w + 1u]) * 0.25f;
                    for (std::vector<float>& c : colour) {
                        for (unsigned k = 0; k < 3u; ++k) {
                            c[i * 3u + k] = (c[s * 3u + k] + c[(s + 1u) * 3u + k] + c[(s + w) * 3u + k] +
                                             c[(s + w + 1u) * 3u + k]) * 0.25f;
                        }
                    }
                }
            }
            w = lw;
            h = lh;
            count = static_cast<std::size_t>(w) * h;
        }

        // The level as drawn: its mean red, green and blue, each texel's weighted by its alpha (the colour under a
        // clear texel shows nowhere), and its mean alpha, in 255ths.
        detail::expand_record_level(layout, level, w, h, expanded.data());
        double drawn[4] = {};
        for (std::size_t i = 0; i < count; ++i) {
            const RGBA8 t = expanded[i];
            drawn[0] += static_cast<double>(t.r) * t.a;
            drawn[1] += static_cast<double>(t.g) * t.a;
            drawn[2] += static_cast<double>(t.b) * t.a;
            drawn[3] += t.a;
        }
        for (unsigned c = 0; c < 3u; ++c) {
            drawn[c] = drawn[3] > 0.0 ? drawn[c] / drawn[3] : 0.0;
        }
        drawn[3] /= static_cast<double>(count);

        // The same for each copy (its alpha as made, or cut at half); the closest copy says how far the level is from
        // a smaller copy of the first.
        double closest = std::numeric_limits<double>::infinity();
        for (unsigned way = 0; way < kWays; ++way) {
            const bool premultiplied = way == kSrgbPremultiplied || way == kLinearPremultiplied;
            const bool linear = way == kLinear || way == kLinearPremultiplied;
            for (unsigned cut = 0; cut < (one_bit ? 2u : 1u); ++cut) {
                double copy[4] = {};
                for (std::size_t i = 0; i < count; ++i) {
                    const float a = alpha[i];
                    const double weight = cut != 0u ? (a >= 0.5f ? 255.0 : 0.0) : static_cast<double>(a) * 255.0;
                    if (weight == 0.0) {
                        continue;
                    }
                    for (unsigned k = 0; k < 3u; ++k) {
                        float value = colour[way][i * 3u + k];
                        if (premultiplied) {
                            value /= a;
                        }
                        copy[k] += weight * (linear ? kSrgbCurve.srgb(value) : value);
                    }
                    copy[3] += weight;
                }
                for (unsigned k = 0; k < 3u; ++k) {
                    copy[k] = copy[3] > 0.0 ? copy[k] / copy[3] : 0.0;
                }
                copy[3] /= static_cast<double>(count);
                double apart = 0.0;
                for (unsigned k = 0; k < 4u; ++k) {
                    apart = std::max(apart, std::fabs(drawn[k] - copy[k]));
                }
                closest = std::min(closest, apart);
            }
        }
        if (closest > kAuthoredLevelsChange) {
            return true;
        }
        level += nebula_texture_level_bytes(w, h, 1u, layout);
    }
    return false;
}

struct TextureStore::Ops {
    std::vector<Op> list;
    std::uint64_t serial = 0u;  // the operations handed out up to and with these (queued_ops)
};

bool TextureStore::updates_images(const Ops* ops) noexcept {
    if (ops == nullptr) {
        return false;
    }
    return std::any_of(ops->list.begin(), ops->list.end(), [](const Op& op) {
        return op.kind == Op::Kind::Update || (op.kind == Op::Kind::Create && op.resize);
    });
}

bool TextureStore::frees_images(const Ops* ops) noexcept {
    return ops != nullptr && std::any_of(ops->list.begin(), ops->list.end(), [](const Op& op) { return op.kind == Op::Kind::Free; });
}

bool TextureStore::initialize(gpu::Device* device, DeviceGate& gate) {
    gate_ = &gate;
    next_srv_index_ = 0u;
    free_srv_indices_.clear();
    queued_ = std::make_shared<Ops>();
    follow_at_ = ~0u;
    near_budget_ = false;
    return backend_.initialize(device, kViewPageSize);
}

void TextureStore::shutdown() {
    {
        std::unordered_map<std::uint32_t, std::shared_ptr<Pending>> pending;
        {
            const std::lock_guard guard(lock_);
            pending.swap(pending_);
        }
        for (auto& [id, stage] : pending) {
            Staged held;
            held.pending = stage;
            finish(held);
        }
    }
    backend_.drain();
    packs_.shutdown();
    pack_waiters_.clear();
    pack_uploads_.clear();
    for (auto& slot : pack_staging_) {
        for (TextureBackend::UploadChunk& chunk : slot) TextureBackend::release_upload_chunk(chunk);
    }
    pack_staging_.clear();
    movie_staging_.clear();
    movie_ring_ = {};
    movie_active_ = false;
    {
        const auto heap = backend_.heap_stats();
        std::cerr << "[texture-heap] heaps=" << heap.heaps << " heap-bytes=" << heap.heap_bytes
                  << " used-bytes=" << heap.used_bytes << " placed=" << heap.placed
                  << " committed-fallbacks=" << heap.committed_fallbacks << '\n';
    }
    entries_.clear();
    retired_.clear();
    evicting_bytes_ = 0u;
    restore_room_ = 0u;
    restore_free_ = 0u;
    restore_demand_ = 0u;
    reduce_after_frame_ = 0u;
    kept_.clear();
    {
        const std::lock_guard guard(lock_);
        resize_requests_.clear();
        queued_ = std::make_shared<Ops>();
        arena_chunk_.reset();
        free_chunks_.clear();
    }
    backend_.shutdown();
    next_srv_index_ = 0u;
    free_srv_indices_.clear();
}

void TextureStore::restart(gpu::Device* device) {
    if (!initialize(device, *gate_)) {
        throw std::runtime_error("[TextureStore] no textures on the new device");
    }
    for (const auto& [id, source] : sources_) {
        Op op;
        op.kind = Op::Kind::Create;
        op.id = id;
        if (stage_image(op, source.bytes, source.size, source.width, source.height, source.format, 0u, &source)) {
            const std::lock_guard guard(lock_);
            queued_->list.push_back(std::move(op));
        }
    }
}

TextureStore::ChunkRef TextureStore::allocate_staging(std::uint64_t bytes, std::uint64_t& offset) {
    const auto make = [this](std::uint64_t size) {
        auto* chunk = new TextureBackend::UploadChunk(backend_.create_upload_chunk(size));
        g_staging_bytes.fetch_add(chunk->size, std::memory_order_relaxed);
        return ChunkRef(chunk, [](TextureBackend::UploadChunk* gone) {
            g_staging_bytes.fetch_sub(gone->size, std::memory_order_relaxed);
            TextureBackend::release_upload_chunk(*gone);
            delete gone;
        });
    };
    if (bytes > kStagingChunkBytes) {
        offset = 0u;
        return make(bytes);
    }
    const std::lock_guard guard(lock_);
    staging_requested_ = true;
    arena_used_ = align_up(arena_used_, TextureBackend::kPlacementAlignment);
    if (arena_chunk_ == nullptr || arena_used_ + bytes > kStagingChunkBytes) {
        if (!free_chunks_.empty()) {
            arena_chunk_ = std::move(free_chunks_.back());
            free_chunks_.pop_back();
        } else {
            arena_chunk_ = make(kStagingChunkBytes);
        }
        arena_used_ = 0u;
    }
    offset = arena_used_;
    arena_used_ += bytes;
    return arena_chunk_;
}

struct TextureStore::Pending {
    Staged staged;  // where to write (its own `pending` null)
    const std::uint8_t* texels = nullptr;
    std::atomic<std::uint8_t> state{kPendingWaiting};
};

TextureStore::Staged TextureStore::stage(const std::uint8_t* texels, std::uint32_t width, std::uint32_t height,
                                         std::uint32_t levels, std::uint8_t layout, bool defer) {
    Staged staged;
    staged.width = width;
    staged.height = height;
    staged.levels = levels;
    staged.layout = layout;
    switch (layout) {
    case NEBULA_TEXTURE_L8: staged.format = TexelFormat::R8; break;
    case NEBULA_TEXTURE_LA8: staged.format = TexelFormat::Rg8; break;
    // A block record's blocks as they are where the GPU samples their form (the cook wrote the cooking device's:
    // block_forms.rs); else its texels as that form shows them, in 16-bit R5G6B5 (each texel the nearest such colour:
    // within 4.10 of a 255th in red and blue, 2.00 in green; the record's blocks are opaque), RGBA8 while textures are
    // dumped (a dump holds the record's own colours).
    case NEBULA_TEXTURE_BC1:
    case NEBULA_TEXTURE_ASTC4:
        staged.format = layout == NEBULA_TEXTURE_BC1 && TextureBackend::supports_bc1()         ? TexelFormat::Bc1
                        : layout == NEBULA_TEXTURE_ASTC4 && TextureBackend::supports_astc4x4() ? TexelFormat::Astc4x4
                        : TextureBackend::supports_rgb565() && !dumping_.load(std::memory_order_relaxed)
                            ? TexelFormat::Rgb565
                            : TexelFormat::Rgba8;
        break;
    // A BC7 record's blocks where the GPU samples BC7, else its texels whole: its colours are 8-bit, and 565 would band them
    // again.
    case NEBULA_TEXTURE_BC7: staged.format = TextureBackend::supports_bc7() ? TexelFormat::Bc7 : TexelFormat::Rgba8; break;
    default: staged.format = TexelFormat::Rgba8; break;
    }
    const bool expand =
        (staged.format == TexelFormat::Rgba8 && layout != NEBULA_TEXTURE_RGBA8) || staged.format == TexelFormat::Rgb565;
    std::uint64_t bytes = 0u;
    for (std::uint32_t l = 0; l < levels; ++l) {
        const std::uint32_t lw = std::max(1u, width >> l);
        const std::uint32_t lh = std::max(1u, height >> l);
        bytes = align_up(bytes, TextureBackend::kPlacementAlignment);
        staged.offsets[l] = bytes;
        staged.pitches[l] = static_cast<std::uint32_t>(align_up(texel_row_bytes(staged.format, lw), TextureBackend::kPitchAlignment));
        bytes += static_cast<std::uint64_t>(staged.pitches[l]) * texel_rows(staged.format, lh);
    }
    staged.chunk = allocate_staging(bytes, staged.offset);
    if (defer && expand) {
        auto pending = std::make_shared<Pending>();
        pending->staged = staged;
        pending->texels = texels;
        staged.pending = pending;
        load_workers().post([pending = std::move(pending)] {
            Staged held;
            held.pending = pending;
            finish(held);
        });
        return staged;
    }
    write_levels(staged, texels);
    return staged;
}

void TextureStore::write_levels(const Staged& staged, const std::uint8_t* texels) {
    const std::uint32_t width = staged.width;
    const std::uint32_t height = staged.height;
    const std::uint32_t levels = staged.levels;
    const std::uint8_t layout = staged.layout;
    const bool expand =
        (staged.format == TexelFormat::Rgba8 && layout != NEBULA_TEXTURE_RGBA8) || staged.format == TexelFormat::Rgb565;
    std::uint8_t* const base = staged.chunk->cpu_base + staged.offset;
    // The conversion's time on this thread (texture_convert_ns): a block image staged in another format than its own
    // (BC1 or ASTC 4x4 blocks where the GPU has not that format).
    struct ConvertSpan {
        std::chrono::steady_clock::time_point start;
        ~ConvertSpan() {
            if (start != std::chrono::steady_clock::time_point{}) {
                tConvertNs += static_cast<std::uint64_t>(
                    std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start).count());
            }
        }
    } const convert_span{((layout == NEBULA_TEXTURE_BC1 && staged.format != TexelFormat::Bc1) ||
                          (layout == NEBULA_TEXTURE_ASTC4 && staged.format != TexelFormat::Astc4x4) ||
                          (layout == NEBULA_TEXTURE_BC7 && staged.format != TexelFormat::Bc7)) &&
                                 ::galaxy::diagnosing(::galaxy::kDiagnoseSceneLoads)
                             ? std::chrono::steady_clock::now()
                             : std::chrono::steady_clock::time_point{}};
    std::vector<RGBA8> expanded;
    const std::uint8_t* source = texels;
    for (std::uint32_t l = 0; l < levels; ++l) {
        const std::uint32_t lw = std::max(1u, width >> l);
        const std::uint32_t lh = std::max(1u, height >> l);
        std::uint8_t* const out = base + staged.offsets[l];
        if (expand) {
            expanded.resize(std::size_t{lw} * lh);
            detail::expand_record_level(layout, source, lw, lh, expanded.data());
            if (staged.format == TexelFormat::Rgb565) {
                // The nearest 5/6/5-bit value: round(v * 31 / 255) (v * 62 is even, 255 * odd is not: no ties), and 63.
                for (std::uint32_t y = 0; y < lh; ++y) {
                    std::uint8_t* const row = out + std::size_t{y} * staged.pitches[l];
                    for (std::uint32_t x = 0; x < lw; ++x) {
                        const RGBA8& c = expanded[std::size_t{y} * lw + x];
                        const unsigned packed = (c.r * 31u + 127u) / 255u << 11 | (c.g * 63u + 127u) / 255u << 5 |
                                                (c.b * 31u + 127u) / 255u;
                        row[2u * x] = static_cast<std::uint8_t>(packed);
                        row[2u * x + 1u] = static_cast<std::uint8_t>(packed >> 8);
                    }
                }
            } else {
                for (std::uint32_t y = 0; y < lh; ++y) {
                    std::memcpy(out + std::size_t{y} * staged.pitches[l], expanded.data() + std::size_t{y} * lw,
                                std::size_t{lw} * 4u);
                }
            }
        } else {
            const std::uint32_t row = texel_row_bytes(staged.format, lw);
            const std::uint32_t rows = texel_rows(staged.format, lh);
            for (std::uint32_t y = 0; y < rows; ++y) {
                std::memcpy(out + std::size_t{y} * staged.pitches[l], source + std::size_t{y} * row, row);
            }
        }
        source += nebula_texture_level_bytes(lw, lh, 1u, layout);
    }
}

void TextureStore::finish(const Staged& staged) {
    Pending* const pending = staged.pending.get();
    if (pending == nullptr) {
        return;
    }
    std::uint8_t state = kPendingWaiting;
    if (pending->state.compare_exchange_strong(state, kPendingWriting, std::memory_order_acquire)) {
        write_levels(pending->staged, pending->texels);
        pending->state.store(kPendingWritten, std::memory_order_release);
        pending->state.notify_all();
        return;
    }
    const galaxy::NamedWait waiting("a texture's staged levels");
    while ((state = pending->state.load(std::memory_order_acquire)) != kPendingWritten) {
        pending->state.wait(state, std::memory_order_acquire);
    }
}

void TextureStore::finish_pending(std::uint32_t id) {
    std::shared_ptr<Pending> pending;
    {
        const std::lock_guard guard(lock_);
        const auto it = pending_.find(id);
        if (it == pending_.end()) {
            return;
        }
        pending = std::move(it->second);
        pending_.erase(it);
    }
    Staged staged;
    staged.pending = std::move(pending);
    finish(staged);
}

// An image as the game hands it over, staged and named.
bool TextureStore::stage_image(Op& op, const void* bytes, std::uint32_t size, std::uint32_t width, std::uint32_t height,
                               std::uint8_t format, std::uint32_t drop, const Source* registered, bool defer) {
    const auto* first = static_cast<const std::uint8_t*>(bytes);
    if (format >= NEBULA_TEXTURE_LINEAR_L8 && format <= NEBULA_TEXTURE_LINEAR_RGBA8) {
        const std::uint8_t layout = nebula_texture_linear_layout(format);
        if (drop != 0u || first == nullptr || width == 0u || height == 0u ||
            size < nebula_texture_level_bytes(width, height, 1u, layout)) {
            return false;
        }
        op.staged = stage(first, width, height, 1u, layout);
        return true;
    }
    const NebulaTexture* const record = nebula_texture_record(bytes);
    if (record == nullptr || record->levels == 0u || record->levels > NEBULA_TEXTURE_MAX_LEVELS ||
        NEBULA_TEXTURE_HEADER + nebula_texture_level_bytes(record->width, record->height, record->levels, record->layout) > size ||
        drop >= record->levels) {
        return false;
    }
    const std::uint8_t* const texels = first + NEBULA_TEXTURE_HEADER;
    op.generated = (record->flags & NEBULA_TEXTURE_GENERATED_LEVELS) != 0u;
    // Whether its levels were drawn by hand: the cook decided it once (NEBULA_TEXTURE_AUTHORED_LEVELS); a record the game
    // made has no cook behind it and is judged here once, the answer kept with its source for every restage.
    if (registered != nullptr) {
        op.authored = registered->authored;
    } else if (op.generated) {
        op.authored = false;
    } else if (record->source_format != NEBULA_TEXTURE_MADE) {
        op.authored = (record->flags & NEBULA_TEXTURE_AUTHORED_LEVELS) != 0u;
    } else {
        op.authored = detail::authored_levels(record->layout, texels, record->width, record->height, record->levels);
    }
    op.lava = op.authored && detail::lava_picture(record->image_id);
    if (drop != 0u) {
        // The levels after the dropped ones, in the record's own order; the name stays with the whole texture.
        const std::uint8_t* kept = texels;
        std::uint32_t level_width = record->width;
        std::uint32_t level_height = record->height;
        for (std::uint32_t l = 0; l < drop; ++l) {
            kept += nebula_texture_level_bytes(level_width, level_height, 1u, record->layout);
            level_width = std::max(1u, level_width >> 1u);
            level_height = std::max(1u, level_height >> 1u);
        }
        op.staged = stage(kept, level_width, level_height, record->levels - drop, record->layout);
        return true;
    }
    // Levels the cook generated are staged only for a look that reads them (follow_made_levels): without them such an
    // image takes a quarter less memory and upload, and on a GPU that samples no form of its blocks a quarter less widening.
    op.trimmed = op.generated && record->levels > 1u && !made_levels_.load(std::memory_order_relaxed);
    op.full_levels = record->levels;
    // A cooked record's bytes never change while it is registered (an image the game makes may be painted again in place
    // before update_image): its conversion may be the load workers'.
    op.staged = stage(texels, record->width, record->height, op.trimmed ? 1u : record->levels, record->layout,
                      defer && record->source_format != NEBULA_TEXTURE_MADE);
    if (record->source_format != NEBULA_TEXTURE_MADE && record->name_hash != 0u) {
        op.name.format = record->source_format;
        op.name.hash = record->name_hash;
        op.name.named = true;
    }
    return true;
}

std::uint32_t TextureStore::register_image(const NebulaTextureImage& image) {
    galaxy::bench::note_texture(image.size);
    return gate_->use([&] {
        Op op;
        op.kind = Op::Kind::Create;
        const bool staged = stage_image(op, image.bytes, image.size, image.width, image.height, image.format, 0u, nullptr, true);
        const std::lock_guard guard(lock_);
        const std::uint32_t id = next_image_++;
        if (staged) {
            op.id = id;
            if (op.staged.pending != nullptr) {
                pending_[id] = op.staged.pending;
            }
            sources_[id] = Source{image.bytes, image.size, image.width, image.height, image.format, op.authored};
            queued_->list.push_back(std::move(op));
            if (image.format != NEBULA_TEXTURE_IMAGE) {
                linear_images_[id] = LinearImage{image.width, image.height, image.format};
            }
        }
        return id;
    });
}

void TextureStore::update_image(std::uint32_t id, const void* bytes, std::uint32_t size) {
    if (id == 0u || is_target(id)) {
        return;
    }
    galaxy::bench::note_texture(size);
    finish_pending(id);
    gate_->use([&] {
        Op op;
        op.kind = Op::Kind::Update;
        op.id = id;
        LinearImage linear;
        {
            const std::lock_guard guard(lock_);
            const auto it = linear_images_.find(id);
            if (it != linear_images_.end()) {
                linear = it->second;
            }
        }
        if (!stage_image(op, bytes, size, linear.width, linear.height, linear.format != 0u ? linear.format : NEBULA_TEXTURE_IMAGE)) {
            return;
        }
        const std::lock_guard guard(lock_);
        if (const auto source = sources_.find(id); source != sources_.end()) {
            source->second.bytes = bytes;
            source->second.size = size;
            source->second.authored = op.authored;
        }
        means_.erase(id);
        queued_->list.push_back(std::move(op));
    });
}

void TextureStore::free_image(std::uint32_t id) {
    if (id == 0u) {
        return;
    }
    finish_pending(id);
    Op op;
    op.kind = is_target(id) ? Op::Kind::FreeTarget : Op::Kind::Free;
    op.id = id;
    const auto hold = gate_->hold();
    const std::lock_guard guard(lock_);
    linear_images_.erase(id);
    sources_.erase(id);
    means_.erase(id);
    queued_->list.push_back(std::move(op));
}

std::uint32_t TextureStore::mean_colour(std::uint32_t id) {
    const std::lock_guard guard(lock_);
    if (const auto known = means_.find(id); known != means_.end()) {
        return known->second;
    }
    const auto source = sources_.find(id);
    if (source == sources_.end() || source->second.bytes == nullptr) {
        return 0u;
    }
    const Source& s = source->second;
    const auto* const bytes = static_cast<const std::uint8_t*>(s.bytes);
    std::uint8_t layout = 0u;
    const std::uint8_t* texels = nullptr;
    std::uint32_t width = 0u, height = 0u, levels = 0u;
    if (s.format >= NEBULA_TEXTURE_LINEAR_L8 && s.format <= NEBULA_TEXTURE_LINEAR_RGBA8) {
        layout = nebula_texture_linear_layout(s.format);
        width = s.width;
        height = s.height;
        levels = 1u;
        texels = bytes;
        if (width == 0u || height == 0u || s.size < nebula_texture_level_bytes(width, height, 1u, layout)) {
            return means_[id] = 0u;
        }
    } else {
        const NebulaTexture* const record = nebula_texture_record(bytes);
        if (record == nullptr || record->levels == 0u || record->levels > NEBULA_TEXTURE_MAX_LEVELS ||
            NEBULA_TEXTURE_HEADER + nebula_texture_level_bytes(record->width, record->height, record->levels, record->layout) > s.size) {
            return means_[id] = 0u;
        }
        layout = record->layout;
        width = record->width;
        height = record->height;
        levels = record->levels;
        texels = bytes + NEBULA_TEXTURE_HEADER;
    }
    // The smallest level that still has the picture (one of at most kMeanTexels texels, else the last there is).
    for (std::uint32_t l = 0; l + 1u < levels && std::uint64_t{width} * height > kMeanTexels; ++l) {
        texels += nebula_texture_level_bytes(width, height, 1u, layout);
        width = std::max(1u, width >> 1u);
        height = std::max(1u, height >> 1u);
    }
    if (std::uint64_t{width} * height > std::uint64_t{kMeanTexels} * 16u) {
        return means_[id] = 0u;
    }
    std::vector<RGBA8> out(static_cast<std::size_t>(width) * height);
    detail::expand_record_level(layout, texels, width, height, out.data());
    double sum[3]{}, weight = 0.0;
    for (const RGBA8& t : out) {
        const double a = t.a / 255.0;
        sum[0] += a * t.r;
        sum[1] += a * t.g;
        sum[2] += a * t.b;
        weight += a;
    }
    std::uint32_t mean = 0u;
    if (weight > 0.0) {
        for (unsigned c = 0; c < 3u; ++c) {
            mean |= static_cast<std::uint32_t>(std::min(255.0, sum[c] / weight + 0.5)) << (24u - 8u * c);
        }
        mean |= std::max(1u, static_cast<std::uint32_t>(std::min(255.0, 255.0 * weight / static_cast<double>(out.size()) + 0.5)));
    }
    return means_[id] = mean;
}

bool TextureStore::made_levels_differ(const Entry& entry) const noexcept {
    return entry.texture && entry.own.generated_mips && entry.dropped == 0u && entry.full_levels > 1u &&
           entry.trimmed == made_wanted_;
}

void TextureStore::follow_again(std::uint32_t id, const Entry& entry) noexcept {
    if (made_levels_differ(entry)) {
        follow_at_ = std::min(follow_at_, id);
    }
}

void TextureStore::follow_made_levels(const bool wanted) {
    if (wanted != made_wanted_) {
        made_wanted_ = wanted;
        made_levels_.store(wanted, std::memory_order_relaxed);
        follow_at_ = 0u;
    }
    // Levels are added only with room for them: the budget's own law, which leaves top levels out past it. Leaving them
    // out frees memory and always goes on.
    if (follow_at_ >= entries_.size() || (wanted && (near_budget_ || frame_ < refused_until_frame_))) {
        return;
    }
    {
        // What was asked last is not staged yet (several walks of one list): no more until it is.
        const std::lock_guard guard(lock_);
        if (!resize_requests_.empty()) {
            return;
        }
    }
    std::uint64_t bytes = 0u;
    for (std::uint32_t asked = 0u; follow_at_ < entries_.size() && asked < kFollowPerFrame && bytes < kFollowBytesPerFrame;
         ++follow_at_) {
        Entry* const entry = entries_[follow_at_].get();
        if (entry == nullptr || !made_levels_differ(*entry)) {
            continue;
        }
        request_resize(follow_at_, *entry, 0u);
        // What is staged: the whole chain is a third over the first level, the first level three quarters of the chain.
        bytes += wanted ? entry->bytes + entry->bytes / 3u : entry->bytes - entry->bytes / 4u;
        ++asked;
    }
}

std::uint32_t TextureStore::new_target() {
    const std::lock_guard guard(lock_);
    return kTargetBit | next_target_++;
}

std::shared_ptr<TextureStore::Ops> TextureStore::take_ops() {
    // Textures the budget wants made smaller or whole again: staged here, on the game's thread (the caller holds the device
    // gate), from the memory the game keeps for them while the id lives.
    std::vector<ResizeRequest> wanted;
    {
        const std::lock_guard guard(lock_);
        wanted.swap(resize_requests_);
    }
    for (const ResizeRequest& request : wanted) {
        Source source;
        {
            const std::lock_guard guard(lock_);
            const auto found = sources_.find(request.id);
            if (found == sources_.end()) {
                continue;
            }
            source = found->second;
        }
        Op op;
        op.kind = Op::Kind::Create;
        op.id = request.id;
        op.resize = true;
        op.drop = request.drop;
        if (!stage_image(op, source.bytes, source.size, source.width, source.height, source.format, request.drop, &source)) {
            continue;
        }
        const std::lock_guard guard(lock_);
        queued_->list.push_back(std::move(op));
    }
    const std::lock_guard guard(lock_);
    if (queued_->list.empty()) {
        return nullptr;
    }
    taken_ops_ += queued_->list.size();
    queued_->serial = taken_ops_;
    return std::exchange(queued_, std::make_shared<Ops>());
}

std::uint64_t TextureStore::queued_ops() {
    const std::lock_guard guard(lock_);
    return taken_ops_ + queued_->list.size();
}

// The replacements on their way for textures that wait for them; published before the operations that asked for them.
void TextureStore::publish_replacements_coming() {
    // Packs still being read: any texture may have a replacement then, and none is known.
    std::uint32_t coming = packs_.replacing() == TexturePacks::Replacing::Pending ? 1u : 0u;
    for (const auto& waiting : pack_waiters_) {
        if (packs_.coming(waiting.first)) ++coming;
    }
    replacements_coming_.store(coming, std::memory_order_release);
}

void TextureStore::begin_frame(unsigned frame_slot, unsigned frames_in_flight) {
    if (frames_in_flight == 0u || frame_slot >= frames_in_flight) {
        throw std::runtime_error("[TextureStore] invalid frame slot");
    }
    if (retired_.size() != frames_in_flight) {
        retired_.resize(frames_in_flight);
        kept_.resize(frames_in_flight);
        pack_staging_.resize(frames_in_flight);
        movie_staging_.resize(frames_in_flight);
    }
    ++frame_;
    {
        // The copy queue is done with what this slot's last frame sent it before its staging and retired textures go free.
        const galaxy::bench::RenderSpan span(galaxy::bench::RenderPart::UploadWait);
        backend_.begin_frame(frame_slot);
    }
    {
        // The renderer has waited for this slot's fence: what it retired and read is idle.
        const galaxy::bench::RenderSpan span(galaxy::bench::RenderPart::TextureFree);
        std::vector<gpu::TextureRef> idle;
        for (Retired& retired : retired_[frame_slot]) {
            evicting_bytes_ -= std::min(evicting_bytes_, retired.evicted_bytes);
            if (retired.view != ~0u) {
                backend_.release_view(retired.view);
                free_srv_indices_.push_back(retired.view);
            }
            idle.push_back(std::move(retired.texture));
        }
        retired_[frame_slot].clear();
#if !defined(__APPLE__)
        // The textures themselves on the worker (release_worker.h): a stage's change frees many, at 1 to 2 ms of driver
        // and kernel work for a few. Metal releases its own here, where its autorelease pool is.
        release_all_later(idle);
#endif
    }
    frame_slot_ = frame_slot;
    for (ChunkRef& chunk : kept_[frame_slot]) {
        if (chunk.use_count() == 1 && chunk->size == kStagingChunkBytes) {
            const std::lock_guard guard(lock_);
            if (free_chunks_.size() < kFreeChunksKept) {
                free_chunks_.push_back(std::move(chunk));
            }
        }
    }
    kept_[frame_slot].clear();
    {
        // Spare chunks (idle: only this list holds them, and the frames that read them are past) go one at a time once no scene
        // has staged a texture for a while, then the chunk being filled once nothing staged in it is still in flight (only the
        // store holds it; a holder elsewhere only lets go, and a new one needs lock_). The next staging makes a chunk again.
        const std::lock_guard guard(lock_);
        if (std::exchange(staging_requested_, false)) {
            staging_quiet_since_ = idle_clock();
        } else if (idle_since(staging_quiet_since_)) {
            if (!free_chunks_.empty()) {
                free_chunks_.pop_back();
            } else if (arena_chunk_ != nullptr && arena_chunk_.use_count() == 1) {
                arena_chunk_.reset();
                arena_used_ = 0u;
            }
            staging_quiet_since_ = idle_clock() - (kIdleSteps + 1u - kStagingTrimSteps);  // the next one kStagingTrimSteps on
        }
    }
    packs_.retire_uploads(std::move(pack_staging_[frame_slot]));
    pack_staging_[frame_slot].clear();
    movie_staging_[frame_slot].clear();
    packs_.begin_frame();
}

void TextureStore::keep(ChunkRef chunk) {
    std::vector<ChunkRef>& kept = kept_[frame_slot_];
    if (kept.empty() || kept.back() != chunk) {
        kept.push_back(std::move(chunk));
    }
}

// The last list has walked for good: what it freed goes now.
void TextureStore::release_held(std::vector<std::uint32_t>& freed) {
    for (const std::uint32_t id : held_frees_) {
        if (!is_target(id)) {
            free_entry(id);
        }
        freed.push_back(id);
    }
    held_frees_.clear();
}

void TextureStore::apply_ops(Ops& ops, std::vector<std::uint32_t>& freed) {
    if (!backend_.has_upload_list()) {
        throw std::runtime_error("[TextureStore] ops without an upload list");
    }
    release_held(freed);
    // The deferred stages no load worker has started, written by this thread and the pool's (urgent: a picture waits).
    std::vector<std::shared_ptr<Pending>> waiting;
    for (const Op& op : ops.list) {
        if (op.staged.pending != nullptr && op.staged.pending->state.load(std::memory_order_relaxed) == kPendingWaiting) {
            waiting.push_back(op.staged.pending);
        }
    }
    if (waiting.size() > 1u) {
        galaxy::process_workers().run(
            static_cast<std::uint32_t>(waiting.size()), 1u,
            [](void* context, std::uint32_t first, std::uint32_t last) {
                auto& list = *static_cast<std::vector<std::shared_ptr<Pending>>*>(context);
                for (std::uint32_t i = first; i < last; ++i) {
                    Staged held;
                    held.pending = list[i];
                    finish(held);
                }
            },
            &waiting, galaxy::WorkerPool::Lane::urgent);
    }
    bool deferred = false;
    for (Op& op : ops.list) {
        if (op.staged.pending != nullptr) {
            finish(op.staged);
            deferred = true;
        }
        switch (op.kind) {
        case Op::Kind::Create:
            if (op.resize) {
                resize_entry(op);  // dropped if the id is gone since
            } else {
                create_entry(op);
            }
            break;
        case Op::Kind::Update: update_entry(op); break;
        case Op::Kind::Free:
        case Op::Kind::FreeTarget: held_frees_.push_back(op.id); break;
        }
        op.staged.chunk.reset();
    }
    if (deferred) {
        const std::lock_guard guard(lock_);
        for (const Op& op : ops.list) {
            const auto it = op.staged.pending != nullptr ? pending_.find(op.id) : pending_.end();
            if (it != pending_.end() && it->second == op.staged.pending) {
                pending_.erase(it);
            }
        }
    }
    ops.list.clear();
    publish_replacements_coming();
    if (ops.serial > applied_ops_.load(std::memory_order_relaxed)) {
        applied_ops_.store(ops.serial, std::memory_order_release);
    }
}

namespace {
// Whether a staged image can be made with its top `less` levels left out: a level stays, at least 4 texels on its short side,
// and a block format's top level whole blocks.
bool can_leave_out(const std::uint32_t width, const std::uint32_t height, const std::uint32_t levels, const TexelFormat format,
                   const std::uint32_t less) noexcept {
    if (less >= levels || less > 15u || (std::min(width, height) >> less) < 4u) {
        return false;
    }
    return !texel_blocks(format) || (((width >> less) | (height >> less)) & 3u) == 0u;
}
}  // namespace

void TextureStore::make_own(Entry& entry, const Op& op, bool once) {
    const Staged& staged = op.staged;
    std::uint64_t allocation = 0u;
    // Out of video memory: the texture is made with its top levels left out, as the budget leaves them out (enforce_budget),
    // and for a while the budget makes nothing whole again and reduces what nothing names. A texture is never blank for want
    // of memory while a smaller one fits; with no smaller one the refusal goes on to the caller.
    std::uint32_t less = 0u;
    for (;;) {
        try {
            const galaxy::bench::RenderSpan span(galaxy::bench::RenderPart::TextureCreate);
            if (less == 0u && op.drop == 0u && ::galaxy::diagnosing(::galaxy::kDiagnoseTextureRefuse) &&
                staged.width * staged.height >= 128u * 128u &&
                can_leave_out(staged.width, staged.height, staged.levels, staged.format, 1u)) [[unlikely]] {
                throw gpu::OutOfVideoMemory("out of memory: texture-refuse");
            }
            entry.texture = backend_.create_texture(staged.width >> less, staged.height >> less, staged.levels - less, allocation,
                                                    staged.format, once);
            break;
        } catch (const gpu::OutOfVideoMemory& error) {
            if (!can_leave_out(staged.width, staged.height, staged.levels, staged.format, less + 1u)) {
                throw;
            }
            ++less;
            ++refusals_;
            refused_ = true;
            refused_until_frame_ = frame_ + kRefusedHoldFrames;
            if (refusals_ <= 8u || (refusals_ & (refusals_ - 1u)) == 0u) {
                std::cerr << "[texture] out of video memory (" << error.what() << "): " << staged.width << 'x' << staged.height
                          << " made " << (staged.width >> less) << 'x' << (staged.height >> less) << "; refusals " << refusals_
                          << '\n';
            }
        }
    }
    const std::uint32_t levels = staged.levels - less;
    entry.bytes = allocation;
    // A whole texture is what the budget measures a reduced one against.
    entry.dropped = op.drop + less;
    entry.trimmed = op.trimmed;
    if (op.drop == 0u) {
        // Made smaller than asked: the whole one's bytes as the budget reckons a level's (a quarter of the one above).
        entry.full_bytes = allocation << (2u * less);
        // The record's levels, generated ones too: the budget leaves top levels out of those.
        entry.full_levels = std::max(op.full_levels, staged.levels);
    }
    {
        const galaxy::bench::RenderSpan span(galaxy::bench::RenderPart::TextureUpload);
        backend_.record_upload(gpu::raw(entry.texture), false, *staged.chunk, staged.offset, staged.width >> less, staged.height >> less,
                               levels, staged.offsets.data() + less, staged.pitches.data() + less);
    }
    keep(staged.chunk);
    TextureHandle& own = entry.own;
    own.resource = gpu::raw(entry.texture);
    own.srv_index = allocate_srv_index();
    // The game's size, as a budget-reduced texture keeps it (resize_entry): packs go by it, the samplers by the texture's levels.
    own.width = static_cast<std::uint32_t>(staged.width);
    own.height = static_cast<std::uint32_t>(staged.height);
    own.mip_levels = static_cast<std::uint8_t>(levels);
    own.generated_mips = op.generated;
    own.authored_levels = op.authored;
    own.lava = op.lava;
    backend_.write_view(own.srv_index, gpu::raw(entry.texture), levels);
}

void TextureStore::create_entry(Op& op) {
    if (entries_.size() <= op.id) {
        entries_.resize(std::size_t{op.id} + 1u);
    }
    auto entry = std::make_unique<Entry>();
    make_own(*entry, op, true);
    entry->current = entry->own;
    entry->named = frame_;
    entry->name = op.name;
    if (op.name.named) {
        ++pack_named_;
        if (packs_.dumping()) {
            dump_base_level(op.staged, op.name);
        }
    }
    look_up(op.id, *entry);
    follow_again(op.id, *entry);
    entries_[op.id] = std::move(entry);
}

void TextureStore::update_entry(Op& op) {
    if (op.id >= entries_.size() || entries_[op.id] == nullptr) {
        create_entry(op);
        return;
    }
    Entry& entry = *entries_[op.id];
    TextureHandle& own = entry.own;
    // A texture written from the CPU (direct_writes) is never rewritten in place: a frame in flight may read it. A reduced
    // one is not the size of the new image.
    const bool same = entry.dropped == 0u && own.width == op.staged.width && own.height == op.staged.height &&
                      own.mip_levels == op.staged.levels && entry.name.format == op.name.format &&
                      !TextureBackend::direct_written(gpu::raw(entry.texture));
    if (same) {
        {
            const galaxy::bench::RenderSpan span(galaxy::bench::RenderPart::TextureUpload);
            backend_.record_upload(gpu::raw(entry.texture), true, *op.staged.chunk, op.staged.offset, op.staged.width, op.staged.height,
                                   op.staged.levels, op.staged.offsets.data(), op.staged.pitches.data());
        }
        keep(op.staged.chunk);
        if (entry.name.hash == op.name.hash) {
            return;
        }
    } else {
        const bool showing_own = entry.current.srv_index == own.srv_index;
        retire(std::move(entry.texture), own.srv_index);
        make_own(entry, op, false);  // updated once: it may be again, in place
        if (showing_own) {
            entry.current = own;
        }
        ++revision_;
        follow_again(op.id, entry);
    }
    // New texels have a new name: what stood in for the old ones goes.
    entry.name = op.name;
    if (op.name.named && packs_.dumping()) {
        dump_base_level(op.staged, op.name);
    }
    look_up(op.id, entry);
}

// The budget's resize: the texture of a live id made again from the game's image with `op.drop` top levels left out (0: whole).
// The old texture goes to the retired list, so frames in flight and this frame's draws read it until they finish: a texture is
// never blank. The game's size stays in `own` (packs are matched by it, and the samplers take the smaller texture's own levels).
void TextureStore::resize_entry(Op& op) {
    Entry* const found = op.id < entries_.size() ? entries_[op.id].get() : nullptr;
    if (found == nullptr || !found->texture || (found->dropped == op.drop && found->trimmed == op.trimmed)) {
        return;
    }
    Entry& entry = *found;
    const bool budget = entry.dropped != op.drop;
    const std::uint32_t game_width = entry.own.width;
    const std::uint32_t game_height = entry.own.height;
    const std::uint32_t previous_view = entry.own.srv_index;
    const std::uint64_t held = entry.bytes;
    const bool showing_own = entry.current.srv_index == previous_view;
    gpu::TextureRef previous = std::move(entry.texture);
    try {
        make_own(entry, op, true);
    } catch (const std::exception& error) {
        // Out of video memory or staging: what the id had stays.
        std::cerr << "[texture] resize failed: " << error.what() << '\n';
        if (!entry.texture) {
            entry.texture = std::move(previous);
        } else {
            retire(std::move(previous), previous_view);
        }
        return;
    }
    entry.own.width = game_width;
    entry.own.height = game_height;
    const std::uint64_t freed = held > entry.bytes ? held - entry.bytes : 0u;
    retire(std::move(previous), previous_view, freed);
    if (budget) {
        if (freed != 0u) {
            ++reductions_;
            freed_bytes_total_ += freed;
        } else {
            ++restores_;
        }
    }
    if (showing_own) {
        entry.current = entry.own;
    }
    ++revision_;  // the tables naming it read the new texture
    follow_again(op.id, entry);
}

void TextureStore::free_entry(std::uint32_t id) {
    if (id >= entries_.size() || entries_[id] == nullptr) {
        return;
    }
    Entry& entry = *entries_[id];
    stop_showing(entry);
    retire(std::move(entry.texture), entry.own.srv_index);
    entries_[id].reset();
    // Below entries_.size(): a target's id (kTargetBit) is never an entry.
    const std::size_t word = id / 64u;
    if (freed_images_.size() <= word) {
        freed_images_.resize(entries_.size() / 64u + 1u, 0u);
    }
    freed_images_[word] |= std::uint64_t{1} << (id % 64u);
    // Tables holding it read nothing from now on.
    ++revision_;
}

void TextureStore::dump_base_level(const Staged& staged, const PackName& name) {
    const std::uint8_t* const base = staged.chunk->cpu_base + staged.offset;
    const std::uint32_t width = staged.width;
    const std::uint32_t height = staged.height;
    std::vector<RGBA8> pixels(std::size_t{width} * height);
    if (staged.format == TexelFormat::Rgba8) {
        for (std::uint32_t y = 0; y < height; ++y) {
            std::memcpy(pixels.data() + std::size_t{y} * width, base + std::size_t{y} * staged.pitches[0], std::size_t{width} * 4u);
        }
    } else if (staged.format == TexelFormat::Rgb565) {
        // Staged before dumping began (stage takes RGBA8 while dumping): the 16-bit colours widened.
        for (std::uint32_t y = 0; y < height; ++y) {
            const std::uint8_t* const row = base + std::size_t{y} * staged.pitches[0];
            for (std::uint32_t x = 0; x < width; ++x) {
                const unsigned c = row[2u * x] | row[2u * x + 1u] << 8;
                const unsigned r = c >> 11, g = (c >> 5) & 63u, b = c & 31u;
                pixels[std::size_t{y} * width + x] =
                    RGBA8{static_cast<std::uint8_t>(r << 3 | r >> 2), static_cast<std::uint8_t>(g << 2 | g >> 4),
                          static_cast<std::uint8_t>(b << 3 | b >> 2), 0xFFu};
            }
        }
    } else {
        const std::uint32_t row = texel_row_bytes(staged.format, width);
        const std::uint32_t rows = texel_rows(staged.format, height);
        std::vector<std::uint8_t> packed(std::size_t{row} * rows);
        for (std::uint32_t y = 0; y < rows; ++y) {
            std::memcpy(packed.data() + std::size_t{y} * row, base + std::size_t{y} * staged.pitches[0], row);
        }
        // The staged bytes are the record's own (blocks copied as they are).
        detail::expand_record_level(staged.layout, packed.data(), width, height, pixels.data());
    }
    packs_.dump(name.hash, width, height, reinterpret_cast<const std::uint8_t*>(pixels.data()));
}

void TextureStore::stop_showing(Entry& entry) {
    if (entry.pack_slot != TexturePacks::kNone) {
        packs_.remove_user(entry.pack_slot);
        entry.pack_slot = TexturePacks::kNone;
    }
    entry.pack_waiting = false;
    if (entry.current.srv_index != entry.own.srv_index) {
        retire(std::move(entry.shown), entry.current.srv_index);
        entry.shown = gpu::TextureRef{};
    }
    entry.current = entry.own;
}

void TextureStore::show(Entry& entry, const TextureReplacement& replacement, std::uint32_t slot) {
    const std::uint32_t view = allocate_srv_index();
    backend_.write_view(view, gpu::raw(replacement.texture), replacement.levels);
    entry.shown = replacement.texture;
    entry.current = entry.own;
    entry.current.resource = gpu::raw(replacement.texture);
    entry.current.srv_index = view;
    entry.current.mip_levels = static_cast<std::uint8_t>(std::min(replacement.levels, 255u));
    entry.current.lod_shift = replacement.lod_shift;
    if (slot != TexturePacks::kNone && entry.own.width != 0u && replacement.width > entry.own.width) {
        // A pack's: its scale over the game's texture (own.width stays the game's size) shifts the samplers' LOD range.
        entry.current.lod_shift = static_cast<float>(
            std::log2(static_cast<double>(replacement.width) / static_cast<double>(entry.own.width)));
    }
    entry.current.lod_arbitrary = replacement.arbitrary;
    entry.current.authored_levels = false;  // the replacement's levels are its own (lod_arbitrary says how they pair)
    if (slot != TexturePacks::kNone) {
        entry.pack_slot = slot;
        packs_.add_user(slot);
    }
}

void TextureStore::wait_for(std::uint32_t slot, std::uint32_t id) {
    std::vector<std::uint32_t>& waiting = pack_waiters_[slot];
    if (std::find(waiting.begin(), waiting.end(), id) == waiting.end()) waiting.push_back(id);
}

// A slot whose replacement made room for one worth more: its entries draw the game's own textures again, and wait for it as
// at first.
void TextureStore::give_back(std::uint32_t slot) {
    for (std::uint32_t id = 0; id < entries_.size(); ++id) {
        Entry* const entry = entries_[id].get();
        if (entry == nullptr || entry->pack_slot != slot || entry->pack_waiting) continue;
        entry->pack_slot = TexturePacks::kNone;  // stop_showing: it stays the slot's user
        stop_showing(*entry);
        entry->pack_slot = slot;
        entry->pack_waiting = true;
        wait_for(slot, id);
        ++revision_;
    }
}

// Decides what stands for an entry: a pack's replacement, else the original.
void TextureStore::look_up(std::uint32_t id, Entry& entry) {
    const bool was_own = entry.current.srv_index == entry.own.srv_index;
    stop_showing(entry);
    if (entry.name.named) {
        const std::uint32_t slot = packs_.find(entry.name.hash);
        if (const TextureReplacement* const replacement = packs_.resident(slot)) {
            show(entry, *replacement, slot);
            ++pack_bound_;
            ++revision_;
            return;
        }
        if (slot != TexturePacks::kNone) {
            entry.pack_slot = slot;
            entry.pack_waiting = true;
            packs_.add_user(slot);
            wait_for(slot, id);
            if (!was_own) {
                ++revision_;
            }
            return;
        }
    }
    if (!was_own) {
        ++revision_;
    }
}

TextureHandle TextureStore::handle(std::uint32_t id) {
    if (movie_active_) [[unlikely]] {
        for (unsigned p = 0; p < 3u; ++p) {
            if (id == movie_ids_[p]) {
                backend_.note_named(movie_handles_[p].resource);
                return movie_handles_[p];
            }
        }
    } else if (id >= NEBULA_TEXTURE_MOVIE_Y && id <= NEBULA_TEXTURE_MOVIE_V) [[unlikely]] {
        // The movie's quad before its first picture: black, not an image that never came.
        return movie_black(id - NEBULA_TEXTURE_MOVIE_Y);
    }
    if (id < entries_.size() && entries_[id] != nullptr) {
        Entry& entry = *entries_[id];
        entry.named = frame_;
        if (entry.pack_slot != TexturePacks::kNone) packs_.note_drawn(entry.pack_slot);
        if (entry.dropped != 0u) [[unlikely]] {
            // Reduced for the budget and named again: it draws as it is and is made whole when there is room for it. With no room,
            // what it lacks is asked of the next enforce_budget, which makes room from the textures nothing names.
            if (entry.asked_at == ~std::uint64_t{0} || frame_ - entry.asked_at > 30u) {
                const std::uint64_t extra = entry.full_bytes > entry.bytes ? entry.full_bytes - entry.bytes : 0u;
                if (extra <= restore_room_ || (restore_room_ == kRestoreBytesPerFrame && extra <= restore_free_)) {
                    restore_room_ -= std::min(extra, restore_room_);
                    restore_free_ -= extra;
                    request_resize(id, entry, 0u);
                } else if (entry.demanded_at != frame_) {
                    entry.demanded_at = frame_;
                    restore_demand_ += extra;
                }
            }
        }
        backend_.note_named(entry.current.resource);
        return entry.current;
    }
    // An image that never came: blank. One that went with its scene is blank too and has lost nothing.
    const std::size_t word = id / 64u;
    const bool freed = word < freed_images_.size() && ((freed_images_[word] >> (id % 64u)) & 1u) != 0u;
    if (!freed && blank_images_.insert(id).second) {
        galaxy::loss::note(galaxy::loss::Kind::BlankTexture);
        std::fprintf(stderr, "[texture] no image for texture %u (drawn blank)\n", id);
    }
    return {};
}

void TextureStore::retire(gpu::TextureRef texture, std::uint32_t view, std::uint64_t evicted_bytes) {
    backend_.forget(gpu::raw(texture));  // no draw acquires it from now on
    if (retired_.empty()) {
        if (view != ~0u) {
            backend_.release_view(view);
            free_srv_indices_.push_back(view);
        }
        return;
    }
    evicting_bytes_ += evicted_bytes;
    retired_[frame_slot_].push_back(Retired{std::move(texture), view, evicted_bytes});
}

void TextureStore::request_resize(std::uint32_t id, Entry& entry, std::uint32_t drop) {
    entry.asked_at = frame_;
    const std::lock_guard guard(lock_);
    resize_requests_.push_back(ResizeRequest{id, drop});
}

namespace {
// How many top levels an entry can leave out: the chain has to keep a level, and that level at least 4 texels on its short side.
std::uint32_t most_dropped(std::uint32_t levels, std::uint32_t width, std::uint32_t height) noexcept {
    std::uint32_t most = std::min(levels > 1u ? levels - 1u : 0u, 31u);
    const std::uint32_t shortest = std::min(width, height);
    while (most != 0u && (shortest >> most) < 4u) {
        --most;
    }
    return most;
}
}  // namespace

// Video memory: past the budget (or when walks want reduced textures whole and nothing is free), the textures nothing has named
// for the longest leave out their top levels, the largest of equals first. Never a texture blank or a draw skipped: a request
// goes to the next take_ops, which stages the smaller image from the game's memory; the old texture draws until it is replaced.
void TextureStore::enforce_budget(std::uint64_t usage, std::uint64_t budget) {
    const std::uint64_t demand = std::exchange(restore_demand_, 0u);
    // Not before the frame slots exist.
    if (retired_.empty()) {
        restore_room_ = 0u;
        restore_free_ = 0u;
        return;
    }
    // A dump wants every image whole, and an unknown budget limits nothing.
    // Out of video memory a moment ago: nothing comes back whole for a while (it would be refused again).
    const bool refused = frame_ < refused_until_frame_;
    if (budget == 0u || packs_.dumping()) {
        near_budget_ = false;
        restore_free_ = refused ? 0u : ~std::uint64_t{0};
        restore_room_ = std::min(kRestoreBytesPerFrame, restore_free_);
        return;
    }
    // What the textures replaced earlier still hold will be gone once their frames finish: it counts as freed already.
    const std::uint64_t pending = std::min(evicting_bytes_, usage);
    const std::uint64_t held = usage - pending;
    // Reduced textures come back up to 90% of the budget. Where they are asked for and would pass it, those nothing names make
    // room, down to 80% with the demand: between the two lines there is no usage at which one asked for neither comes nor has
    // room made for it.
    const std::uint64_t full = budget - budget / 10u;
    near_budget_ = held > full;
    const std::uint64_t calm = budget - budget / 5u;
    restore_free_ = held < full && !refused ? full - held : 0u;
    restore_room_ = std::min(kRestoreBytesPerFrame, restore_free_);
    // Down to 95% of the budget when over it, so the next frame is not over again.
    std::uint64_t need = 0u;
    if (held > budget) {
        need = held - (budget - budget / 20u);
    }
    const std::uint64_t wanted = held + demand;
    if (demand != 0u && wanted > full) {
        need = std::max(need, wanted - calm);
    }
    // The device refused memory the budget thought it had: a batch of reductions whatever the usage says.
    if (refused_) {
        need = kReduceBytesPerBatch;
    }
    need = std::min(need, kReduceBytesPerBatch);
    if (need == 0u || frame_ < reduce_after_frame_) {
        return;
    }
    refused_ = false;
    // Not named by this frame's walks or by any frame in flight (a table writes its handles in the walk that names it).
    const std::uint64_t idle = static_cast<std::uint64_t>(retired_.size()) + 2u;
    struct Candidate {
        std::uint32_t id;
        std::uint64_t named, bytes;
    };
    std::vector<Candidate> found;
    for (std::uint32_t id = 0; id < entries_.size(); ++id) {
        const Entry* const entry = entries_[id].get();
        if (entry != nullptr && entry->texture && entry->bytes != 0u && frame_ - entry->named > idle &&
            (entry->asked_at == ~std::uint64_t{0} || frame_ - entry->asked_at > 30u) &&
            entry->dropped < most_dropped(entry->full_levels, entry->own.width, entry->own.height)) {
            found.push_back(Candidate{id, entry->named, entry->bytes});
        }
    }
    if (found.empty()) {
        return;
    }
    {
        // Only an id whose image the game still keeps can be staged again.
        const std::lock_guard guard(lock_);
        std::erase_if(found, [this](const Candidate& candidate) { return sources_.find(candidate.id) == sources_.end(); });
    }
    std::sort(found.begin(), found.end(), [](const Candidate& a, const Candidate& b) {
        return a.named != b.named ? a.named < b.named : a.bytes > b.bytes;
    });
    for (const Candidate& candidate : found) {
        if (need == 0u) {
            break;
        }
        Entry& entry = *entries_[candidate.id];
        const std::uint32_t most = most_dropped(entry.full_levels, entry.own.width, entry.own.height);
        // The fewest levels that free what is needed (each is a quarter of the size), at least one.
        std::uint32_t drop = entry.dropped + 1u;
        std::uint64_t freed = entry.bytes - (entry.bytes >> 2u);
        while (freed < need && drop < most) {
            ++drop;
            freed = entry.bytes - (entry.bytes >> (2u * (drop - entry.dropped)));
        }
        request_resize(candidate.id, entry, drop);
        need -= std::min(need, freed);
        reduce_after_frame_ = frame_ + kReduceBatchFrames;
    }
}

TextureStore::BudgetStats TextureStore::budget_stats() const {
    BudgetStats stats;
    for (const std::unique_ptr<Entry>& entry : entries_) {
        if (entry == nullptr || !entry->texture) {
            continue;
        }
        ++stats.resident;
        stats.resident_bytes += entry->bytes;
        if (entry->own.generated_mips && entry->full_levels > 1u) {
            ++stats.made;
            stats.made_held += entry->trimmed ? 0u : 1u;
        }
        if (entry->dropped != 0u) {
            ++stats.reduced;
            stats.reduced_bytes += entry->full_bytes > entry->bytes ? entry->full_bytes - entry->bytes : 0u;
        }
    }
    stats.reductions = reductions_;
    stats.freed_bytes = freed_bytes_total_;
    stats.restores = restores_;
    return stats;
}

std::uint32_t TextureStore::allocate_srv_index() {
    if (!free_srv_indices_.empty()) {
        const std::uint32_t index = free_srv_indices_.back();
        free_srv_indices_.pop_back();
        return index;
    }
    if (next_srv_index_ == NEBULA_NONE32) {
        throw std::runtime_error("[TextureStore] native texture IDs exhausted");
    }
    backend_.ensure_view(next_srv_index_);
    return next_srv_index_++;
}

void TextureStore::configure_texture_packs(const TexturePackSettings& settings) {
    if (!stager_set_) {
        // Before any load exists: the loader threads read it.
        packs_.set_stager([this](std::uint64_t size) { return backend_.create_upload_chunk(size); });
        packs_.set_block_forms({backend_.supports_bc1(), backend_.supports_bc7(), backend_.supports_rgb565()});
        packs_.set_cache_folder(nebula_texture_pack_cache_directory());
        if constexpr (TextureBackend::kMakesAnywhere) {
            packs_.set_maker([this](const TexturePackPixels& staged) {
                const TextureBackend::Levels fill{&*staged.staging, 0u, staged.offsets.data(), staged.pitches.data()};
                return backend_.make_texture(staged.width, staged.height, staged.level_count, staged.format, true, &fill);
            });
        }
        stager_set_ = true;
    }
    packs_.configure(settings);
    dumping_.store(packs_.dumping(), std::memory_order_relaxed);
    publish_replacements_coming();
}

void TextureStore::apply_texture_packs() {
    if (!backend_.has_upload_list() || retired_.empty()) {
        return;
    }
    const auto apply_start = std::chrono::steady_clock::now();
    using Clock = std::chrono::steady_clock;
    const auto ns_since = [](Clock::time_point from) {
        return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - from).count());
    };
    std::uint64_t create_ns = 0u, record_ns = 0u, swap_ns = 0u;
    std::uint32_t largest = 0u;
    const bool hurried = replacements_hurried_.load(std::memory_order_relaxed);
    packs_.set_hurried(hurried);
    if (packs_.pump(pack_uploads_, hurried ? TexturePacks::kUploadBytesHurried : TexturePacks::kUploadBytesPerFrame)) {
        // New index, packs turned off, or dumping toggled: every texture is looked up again. All let go of their slot first:
        // a number of the old index is another picture's in the new one, whose user must not be counted off by it.
        pack_waiters_.clear();
        ++revision_;
        for (const std::unique_ptr<Entry>& entry : entries_) {
            if (entry != nullptr) stop_showing(*entry);
        }
        for (std::uint32_t id = 0; id < entries_.size(); ++id) {
            if (entries_[id] != nullptr) {
                look_up(id, *entries_[id]);
            }
        }
    }
    for (const std::uint32_t slot : packs_.take_given_back()) give_back(slot);
    // At most ~3 ms of uploads a frame (at least one); the rest wait, so a pack's first textures never stall a
    // frame (a 2048x2048 level chain is 22 MB to stage). While a loaded scene waits for them behind its loading
    // screen, most of a frame.
    const auto apply_budget = std::chrono::microseconds(hurried ? 12000 : 3000);
    const std::uint64_t pump_ns = ns_since(apply_start);
    std::size_t done = 0;
    for (; done < pack_uploads_.size(); ++done) {
        if (done != 0u && std::chrono::steady_clock::now() - apply_start > apply_budget) {
            break;
        }
        auto& [slot, pixels] = pack_uploads_[done];
        if (!packs_.uploading(slot)) {
            continue;  // handed out under an index replaced since
        }
        TextureReplacement replacement{};
        try {
            if (pixels.staging && pixels.level_count != 0u) {
                // Staged by the loader, its texture made there too (or here when it could not be): record the copy; the
                // buffer lives until this slot comes round.
                std::uint64_t allocation_bytes = 0;
                largest = std::max({largest, pixels.width, pixels.height});
                auto step = Clock::now();
                gpu::TextureRef texture;
                bool filled = false;
                if (pixels.made) {
                    backend_.adopt_texture(*pixels.made);
                    allocation_bytes = pixels.made->allocation_bytes;
                    filled = pixels.made->filled;
                    texture = std::move(pixels.made->texture);
                    pixels.made.reset();
                } else {
                    texture = backend_.create_texture(pixels.width, pixels.height, pixels.level_count, allocation_bytes,
                                                      pixels.format, true);
                }
                create_ns += ns_since(step);
                if (texture) {
                    step = Clock::now();
                    if (!filled) {
                        backend_.record_upload(gpu::raw(texture), false, *pixels.staging, 0u, pixels.width, pixels.height,
                                               pixels.level_count, pixels.offsets.data(), pixels.pitches.data());
                    }
                    record_ns += ns_since(step);
                    pack_staging_[frame_slot_].push_back(std::move(*pixels.staging));
                    pixels.staging.reset();
                    replacement.texture = std::move(texture);
                    replacement.width = pixels.width;
                    replacement.height = pixels.height;
                    replacement.levels = pixels.level_count;
                    replacement.bytes = allocation_bytes;
                }
            } else if (!pixels.levels.empty()) {
                const auto levels = static_cast<unsigned>(pixels.levels.size());
                std::vector<std::uint64_t> offsets;
                std::vector<std::uint32_t> pitches;
                const std::uint64_t staging_size =
                    texture_pack_staging_layout(pixels.format, pixels.width, pixels.height, levels, offsets, pitches);
                std::uint64_t offset = 0u;
                ChunkRef chunk = allocate_staging(staging_size, offset);
                std::uint8_t* const base = chunk->cpu_base + offset;
                for (unsigned l = 0; l < levels; ++l) {
                    const std::uint32_t bytes = pixels.row_bytes(l);
                    for (std::uint32_t row = 0; row < pixels.rows(l); ++row) {
                        std::memcpy(base + offsets[l] + static_cast<std::uint64_t>(row) * pitches[l],
                                    pixels.levels[l].data() + static_cast<std::size_t>(row) * bytes, bytes);
                    }
                }
                std::uint64_t allocation_bytes = 0;
                gpu::TextureRef texture = backend_.create_texture(pixels.width, pixels.height, levels, allocation_bytes,
                                                                  pixels.format, true);
                if (texture) {
                    backend_.record_upload(gpu::raw(texture), false, *chunk, offset, pixels.width, pixels.height, levels,
                                           offsets.data(), pitches.data());
                    keep(std::move(chunk));
                    replacement.texture = std::move(texture);
                    replacement.width = pixels.width;
                    replacement.height = pixels.height;
                    replacement.levels = levels;
                    replacement.bytes = allocation_bytes;
                }
            }
        } catch (const std::exception& error) {
            std::cerr << "[texture-pack] upload failed: " << error.what() << '\n';
            replacement = {};
        }
        const auto swap_start = Clock::now();
        pixels = {};
        if (!replacement.texture) {
            packs_.refuse(slot);  // out of video memory or staging: the original stays, and the slot waits for room
            continue;
        }
        packs_.make_resident(slot, std::move(replacement));
        const auto waiting = pack_waiters_.find(slot);
        const TextureReplacement* const resident = packs_.resident(slot);
        if (waiting == pack_waiters_.end() || resident == nullptr) {
            continue;
        }
        for (const std::uint32_t id : waiting->second) {
            Entry* const entry = id < entries_.size() ? entries_[id].get() : nullptr;
            if (entry == nullptr || entry->pack_slot != slot || !entry->pack_waiting) {
                continue;
            }
            stop_showing(*entry);
            show(*entry, *resident, slot);
            ++pack_swapped_;
            ++revision_;
        }
        pack_waiters_.erase(waiting);
        swap_ns += ns_since(swap_start);
    }
    pack_uploads_.erase(pack_uploads_.begin(), pack_uploads_.begin() + static_cast<std::ptrdiff_t>(done));
    publish_replacements_coming();
    const auto apply_ns = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - apply_start).count());
    pack_apply_ns_ += apply_ns;
    pack_apply_max_ns_ = std::max(pack_apply_max_ns_, apply_ns);
    if (!hurried && apply_ns > 4'000'000u && pack_slow_reported_ < 64u) {
        ++pack_slow_reported_;
        std::cerr << "[texture-pack] frame " << pack_stats_frame_ << ": " << static_cast<double>(apply_ns) / 1.0e6
                  << " ms for " << done << " replacements (largest " << largest << "): find "
                  << static_cast<double>(pump_ns) / 1.0e6 << ", create " << static_cast<double>(create_ns) / 1.0e6
                  << ", copy " << static_cast<double>(record_ns) / 1.0e6 << ", swap "
                  << static_cast<double>(swap_ns) / 1.0e6 << '\n';
    }
    ++pack_stats_frame_;
    if ((packs_.enabled() || packs_.dumping()) && pack_stats_report_.due()) {
        const TexturePacks::Stats stats = packs_.stats();
        if (stats.no_room != pack_no_room_) {
            pack_no_room_ = stats.no_room;
            std::cerr << "[texture-pack] " << stats.no_room << " of the " << stats.in_use
                      << " replacements in use have no room in " << (stats.budget_bytes >> 20u)
                      << " MB; those of what is drawn come first\n";
        }
        std::cerr << "[texture-pack] names=" << stats.names << " named=" << pack_named_
                  << " apply-ms=" << static_cast<double>(pack_apply_ns_) / 1.0e6
                  << " apply-max-ms=" << static_cast<double>(pack_apply_max_ns_) / 1.0e6
                  << " bound=" << pack_bound_ << " swapped=" << pack_swapped_ << " loads=" << stats.loads
                  << " failures=" << stats.load_failures << " uploads=" << stats.uploads
                  << " upload-mb=" << (stats.upload_bytes >> 20u) << " resident=" << stats.resident
                  << " resident-mb=" << (stats.resident_bytes >> 20u) << " evictions=" << stats.evictions
                  << " deferred=" << stats.deferred << " load-ms=" << stats.load_ms << " dumped=" << stats.dumped
                  << " in-use=" << stats.in_use << " coming=" << stats.coming << " no-room=" << stats.no_room
                  << " budget-mb=" << (stats.budget_bytes >> 20u) << '\n';
        if (galaxy::diagnosing(galaxy::kDiagnoseMemory)) packs_.write_slots(std::cerr);
    }
}

void TextureStore::set_movie_override(const MovieFrameMark& mark, const MovieFrame* frame) {
    if (frame == nullptr || mark.frame < 0 || !frame->staging || frame->width == 0u || frame->height == 0u) {
        if (movie_active_) {
            ++revision_;
        }
        movie_active_ = false;
        movie_frame_ = -1;
        movie_staging_seen_ = nullptr;
        return;
    }
    // The movie quad's planes (nebula_game_api.h), never an image's id.
    constexpr std::array<std::uint32_t, 3> ids{NEBULA_TEXTURE_MOVIE_Y, NEBULA_TEXTURE_MOVIE_U, NEBULA_TEXTURE_MOVIE_V};
    const bool new_picture = frame->frame != movie_frame_ || frame->staging.get() != movie_staging_seen_;
    const bool same_planes = movie_active_ && ids == movie_ids_ && mark.width == movie_handles_[0].width &&
                             mark.height == movie_handles_[0].height;
    if ((same_planes && !new_picture) || !backend_.has_upload_list() || retired_.empty()) {
        return;
    }
    if (new_picture) {
        movie_ring_at_ = (movie_ring_at_ + 1u) % kMovieRing;
        for (unsigned p = 0; p < 3u; ++p) {
            const std::uint32_t w = p == 0u ? frame->width : (frame->width + 1u) / 2u;
            const std::uint32_t h = p == 0u ? frame->height : (frame->height + 1u) / 2u;
            MoviePlane& plane = movie_ring_[movie_ring_at_][p];
            if (!plane.texture || plane.width != w || plane.height != h || plane.hdr10 != frame->hdr10) {
                if (plane.texture) {
                    // Another size or form: the old texture and its slot retire after the frames that may still read them.
                    retire(std::move(plane.texture), plane.srv_index);
                }
                std::uint64_t bytes = 0;
                plane.texture = backend_.create_texture(w, h, 1u, bytes, frame->hdr10 ? TexelFormat::R16 : TexelFormat::R8);
                plane.width = w;
                plane.height = h;
                plane.hdr10 = frame->hdr10;
                plane.uploaded = false;
                plane.srv_index = allocate_srv_index();
                backend_.write_view(plane.srv_index, gpu::raw(plane.texture), 1u);
            }
            const std::uint64_t level_offset = 0u;
            const std::uint32_t pitch = frame->pitches[p];
            backend_.record_upload(gpu::raw(plane.texture), plane.uploaded, *frame->staging, frame->offsets[p], w, h, 1u,
                                   &level_offset, &pitch);
            plane.uploaded = true;
        }
        movie_staging_[frame_slot_].push_back(frame->staging);
        movie_frame_ = frame->frame;
        movie_siting_ = frame->chroma_siting;
        movie_staging_seen_ = frame->staging.get();
    }
    movie_ids_ = ids;
    for (unsigned p = 0; p < 3u; ++p) {
        // The movie's chroma planes are half the luma plane's size each way.
        const MoviePlane& plane = movie_ring_[movie_ring_at_][p];
        TextureHandle handle{};
        handle.resource = gpu::raw(plane.texture);
        handle.srv_index = plane.srv_index;
        handle.width = static_cast<std::uint32_t>(p == 0u ? mark.width : mark.width >> 1u);
        handle.height = static_cast<std::uint32_t>(p == 0u ? mark.height : mark.height >> 1u);
        handle.mip_levels = 1u;
        movie_handles_[p] = handle;
    }
    movie_active_ = true;
    ++revision_;
}

TextureHandle TextureStore::movie_black(unsigned plane) {
    if (!movie_black_[0].texture) {
        if (!backend_.has_upload_list()) {
            return {};  // no frame to write them in yet: this draw reads nothing (the frame after has them)
        }
        // One texel a plane, each at its own placement in one staging chunk of its own, kept with them.
        const std::uint64_t step = TextureBackend::kPlacementAlignment;
        auto* chunk = new TextureBackend::UploadChunk(backend_.create_upload_chunk(3u * step));
        movie_black_staging_ = ChunkRef(chunk, [](TextureBackend::UploadChunk* gone) {
            TextureBackend::release_upload_chunk(*gone);
            delete gone;
        });
        const std::uint32_t pitch = TextureBackend::kPitchAlignment;
        const std::uint64_t level_offset = 0u;
        for (unsigned p = 0; p < 3u; ++p) {
            chunk->cpu_base[p * step] = p == 0u ? 0u : 128u;
            MoviePlane& black = movie_black_[p];
            std::uint64_t bytes = 0;
            black.texture = backend_.create_texture(1u, 1u, 1u, bytes, TexelFormat::R8);
            black.width = 1u;
            black.height = 1u;
            black.srv_index = allocate_srv_index();
            backend_.write_view(black.srv_index, gpu::raw(black.texture), 1u);
            backend_.record_upload(gpu::raw(black.texture), false, *chunk, p * step, 1u, 1u, 1u, &level_offset, &pitch);
            black.uploaded = true;
        }
    }
    const MoviePlane& black = movie_black_[plane];
    backend_.note_named(gpu::raw(black.texture));
    TextureHandle handle{};
    handle.resource = gpu::raw(black.texture);
    handle.srv_index = black.srv_index;
    handle.width = 1u;
    handle.height = 1u;
    handle.mip_levels = 1u;
    return handle;
}

std::uint64_t texture_convert_ns() noexcept {
    return tConvertNs;
}

}  // namespace galaxy::render
