// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The game's movies (movie_playback.h). The cooked movie decodes with galaxy/movie_video.h on its own thread. An HD
// replacement decodes with Media Foundation's source reader on Windows, on the GPU's video decoder where it has one for
// the format (through a D3D11 device), else in software; its planes are JPEG's YCbCr of that picture.

#include "galaxy/render/movie_playback.h"
#include "galaxy/windows_power.h"
#include "galaxy/cpu_count.h"
#include "galaxy/movie_video.h"
#include "galaxy/path_text.h"

#include "galaxy/crash_report.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <exception>
#include <fstream>
#include <iostream>
#include <iterator>
#include <optional>
#include <unordered_map>
#include <system_error>
#include <thread>
#include <utility>

#if defined(NEBULA_AV1)
#include <dav1d/dav1d.h>
#endif

#if defined(_WIN32)
#include "galaxy/windows_api.h"
#include "galaxy/windows_later.h"
#include <d3d11.h>
#include <d3d10.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <propvarutil.h>
#include <wrl/client.h>
#endif

namespace galaxy::render {

namespace {

// Decoded frames kept ahead of the game: 133 ms at 60 fps, room for a slow frame of the decoder or the copy back.
constexpr std::size_t kAhead = 8;
constexpr std::size_t kPoolLimit = 16;    // upload buffers a movie may hold (ahead, shown, in flight)
constexpr const char* kExtensions[] = {".mp4", ".m4v", ".mov", ".mkv", ".webm", ".avi", ".wmv"};

std::atomic<std::uint32_t> g_replacement_movie_size{0u};

std::string ascii_lower(std::string text) {
    for (char& c : text) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return text;
}

}  // namespace

std::uint64_t movie_plane_layout(std::uint32_t width, std::uint32_t height, std::array<std::uint64_t, 3>& offsets,
                                 std::array<std::uint32_t, 3>& pitches, std::uint32_t texel) noexcept {
    std::uint64_t size = 0;
    for (unsigned p = 0; p < 3u; ++p) {
        const std::uint32_t w = p == 0u ? width : (width + 1u) / 2u;
        const std::uint32_t h = p == 0u ? height : (height + 1u) / 2u;
        size = (size + TextureBackend::kPlacementAlignment - 1u) &
               ~static_cast<std::uint64_t>(TextureBackend::kPlacementAlignment - 1u);
        offsets[p] = size;
        pitches[p] = (w * texel + TextureBackend::kPitchAlignment - 1u) & ~(TextureBackend::kPitchAlignment - 1u);
        size += static_cast<std::uint64_t>(pitches[p]) * h;
    }
    return size;
}

namespace {

std::uint8_t clamp_byte(std::int32_t value) {
    return static_cast<std::uint8_t>(std::clamp(value, 0, 255));
}

// Rows of a picture converted in bands on a few worker threads and the calling one: a 4K frame's planes in a few
// milliseconds on a four-core CPU, where one thread would take most of a frame's time.
class RowBands {
public:
    RowBands() {
        // Half the logical processors help the calling thread; a picture uses as many bands as it has rows for (run).
        const unsigned cores = logical_cores();
        const unsigned helpers = cores > 2u ? cores / 2u : 0u;
        for (unsigned i = 0; i < helpers; ++i) {
            workers_.emplace_back([this, i] { work(i); });
        }
    }
    ~RowBands() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            stop_ = true;
        }
        start_.notify_all();
        for (std::thread& worker : workers_) worker.join();
    }

    // fn(first, end) over [0, rows), one band per thread; returns when every band is done. One caller at a time.
    void run(std::uint32_t rows, const std::function<void(std::uint32_t, std::uint32_t)>& fn) {
        // A band is at least 64 rows: a small picture does not wake helpers it cannot use.
        const auto bands = static_cast<std::uint32_t>(std::min<std::size_t>(workers_.size() + 1u, std::max(1u, rows / 64u)));
        if (bands == 1u || rows < 64u) {
            fn(0u, rows);
            return;
        }
        const std::lock_guard<std::mutex> caller(caller_);
        {
            std::lock_guard<std::mutex> lock(mutex_);
            fn_ = &fn;
            rows_ = rows;
            bands_ = bands;
            pending_ = bands - 1u;
            ++generation_;
        }
        start_.notify_all();
        fn(rows * (bands - 1u) / bands, rows);
        std::unique_lock<std::mutex> lock(mutex_);
        done_.wait(lock, [&] { return pending_ == 0u; });
        fn_ = nullptr;
    }

private:
    void work(unsigned band) {
        std::uint64_t seen = 0;
        for (;;) {
            const std::function<void(std::uint32_t, std::uint32_t)>* fn = nullptr;
            std::uint32_t begin = 0;
            std::uint32_t end = 0;
            bool idle = false;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                start_.wait(lock, [&] { return stop_ || generation_ != seen; });
                if (stop_) return;
                seen = generation_;
                fn = fn_;
                begin = rows_ * band / bands_;
                end = rows_ * (band + 1u) / bands_;
                idle = band + 1u >= bands_;  // the caller takes the last band; helpers past the bands in use sit this one out
            }
            if (idle) {
                continue;
            }
            (*fn)(begin, end);
            std::lock_guard<std::mutex> lock(mutex_);
            if (--pending_ == 0u) done_.notify_one();
        }
    }

    std::vector<std::thread> workers_;
    std::mutex caller_;
    std::mutex mutex_;
    std::condition_variable start_;
    std::condition_variable done_;
    const std::function<void(std::uint32_t, std::uint32_t)>* fn_ = nullptr;
    std::uint32_t rows_ = 0;
    std::uint32_t bands_ = 1;
    std::uint32_t pending_ = 0;
    std::uint64_t generation_ = 0;
    bool stop_ = false;
};

RowBands& row_bands() {
    static RowBands bands;
    return bands;
}

}  // namespace

void convert_bgra_to_movie_planes(const std::uint8_t* bgra, std::uint32_t width, std::uint32_t height,
                                  std::int32_t stride, std::uint8_t* out, const std::array<std::uint64_t, 3>& offsets,
                                  const std::array<std::uint32_t, 3>& pitches) noexcept {
    // JFIF: Y = .299R + .587G + .114B; Cb = 128 - .168736R - .331264G + .5B; Cr = 128 + .5R - .418688G - .081312B
    // (16-bit fixed point), chroma from each 2x2 block's mean.
    const std::uint32_t cw = (width + 1u) / 2u;
    const std::uint32_t ch = (height + 1u) / 2u;
    row_bands().run(ch, [&](std::uint32_t first, std::uint32_t end) {
        for (std::uint32_t j = first; j < end; ++j) {
            const std::uint32_t y0 = j * 2u;
            const std::uint32_t y1 = std::min(y0 + 1u, height - 1u);
            for (std::uint32_t y = y0; y <= y1; ++y) {
                const std::uint8_t* row = bgra + static_cast<std::ptrdiff_t>(y) * stride;
                std::uint8_t* luma = out + offsets[0] + static_cast<std::uint64_t>(y) * pitches[0];
                for (std::uint32_t x = 0; x < width; ++x) {
                    const int b = row[x * 4u];
                    const int g = row[x * 4u + 1u];
                    const int r = row[x * 4u + 2u];
                    luma[x] = clamp_byte((19595 * r + 38470 * g + 7471 * b + 32768) >> 16);
                }
            }
            const std::uint8_t* row0 = bgra + static_cast<std::ptrdiff_t>(y0) * stride;
            const std::uint8_t* row1 = bgra + static_cast<std::ptrdiff_t>(y1) * stride;
            std::uint8_t* cb = out + offsets[1] + static_cast<std::uint64_t>(j) * pitches[1];
            std::uint8_t* cr = out + offsets[2] + static_cast<std::uint64_t>(j) * pitches[2];
            for (std::uint32_t x = 0; x < cw; ++x) {
                const std::uint32_t x0 = x * 2u * 4u;
                const std::uint32_t x1 = std::min(x * 2u + 1u, width - 1u) * 4u;
                const int b = row0[x0] + row0[x1] + row1[x0] + row1[x1];
                const int g = row0[x0 + 1u] + row0[x1 + 1u] + row1[x0 + 1u] + row1[x1 + 1u];
                const int r = row0[x0 + 2u] + row0[x1 + 2u] + row1[x0 + 2u] + row1[x1 + 2u];
                // Sums of four: the coefficients carry a quarter.
                cb[x] = clamp_byte(128 + ((-11059 * r - 21709 * g + 32768 * b + 131072) >> 18));
                cr[x] = clamp_byte(128 + ((32768 * r - 27439 * g - 5329 * b + 131072) >> 18));
            }
        }
    });
}

MovieYuvTransform movie_yuv_transform(bool bt709, bool full_range) noexcept {
    const double kr = bt709 ? 0.2126 : 0.299;
    const double kb = bt709 ? 0.0722 : 0.114;
    const double kg = 1.0 - kr - kb;
    const double luma_range = full_range ? 255.0 : 219.0;
    const double chroma_range = full_range ? 255.0 : 224.0;
    // The source's RGB per unit chroma: R = Y + rr Cr, G = Y + gb Cb + gr Cr, B = Y + bb Cb.
    const double rr = 2.0 * (1.0 - kr);
    const double bb = 2.0 * (1.0 - kb);
    const double gb = -2.0 * kb * (1.0 - kb) / kg;
    const double gr = -2.0 * kr * (1.0 - kr) / kg;
    // JPEG's rows (BT.601, full range).
    const double y_r = 0.299, y_g = 0.587, y_b = 0.114;
    const double cb_r = -0.168736, cb_g = -0.331264, cb_b = 0.5;
    const double cr_r = 0.5, cr_g = -0.418688, cr_b = -0.081312;
    const auto fixed = [](double value) { return static_cast<std::int32_t>(std::lround(value * 65536.0)); };
    const double scale = 255.0 / chroma_range;
    MovieYuvTransform t{};
    t.y0 = full_range ? 0 : 16;
    t.ky = fixed(255.0 / luma_range);
    t.kyb = fixed((y_g * gb + y_b * bb) * scale);
    t.kyr = fixed((y_r * rr + y_g * gr) * scale);
    t.kbb = fixed((cb_g * gb + cb_b * bb) * scale);
    t.kbr = fixed((cb_r * rr + cb_g * gr) * scale);
    t.krb = fixed((cr_g * gb + cr_b * bb) * scale);
    t.krr = fixed((cr_r * rr + cr_g * gr) * scale);
    return t;
}

namespace {

// 4:2:0 chroma at `cb` and `cr`, `step` bytes between a row's samples (2 for NV12's pairs, 1 for I420's planes), into
// the planes.
void convert_420_to_movie_planes(const std::uint8_t* y, std::int32_t y_pitch, const std::uint8_t* cb_in,
                                 const std::uint8_t* cr_in, std::int32_t uv_pitch, std::uint32_t step,
                                 std::uint32_t width, std::uint32_t height, const MovieYuvTransform& t,
                                 std::uint8_t* out, const std::array<std::uint64_t, 3>& offsets,
                                 const std::array<std::uint32_t, 3>& pitches) noexcept {
    const std::uint32_t cw = (width + 1u) / 2u;
    const std::uint32_t ch = (height + 1u) / 2u;
    // A source already in JPEG's YCbCr (full-range BT.601): the planes are its own bytes.
    const bool identity = t.y0 == 0 && t.ky == 65536 && t.kyb == 0 && t.kyr == 0 && t.kbb == 65536 && t.kbr == 0 &&
                          t.krb == 0 && t.krr == 65536;
    const std::int32_t luma_bias = 32768 - t.ky * t.y0;
    row_bands().run(ch, [&](std::uint32_t first, std::uint32_t end) {
        for (std::uint32_t j = first; j < end; ++j) {
            const std::uint8_t* cb_row = cb_in + static_cast<std::ptrdiff_t>(j) * uv_pitch;
            const std::uint8_t* cr_row = cr_in + static_cast<std::ptrdiff_t>(j) * uv_pitch;
            std::uint8_t* cb_out = out + offsets[1] + static_cast<std::uint64_t>(j) * pitches[1];
            std::uint8_t* cr_out = out + offsets[2] + static_cast<std::uint64_t>(j) * pitches[2];
            const std::uint32_t rows = std::min(2u, height - j * 2u);
            for (std::uint32_t r = 0; r < rows; ++r) {
                const std::uint8_t* luma = y + static_cast<std::ptrdiff_t>(j * 2u + r) * y_pitch;
                std::uint8_t* luma_out = out + offsets[0] + static_cast<std::uint64_t>(j * 2u + r) * pitches[0];
                if (identity) {
                    std::memcpy(luma_out, luma, width);
                    continue;
                }
                for (std::uint32_t i = 0; i < cw; ++i) {
                    const std::int32_t cb = static_cast<std::int32_t>(cb_row[i * step]) - 128;
                    const std::int32_t cr = static_cast<std::int32_t>(cr_row[i * step]) - 128;
                    const std::int32_t bias = luma_bias + t.kyb * cb + t.kyr * cr;
                    const std::uint32_t x0 = i * 2u;
                    const std::uint32_t x1 = std::min(x0 + 1u, width - 1u);
                    luma_out[x0] = clamp_byte((t.ky * luma[x0] + bias) >> 16);
                    luma_out[x1] = clamp_byte((t.ky * luma[x1] + bias) >> 16);
                }
            }
            for (std::uint32_t i = 0; i < cw; ++i) {
                if (identity) {
                    cb_out[i] = cb_row[i * step];
                    cr_out[i] = cr_row[i * step];
                    continue;
                }
                const std::int32_t cb = static_cast<std::int32_t>(cb_row[i * step]) - 128;
                const std::int32_t cr = static_cast<std::int32_t>(cr_row[i * step]) - 128;
                cb_out[i] = clamp_byte(128 + ((t.kbb * cb + t.kbr * cr + 32768) >> 16));
                cr_out[i] = clamp_byte(128 + ((t.krb * cb + t.krr * cr + 32768) >> 16));
            }
        }
    });
}

}  // namespace

void convert_nv12_to_movie_planes(const std::uint8_t* y, std::int32_t y_pitch, const std::uint8_t* uv,
                                  std::int32_t uv_pitch, std::uint32_t width, std::uint32_t height,
                                  const MovieYuvTransform& t, std::uint8_t* out,
                                  const std::array<std::uint64_t, 3>& offsets,
                                  const std::array<std::uint32_t, 3>& pitches) noexcept {
    convert_420_to_movie_planes(y, y_pitch, uv, uv + 1, uv_pitch, 2u, width, height, t, out, offsets, pitches);
}

void convert_i420_to_movie_planes(const std::uint8_t* y, std::int32_t y_pitch, const std::uint8_t* u,
                                  const std::uint8_t* v, std::int32_t uv_pitch, std::uint32_t width,
                                  std::uint32_t height, const MovieYuvTransform& t, std::uint8_t* out,
                                  const std::array<std::uint64_t, 3>& offsets,
                                  const std::array<std::uint32_t, 3>& pitches) noexcept {
    convert_420_to_movie_planes(y, y_pitch, u, v, uv_pitch, 1u, width, height, t, out, offsets, pitches);
}

void convert_i420_10_to_movie_planes(const std::uint8_t* y, std::ptrdiff_t y_pitch, const std::uint8_t* u,
                                     const std::uint8_t* v, std::ptrdiff_t uv_pitch, std::uint32_t width,
                                     std::uint32_t height, const MovieYuvTransform& t, std::uint32_t frame,
                                     std::uint8_t* out, const std::array<std::uint64_t, 3>& offsets,
                                     const std::array<std::uint32_t, 3>& pitches) noexcept {
    const auto& ranks = blue_noise_ranks();
    // The noise's place moves by the frame, so a still picture's grain never stands.
    const std::uint32_t sx = frame * 37u, sy = frame * 23u;
    const std::uint32_t cw = (width + 1u) / 2u, ch = (height + 1u) / 2u;
    // Sums at 16.16 of ten-bit codes: an eight-bit code is four of them, 18 bits up, and the noise fills those bits.
    const auto noise = [&ranks](std::uint32_t x, std::uint32_t row) {
        return static_cast<std::int64_t>(ranks[(row % kBlueNoiseSize) * kBlueNoiseSize + x % kBlueNoiseSize]) * 64 + 32;
    };
    const auto byte_of = [](std::int64_t sum) { return static_cast<std::uint8_t>(std::clamp<std::int64_t>(sum >> 18, 0, 255)); };
    constexpr std::int64_t kMiddle = std::int64_t{128} << 18;
    row_bands().run(ch, [&](std::uint32_t first, std::uint32_t last) {
        for (std::uint32_t j = first; j < last; ++j) {
            const auto* cb_row = reinterpret_cast<const std::uint16_t*>(u + static_cast<std::ptrdiff_t>(j) * uv_pitch);
            const auto* cr_row = reinterpret_cast<const std::uint16_t*>(v + static_cast<std::ptrdiff_t>(j) * uv_pitch);
            for (std::uint32_t r = j * 2u; r < std::min(j * 2u + 2u, height); ++r) {
                const auto* luma = reinterpret_cast<const std::uint16_t*>(y + static_cast<std::ptrdiff_t>(r) * y_pitch);
                std::uint8_t* luma_out = out + offsets[0] + static_cast<std::uint64_t>(r) * pitches[0];
                for (std::uint32_t x = 0; x < width; ++x) {
                    luma_out[x] = byte_of(std::int64_t{t.ky} * (luma[x] - t.y0 * 4) + std::int64_t{t.kyb} * (cb_row[x / 2u] - 512) +
                                          std::int64_t{t.kyr} * (cr_row[x / 2u] - 512) + noise(x + sx, r + sy));
                }
            }
            std::uint8_t* cb_out = out + offsets[1] + static_cast<std::uint64_t>(j) * pitches[1];
            std::uint8_t* cr_out = out + offsets[2] + static_cast<std::uint64_t>(j) * pitches[2];
            for (std::uint32_t x = 0; x < cw; ++x) {
                const std::int64_t cb = cb_row[x] - 512, cr = cr_row[x] - 512;
                cb_out[x] = byte_of(kMiddle + t.kbb * cb + t.kbr * cr + noise(x + sx + 21u, j + sy + 43u));
                cr_out[x] = byte_of(kMiddle + t.krb * cb + t.krr * cr + noise(x + sx + 42u, j + sy + 21u));
            }
        }
    });
}

void copy_hdr10_to_movie_planes(const std::uint8_t* y, std::ptrdiff_t y_pitch, const std::uint8_t* u, const std::uint8_t* v,
                                std::ptrdiff_t uv_pitch, std::uint32_t width, std::uint32_t height, std::uint8_t* out,
                                const std::array<std::uint64_t, 3>& offsets,
                                const std::array<std::uint32_t, 3>& pitches) noexcept {
    const std::uint32_t cw = (width + 1u) / 2u, ch = (height + 1u) / 2u;
    const auto rows = [](const std::uint8_t* in, std::ptrdiff_t in_pitch, std::uint8_t* to, std::uint32_t to_pitch,
                         std::uint32_t columns, std::uint32_t first, std::uint32_t last) {
        for (std::uint32_t row = first; row < last; ++row) {
            const auto* from = reinterpret_cast<const std::uint16_t*>(in + static_cast<std::ptrdiff_t>(row) * in_pitch);
            auto* target = reinterpret_cast<std::uint16_t*>(to + static_cast<std::uint64_t>(row) * to_pitch);
            // c * 65535 / 1023, rounded: 64 c and the code's own top bits.
            for (std::uint32_t x = 0; x < columns; ++x) target[x] = static_cast<std::uint16_t>(from[x] << 6u | from[x] >> 4u);
        }
    };
    row_bands().run(ch, [&](std::uint32_t first, std::uint32_t last) {
        rows(y, y_pitch, out + offsets[0], pitches[0], width, first * 2u, std::min(last * 2u, height));
        rows(u, uv_pitch, out + offsets[1], pitches[1], cw, first, last);
        rows(v, uv_pitch, out + offsets[2], pitches[2], cw, first, last);
    });
}

#if defined(_WIN32)
namespace {

using galaxy::win::media_foundation_present;

// The GPU's video decoder for every movie: Media Foundation uses it only through a D3D device manager. Made once, ahead
// of the first movie (MoviePlayback::configure), so a movie's first frames are not held up by it; null where the
// GPU has no D3D11 video device (the movies decode in software).
Microsoft::WRL::ComPtr<IMFDXGIDeviceManager> video_device_manager() {
    static std::once_flag once;
    static Microsoft::WRL::ComPtr<ID3D11Device> device;
    static Microsoft::WRL::ComPtr<IMFDXGIDeviceManager> manager;
    std::call_once(once, [] {
        if (!media_foundation_present()) {
            return;
        }
        // MFCreateDXGIDeviceManager is Windows 8's: Windows 7's Media Foundation decodes without the GPU's decoder.
        using CreateManager = HRESULT(STDAPICALLTYPE*)(UINT*, IMFDXGIDeviceManager**);
        const auto create_manager =
            galaxy::win::system_function<CreateManager>(L"mfplat.dll", "MFCreateDXGIDeviceManager");
        if (create_manager == nullptr) {
            return;
        }
        UINT reset_token = 0;
        Microsoft::WRL::ComPtr<IMFDXGIDeviceManager> made;
        if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                                     D3D11_CREATE_DEVICE_VIDEO_SUPPORT | D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                                     D3D11_SDK_VERSION, &device, nullptr, nullptr)) ||
            FAILED(create_manager(&reset_token, &made)) ||
            FAILED(made->ResetDevice(device.Get(), reset_token))) {
            device.Reset();
            return;
        }
        Microsoft::WRL::ComPtr<ID3D10Multithread> multithread;
        if (SUCCEEDED(device.As(&multithread))) multithread->SetMultithreadProtected(TRUE);
        manager = made;
    });
    return manager;
}

}  // namespace
#endif

// Decodes one replacement file on its own thread, up to kAhead frames ahead of the game.
class MoviePlayback::Decoder {
public:
    // `rate`: the THP's frame rate, or 0 while it is not known (the game opens the movie before it reads the
    // header; set_rate gives it with the first frame).
    Decoder(std::filesystem::path file, double rate, std::function<TextureBackend::UploadChunk(std::uint64_t)> stager)
        : file_(std::move(file)), rate_(rate > 0.0 ? rate : 0.0), stager_(std::move(stager)) {
        thread_ = std::thread([this] { run(); });
    }
    ~Decoder() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            stop_ = true;
        }
        wake_.notify_all();
        if (thread_.joinable()) thread_.join();
    }

    // Render thread: the newest decoded frame at or before `frame`; false when there is none (yet).
    bool take(std::int32_t frame, std::int32_t shown, MovieFrame& out) {
        std::lock_guard<std::mutex> lock(mutex_);
        wanted_ = frame;
        if (!(rate_ > 0.0)) return false;
        number_ready();
        // The game went back (a loop or a restart) or far ahead of what is decoded: start again there.
        const bool behind = shown >= 0 && frame + 2 < shown;
        const bool ahead = !ready_.empty() && ready_.back().frame + static_cast<std::int32_t>(kAhead) * 4 < frame;
        if ((behind || ahead) && seek_to_ < 0) {
            seek_to_ = frame;
            ready_.clear();
            ++seeks_;
            wake_.notify_all();
            return false;
        }
        auto best = ready_.end();
        for (auto it = ready_.begin(); it != ready_.end() && it->frame <= frame; ++it) best = it;
        if (best == ready_.end()) {
            wake_.notify_all();
            return false;
        }
        out = std::move(*best);
        ready_.erase(ready_.begin(), best + 1);
        wake_.notify_all();
        return true;
    }

    // How many of the game's frames one of the file's lasts.
    [[nodiscard]] std::int32_t frame_step() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return file_rate_ > 0.0 && rate_ > file_rate_ ? std::max<std::int32_t>(1, static_cast<std::int32_t>(std::llround(rate_ / file_rate_))) : 1;
    }

    void set_rate(double rate) {
        if (!(rate > 0.0)) return;
        std::lock_guard<std::mutex> lock(mutex_);
        if (rate_ > 0.0) return;
        rate_ = rate;
        number_ready();
    }

    [[nodiscard]] bool failed() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return failed_;
    }
    void add_stats(Stats& stats) const {
        std::lock_guard<std::mutex> lock(mutex_);
        stats.decoded += decoded_;
        stats.seeks += seeks_;
        stats.convert_ms += convert_ms_;
    }

private:
    // The rate frames are numbered by (mutex_ held, rate known). A file at the THP's nominal rate (60 for 59.94) is the
    // THP frame for frame and is numbered by its own rate, which keeps it in step to the end (the THP's rate would
    // drift a frame every 17 s); other rates are placed by time.
    double index_rate() const {
        return file_rate_ > 0.0 && std::abs(file_rate_ - rate_) < 0.5 ? file_rate_ : rate_;
    }
    // A frame's number from its presentation time, counted from the file's first frame: an H.264 file with B-frames
    // starts a few frames after 0, which would otherwise show every frame that many early.
    std::int32_t frame_at(std::int64_t time) const {
        return static_cast<std::int32_t>(
            std::llround(static_cast<double>(time - start_time_) * 1.0e-7 * index_rate()));
    }
    // Frames decoded before the rate was known get their numbers (mutex_ held).
    void number_ready() {
        if (!(rate_ > 0.0)) return;
        for (MovieFrame& ready : ready_) {
            if (ready.frame < 0) ready.frame = frame_at(ready.time);
        }
    }

    std::shared_ptr<TextureBackend::UploadChunk> buffer(std::uint64_t size) {
        // A pooled buffer only this pool still holds (the cache drops its hold when the GPU has copied it).
        for (const auto& chunk : pool_) {
            if (chunk.use_count() == 1 && chunk->size >= size) return chunk;
        }
        if (pool_.size() >= kPoolLimit) {
            // Full: an idle buffer too small for this size gives its place, else every one is in use (wait).
            const auto idle = std::find_if(pool_.begin(), pool_.end(), [](const auto& c) { return c.use_count() == 1; });
            if (idle == pool_.end()) return nullptr;
            pool_.erase(idle);
        }
        auto chunk = std::make_shared<TextureBackend::UploadChunk>(stager_(size));
        if (chunk->cpu_base == nullptr) return nullptr;
        pool_.push_back(chunk);
        return chunk;
    }

#if defined(_WIN32)
    void run() {
#if defined(_WIN32)
        (void)::galaxy::host::set_thread_stack_guarantee();  // ST4: room left for a stack overflow's report
#endif
        using Microsoft::WRL::ComPtr;
        // A crash while this movie plays names it (NEB-V01).
        const galaxy::crash::ScopedActivity activity(galaxy::crash::Activity::Movie, file_);
        const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        const bool mf = media_foundation_present() && SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE));
        decode(mf);
        if (mf) MFShutdown();
        if (SUCCEEDED(com)) CoUninitialize();
    }

    void decode(bool mf) {
        using Microsoft::WRL::ComPtr;
        const auto fail = [&](const char* what, HRESULT hr) {
            std::cerr << "[movie] " << galaxy::path_text(file_.filename()) << ": " << what << " (0x" << std::hex
                      << static_cast<std::uint32_t>(hr) << std::dec << ")\n";
            std::lock_guard<std::mutex> lock(mutex_);
            failed_ = true;
        };
        if (!mf) {
            fail("Media Foundation is unavailable", E_FAIL);
            return;
        }
        ComPtr<IMFAttributes> attributes;
        ComPtr<IMFSourceReader> reader;
        HRESULT hr = MFCreateAttributes(&attributes, 3);
        if (SUCCEEDED(hr)) hr = attributes->SetUINT32(MF_SOURCE_READER_ENABLE_ADVANCED_VIDEO_PROCESSING, TRUE);
        if (SUCCEEDED(hr)) hr = attributes->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, TRUE);
        // Decoded on the GPU and only copied back where it can (video_device_manager), else in software.
        if (const ComPtr<IMFDXGIDeviceManager> device_manager = video_device_manager(); SUCCEEDED(hr) && device_manager) {
            attributes->SetUnknown(MF_SOURCE_READER_D3D_MANAGER, device_manager.Get());
        }
        if (SUCCEEDED(hr)) hr = MFCreateSourceReaderFromURL(file_.c_str(), attributes.Get(), &reader);
        if (FAILED(hr)) {
            fail("cannot open", hr);
            return;
        }
        constexpr DWORD kVideo = static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM);
        reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS), FALSE);
        reader->SetStreamSelection(kVideo, TRUE);
        // NV12, the decoders' own output: re-encoded as the game's YCbCr with no RGB step. RGB32 (Media Foundation's
        // colour conversion) where a decoder gives no NV12.
        bool nv12 = false;
        for (const GUID& subtype : {MFVideoFormat_NV12, MFVideoFormat_RGB32}) {
            ComPtr<IMFMediaType> type;
            hr = MFCreateMediaType(&type);
            if (SUCCEEDED(hr)) hr = type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
            if (SUCCEEDED(hr)) hr = type->SetGUID(MF_MT_SUBTYPE, subtype);
            if (SUCCEEDED(hr)) hr = reader->SetCurrentMediaType(kVideo, nullptr, type.Get());
            if (SUCCEEDED(hr)) {
                nv12 = subtype == MFVideoFormat_NV12;
                break;
            }
        }
        if (FAILED(hr)) {
            fail("no decoder for its video", hr);
            return;
        }
        UINT32 coded_width = 0;
        UINT32 coded_height = 0;
        UINT32 width = 0;   // the picture shown (the display aperture)
        UINT32 height = 0;
        UINT32 left = 0;
        UINT32 top = 0;
        LONG stride = 0;
        MovieYuvTransform transform{};
        std::uint8_t chroma_siting = 0;
        double file_rate = 0.0;
        const auto read_format = [&]() {
            ComPtr<IMFMediaType> current;
            if (FAILED(reader->GetCurrentMediaType(kVideo, &current))) return false;
            if (FAILED(MFGetAttributeSize(current.Get(), MF_MT_FRAME_SIZE, &coded_width, &coded_height)) ||
                coded_width == 0u || coded_height == 0u) {
                return false;
            }
            width = coded_width;
            height = coded_height;
            left = top = 0;
            MFVideoArea area{};
            if (SUCCEEDED(current->GetBlob(MF_MT_MINIMUM_DISPLAY_APERTURE, reinterpret_cast<UINT8*>(&area), sizeof(area),
                                           nullptr)) &&
                area.Area.cx > 0 && area.Area.cy > 0) {
                left = static_cast<UINT32>(std::max<SHORT>(0, area.OffsetX.value));
                top = static_cast<UINT32>(std::max<SHORT>(0, area.OffsetY.value));
                width = std::min<UINT32>(static_cast<UINT32>(area.Area.cx), coded_width - std::min(left, coded_width));
                height = std::min<UINT32>(static_cast<UINT32>(area.Area.cy), coded_height - std::min(top, coded_height));
            }
            UINT32 default_stride = 0;
            stride = SUCCEEDED(current->GetUINT32(MF_MT_DEFAULT_STRIDE, &default_stride))
                         ? static_cast<LONG>(static_cast<INT32>(default_stride))
                         : static_cast<LONG>(nv12 ? coded_width : coded_width * 4u);
            // The source's colours: its matrix and range, else HD BT.709 / SD BT.601, limited range.
            UINT32 matrix = MFVideoTransferMatrix_Unknown;
            UINT32 range = MFNominalRange_Unknown;
            current->GetUINT32(MF_MT_YUV_MATRIX, &matrix);
            current->GetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, &range);
            const bool bt709 = matrix == MFVideoTransferMatrix_BT709 ||
                               (matrix != MFVideoTransferMatrix_BT601 && coded_height >= 720u);
            transform = movie_yuv_transform(bt709, range == MFNominalRange_0_255);
            // The planes keep a 4:2:0 source's chroma samples where they are: left of the pair of luma columns unless
            // the source says otherwise. A picture decoded to RGB is averaged here, so its chroma sits in the middle.
            UINT32 siting = 0;
            current->GetUINT32(MF_MT_VIDEO_CHROMA_SITING, &siting);
            chroma_siting = !nv12 ? std::uint8_t{0}
                            : siting == 0u
                                ? kMovieChromaLeft
                                : static_cast<std::uint8_t>(
                                      ((siting & MFVideoChromaSubsampling_Horizontally_Cosited) != 0u ? kMovieChromaLeft : 0u) |
                                      ((siting & MFVideoChromaSubsampling_Vertically_Cosited) != 0u ? kMovieChromaTop : 0u));
            UINT32 numerator = 0;
            UINT32 denominator = 0;
            file_rate = SUCCEEDED(MFGetAttributeRatio(current.Get(), MF_MT_FRAME_RATE, &numerator, &denominator)) &&
                                numerator != 0u && denominator != 0u
                            ? static_cast<double>(numerator) / static_cast<double>(denominator)
                            : 0.0;
            return width >= 2u && height >= 2u;
        };
        if (!read_format()) {
            fail("no picture size", E_FAIL);
            return;
        }
        {
            std::lock_guard<std::mutex> lock(mutex_);
            file_rate_ = file_rate;
        }
        g_replacement_movie_size.store(((width & 0xFFFFu) << 16) | (height & 0xFFFFu), std::memory_order_release);
        std::cerr << "[movie] " << galaxy::path_text(file_.filename()) << " " << width << "x" << height
                  << (nv12 ? " nv12" : " rgb32") << " at " << file_rate << " fps\n";
        std::array<std::uint64_t, 3> offsets{};
        std::array<std::uint32_t, 3> pitches{};
        bool first = true;
        for (;;) {
            std::int32_t seek = -1;
            std::int32_t wanted = 0;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                wake_.wait(lock, [&] { return stop_ || seek_to_ >= 0 || (!eof_ && ready_.size() < kAhead); });
                if (stop_) return;
                seek = std::exchange(seek_to_, -1);
                wanted = wanted_;
                if (seek >= 0) eof_ = false;
            }
            if (seek >= 0) {
                PROPVARIANT position;
                PropVariantInit(&position);
                position.vt = VT_I8;
                double rate = 0.0;
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    rate = index_rate();
                }
                position.hVal.QuadPart =
                    static_cast<LONGLONG>(static_cast<double>(seek) / rate * 1.0e7) + start_time_;
                reader->SetCurrentPosition(GUID_NULL, position);
                PropVariantClear(&position);
                first = true;
            }
            DWORD stream = 0;
            DWORD flags = 0;
            LONGLONG timestamp = 0;
            ComPtr<IMFSample> sample;
            hr = reader->ReadSample(kVideo, 0, &stream, &flags, &timestamp, &sample);
            if (FAILED(hr)) {
                fail("decoding stopped", hr);
                return;
            }
            if ((flags & MF_SOURCE_READERF_ENDOFSTREAM) != 0u) {
                std::lock_guard<std::mutex> lock(mutex_);
                eof_ = true;
                continue;
            }
            if ((flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) != 0u && !read_format()) {
                fail("no picture size after a format change", E_FAIL);
                return;
            }
            if (!sample) continue;
            // Numbered now if the game has given the THP's rate; else when it does (the first frames, decoded
            // while the game reads the movie's header).
            std::int32_t frame = -1;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                if (start_time_ < 0) start_time_ = timestamp;
                if (rate_ > 0.0) frame = frame_at(timestamp);
            }
            // Catching up after a seek or a slow start: frames the game has passed are not converted.
            if (!first && frame >= 0 && frame + 1 < wanted) continue;
            first = false;
            const std::uint64_t size = movie_plane_layout(width, height, offsets, pitches);
            std::shared_ptr<TextureBackend::UploadChunk> chunk;
            try {
                while (!(chunk = buffer(size))) {
                    std::unique_lock<std::mutex> lock(mutex_);
                    if (stop_) return;
                    wake_.wait_for(lock, std::chrono::milliseconds(4));
                }
            } catch (const std::exception& error) {
                std::cerr << "[movie] upload buffer: " << error.what() << "\n";
                std::lock_guard<std::mutex> lock(mutex_);
                failed_ = true;
                return;
            }
            ComPtr<IMFMediaBuffer> media;
            if (FAILED(sample->ConvertToContiguousBuffer(&media))) continue;
            const auto start = std::chrono::steady_clock::now();
            ComPtr<IMF2DBuffer> planar;
            BYTE* scan0 = nullptr;
            LONG pitch = 0;
            bool locked2d = false;
            BYTE* data = nullptr;
            DWORD length = 0;
            if (SUCCEEDED(media.As(&planar)) && SUCCEEDED(planar->Lock2D(&scan0, &pitch))) {
                locked2d = true;
            } else if (SUCCEEDED(media->Lock(&data, nullptr, &length))) {
                pitch = stride;
                scan0 = stride < 0 ? data + static_cast<std::ptrdiff_t>(coded_height - 1u) * -stride : data;
                const std::uint64_t needed = static_cast<std::uint64_t>(std::abs(stride)) * coded_height *
                                             (nv12 ? 3u : 2u) / 2u;
                if (needed > length) {
                    media->Unlock();
                    continue;
                }
            } else {
                continue;
            }
            if (nv12) {
                // The interleaved chroma follows the coded rows.
                const BYTE* luma = scan0 + static_cast<std::ptrdiff_t>(top) * pitch + left;
                const BYTE* chroma = scan0 + static_cast<std::ptrdiff_t>(coded_height) * pitch +
                                     static_cast<std::ptrdiff_t>(top / 2u) * pitch + (left & ~1u);
                convert_nv12_to_movie_planes(luma, pitch, chroma, pitch, width, height, transform, chunk->cpu_base,
                                             offsets, pitches);
            } else {
                convert_bgra_to_movie_planes(scan0 + static_cast<std::ptrdiff_t>(top) * pitch + left * 4u, width,
                                             height, pitch, chunk->cpu_base, offsets, pitches);
            }
            if (locked2d) planar->Unlock2D(); else media->Unlock();
            const double ms =
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
            MovieFrame decoded{};
            decoded.frame = frame;
            decoded.time = timestamp;
            decoded.width = width;
            decoded.height = height;
            decoded.staging = std::move(chunk);
            decoded.offsets = offsets;
            decoded.pitches = pitches;
            decoded.chroma_siting = chroma_siting;
            std::lock_guard<std::mutex> lock(mutex_);
            if (seek_to_ >= 0) continue;  // a seek came in meanwhile: this frame is from before it
            if (decoded.frame < 0 && rate_ > 0.0) decoded.frame = frame_at(decoded.time);
            if (decoded_ == 0u) {
                std::cerr << "[movie] first frame after "
                          << std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() -
                                                                                   opened_)
                                 .count()
                          << " ms\n";
            }
            ready_.push_back(std::move(decoded));
            ++decoded_;
            convert_ms_ += ms;
        }
    }
#else
    void run() {
        std::lock_guard<std::mutex> lock(mutex_);
        failed_ = true;
    }
#endif

    std::filesystem::path file_;
    double rate_;  // the THP's frame rate; 0 until the game's first frame gives it (mutex_)
    double file_rate_ = 0.0;  // the file's own frame rate, 0 when it has none (mutex_)
    std::int64_t start_time_ = -1;  // the first frame's presentation time, 100 ns units (mutex_)
    std::chrono::steady_clock::time_point opened_ = std::chrono::steady_clock::now();
    std::function<TextureBackend::UploadChunk(std::uint64_t)> stager_;
    std::vector<std::shared_ptr<TextureBackend::UploadChunk>> pool_;  // decoder thread only
    mutable std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<MovieFrame> ready_;
    std::int32_t wanted_ = 0;
    std::int32_t seek_to_ = -1;
    bool stop_ = false;
    bool eof_ = false;
    bool failed_ = false;
    std::uint64_t decoded_ = 0;
    std::uint64_t seeks_ = 0;
    double convert_ms_ = 0.0;
    std::thread thread_;
};

CookedMovieIndex index_cooked_movie(const std::uint8_t* data, std::uint64_t size) {
    // The header (MovieStream.hpp MovieFileHeader), then the frame table it names (nebula_movie.h), host order.
    CookedMovieIndex index;
    if (data == nullptr || size < NEBULA_MOVIE_HEADER || std::memcmp(data, "NMOV", 4) != 0) {
        return index;
    }
    const auto word = [data](std::uint64_t at) {
        std::uint32_t value = 0;
        std::memcpy(&value, data + at, sizeof(value));
        return value;
    };
    const std::uint32_t frames = word(4);
    const std::uint32_t table_at = word(0x10);
    const std::uint32_t width = word(20);
    const std::uint32_t height = word(24);
    const std::uint32_t tracks = word(28);
    const std::uint32_t codec = word(0x24);
    const std::uint32_t colour = word(0x28);
    if (frames == 0u || width == 0u || height == 0u || width > 4096u || height > 4096u) {
        return index;
    }
    // A codec this build has no decoder for: no frames (the caller names it).
    if (codec > 1u || (codec == 1u && (!movie_av1_supported() || colour > 2u))) {
        return index;
    }
    // Every entry inside the file and naming a frame inside it (the table's own bounds are checked first, so a count the
    // file cannot hold is refused at once).
    for (std::uint32_t f = 0; f < frames; ++f) {
        NebulaMovieFrame entry;
        if (nebula_movie_frame(data, size, table_at, frames, tracks, f, &entry) == 0) {
            return index;
        }
    }
    index.width = width;
    index.height = height;
    index.codec = static_cast<CookedMovieCodec>(codec);
    index.bt709_limited = codec == 1u && colour == 1u;
    index.hdr10 = codec == 1u && colour == 2u;
    std::memcpy(&index.frame_rate, data + 8, sizeof(index.frame_rate));
    index.data = data;
    index.table_at = table_at;
    index.frames = frames;
    return index;
}

bool movie_av1_starts_at(const std::uint8_t* unit, std::size_t size) noexcept {
    // The unit's OBUs (AV1 5.3): a header byte (type in bits 3 to 6, an extension byte with bit 2, its size after it with
    // bit 1), and the first frame header's first bits (5.9.2): show_existing_frame, frame_type (0: key), show_frame.
    bool sequence = false;
    for (std::size_t at = 0; at < size;) {
        const std::uint8_t header = unit[at++];
        const unsigned type = (header >> 3u) & 15u;
        if ((header & 4u) != 0u) ++at;
        std::uint64_t length = 0;
        if ((header & 2u) != 0u) {
            bool more = true;
            for (unsigned shift = 0; more && shift < 56u; shift += 7u) {
                if (at >= size) return false;
                more = (unit[at] & 0x80u) != 0u;
                length |= std::uint64_t{unit[at++] & 0x7Fu} << shift;
            }
            if (more) return false;
        } else {
            length = at < size ? size - at : 0u;
        }
        if (length > size - std::min(at, size)) return false;
        if (type == 1u) sequence = true;
        if (type == 3u || type == 6u) return sequence && length != 0u && (unit[at] & 0xF0u) == 0x10u;
        at += static_cast<std::size_t>(length);
    }
    return false;
}

bool movie_av1_supported() noexcept {
#if defined(NEBULA_AV1)
    return true;
#else
    return false;
#endif
}

namespace {

// Cooked frames decoded past the one the render thread took last: the next one and one more. A frame takes about half a
// millisecond, so this covers a slow decode or a frame the game passes over.
constexpr std::size_t kCookedAhead = 2;
// A frame up to this many past the decoder's place comes in turn; farther, or behind, the decoder starts again there.
constexpr std::int32_t kCookedReach = 4;

#if defined(NEBULA_AV1)
// A cooked movie's AV1 frames (NMOV codec 1) through dav1d, in order: each frame's video is one temporal unit with one
// shown frame, so a unit in is a picture out (max_frame_delay 1). Frame 0 is a key frame: going back, or round a loop,
// starts again there.
class Av1Frames {
public:
    Av1Frames() {
        Dav1dSettings settings;
        dav1d_default_settings(&settings);
        settings.n_threads = 2;        // the movie's own thread and one more: the game's threads keep the rest
        settings.max_frame_delay = 1;  // a picture for each unit sent, no frames held back
        settings.apply_grain = 1;
        if (dav1d_open(&context_, &settings) != 0) {
            context_ = nullptr;
        }
    }
    ~Av1Frames() {
        if (context_ != nullptr) {
            dav1d_close(&context_);
        }
    }
    Av1Frames(const Av1Frames&) = delete;
    Av1Frames& operator=(const Av1Frames&) = delete;

    [[nodiscard]] bool open() const noexcept { return context_ != nullptr; }
    // The frame the next unit is.
    [[nodiscard]] std::int32_t next() const noexcept { return next_; }
    // From frame `at`, a key frame's (movie_av1_starts_at) or the first.
    void restart(std::int32_t at = 0) noexcept {
        dav1d_flush(context_);
        next_ = at;
    }

    // Frame next()'s unit in; its picture out into `picture` (the caller unrefs it) on 0. A negative dav1d error, or 1
    // when the unit showed nothing.
    int decode(const std::uint8_t* data, std::size_t size, Dav1dPicture& picture) {
        ++next_;
        if (size == 0u) {
            return 1;
        }
        Dav1dData in{};
        // The file stays mapped for the session: dav1d reads it in place.
        if (dav1d_data_wrap(&in, data, size, [](const std::uint8_t*, void*) {}, nullptr) != 0) {
            return -1;
        }
        bool got = false;
        int result = 0;
        // dav1d takes the unit whole or asks for a picture out first (EAGAIN); never both waiting. A bound all the same.
        for (int round = 0; round < 64 && result == 0; ++round) {
            const int sent = in.sz != 0u ? dav1d_send_data(context_, &in) : 0;
            if (sent != 0 && sent != DAV1D_ERR(EAGAIN)) {
                result = sent;
                break;
            }
            Dav1dPicture out{};
            const int taken = dav1d_get_picture(context_, &out);
            if (taken == 0) {
                if (got) {
                    dav1d_picture_unref(&picture);
                }
                picture = out;
                got = true;
            } else if (taken != DAV1D_ERR(EAGAIN)) {
                result = taken;
                break;
            }
            if (in.sz == 0u && (got || taken == DAV1D_ERR(EAGAIN))) {
                break;
            }
        }
        dav1d_data_unref(&in);
        if (result != 0) {
            if (got) {
                dav1d_picture_unref(&picture);
            }
            return result;
        }
        return got ? 0 : 1;
    }

private:
    Dav1dContext* context_ = nullptr;
    std::int32_t next_ = 0;
};
#endif

}  // namespace

// The game's cooked movie on its own thread, in order from where the render thread takes it, wrapping at the end (a
// looping movie goes on; one that ends costs a frame or two). A JPEG frame stands alone, so a jump is only a new place
// to start; an AV1 frame needs the ones before it from a key frame on (Av1Frames), so a jump starts at the last of those.
class MoviePlayback::CookedDecoder {
public:
    // `data`: the disc's movie (the game's store, kept by the game); `owned`: a replacement's bytes, kept by the decoder
    // (in place of `data`), so a closed one ending on the movie thread never reads freed memory. `replacement`: a crash
    // while it decodes names its file (NEB-V01); the disc's own never does (ST10: it told the player to remove a
    // replacement movie they did not have).
    CookedDecoder(std::string name, CookedMovieIndex index, const std::uint8_t* data, std::vector<std::uint8_t> owned,
                  bool replacement, std::function<TextureBackend::UploadChunk(std::uint64_t)> stager)
        : name_(std::move(name)), index_(std::move(index)), owned_(std::move(owned)),
          data_(owned_.empty() ? data : owned_.data()), replacement_(replacement), stager_(std::move(stager)) {
        thread_ = std::thread([this] { run(); });
    }
    ~CookedDecoder() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            stop_ = true;
        }
        wake_.notify_all();
        if (thread_.joinable()) thread_.join();
    }

    // `frame` (0 or more) within the movie's frames.
    [[nodiscard]] std::int32_t wrap(std::int32_t frame) const noexcept {
        return frame % static_cast<std::int32_t>(index_.frames);
    }

    // Render thread, never waiting (the movie's place is its sound's, which goes on): frame `frame` (wrapped) when it is
    // decoded, else the newest decoded frame before it; false when neither is (the last frame taken shows on). A frame
    // the decoder has not reached, or one far from its place, starts it there; what it decoded before that jump still shows
    // when nothing newer does, so a decoder slower than the movie shows late pictures and not none.
    bool take(std::int32_t frame, MovieFrame& out) {
        std::lock_guard<std::mutex> lock(mutex_);
        // Frames before this one are passed over; the newest of them that decoded shows if this one has not.
        Entry earlier;
        Entry overtaken = std::exchange(overtaken_, Entry{});
        if (!before(overtaken.frame, frame)) {
            overtaken = Entry{};
        }
        while (!ready_.empty() && ready_.front().frame != frame && distance(ready_.front().frame, frame) <= kCookedReach) {
            if (ready_.front().picture.staging) {
                earlier = std::move(ready_.front());
            }
            ready_.pop_front();
            wake_.notify_all();
        }
        Entry entry;
        if (!ready_.empty() && ready_.front().frame == frame) {
            entry = std::move(ready_.front());
            ready_.pop_front();
            wake_.notify_all();
        } else {
            // Queued frames after this one, or this one far from the decoder's place: start again at it.
            if (!stop_ && !broken_ && (!ready_.empty() || distance(place(), frame) > kCookedReach)) {
                for (Entry& passed : ready_) {
                    if (passed.picture.staging && before(passed.frame, frame)) {
                        overtaken = std::move(passed);
                    }
                }
                ready_.clear();
                next_ = frame;
                ++generation_;
                ++seeks_;
                wake_.notify_all();
            }
            ++late_;
            entry = std::move(earlier.picture.staging ? earlier : overtaken);
        }
        if (!entry.picture.staging) {
            return false;  // nothing decoded yet, or its data did not decode
        }
        out = std::move(entry.picture);
        ++shown_;
        return true;
    }

    void add_stats(Stats& stats) const {
        std::lock_guard<std::mutex> lock(mutex_);
        stats.cooked_decoded += decoded_;
        stats.cooked_shown += shown_;
        stats.cooked_late += late_;
        stats.cooked_seeks += seeks_;
        stats.cooked_failed += failed_;
        stats.cooked_decode_ms += decode_ms_;
    }

private:
    struct Entry {
        std::int32_t frame = -1;
        MovieFrame picture;  // no staging: the frame's data did not decode
    };

    // Frames from `from` forward to `to`, wrapping.
    [[nodiscard]] std::int32_t distance(std::int32_t from, std::int32_t to) const noexcept {
        const auto count = static_cast<std::int32_t>(index_.frames);
        return (to - from + count) % count;
    }
    // Whether `from` comes before `to`, or is it: the shorter way round the movie is forward.
    [[nodiscard]] bool before(std::int32_t from, std::int32_t to) const noexcept {
        return from >= 0 && distance(from, to) <= static_cast<std::int32_t>(index_.frames) / 2;
    }
    // The first frame the decoder will hand over next (mutex_ held, ready_ empty).
    [[nodiscard]] std::int32_t place() const noexcept {
        return decoding_ >= 0 && decoding_generation_ == generation_ ? decoding_ : next_;
    }

    std::shared_ptr<TextureBackend::UploadChunk> buffer(std::uint64_t size) {
        // A pooled buffer only this pool still holds (the texture store drops its hold when the GPU has copied it).
        for (const auto& chunk : pool_) {
            if (chunk.use_count() == 1 && chunk->size >= size) return chunk;
        }
        if (pool_.size() >= kPoolLimit) {
            const auto idle = std::find_if(pool_.begin(), pool_.end(), [](const auto& c) { return c.use_count() == 1; });
            if (idle == pool_.end()) return nullptr;
            pool_.erase(idle);
        }
        auto chunk = std::make_shared<TextureBackend::UploadChunk>(stager_(size));
        if (chunk->cpu_base == nullptr) return nullptr;
        pool_.push_back(chunk);
        return chunk;
    }

    void run() {
#if defined(_WIN32)
        (void)::galaxy::host::set_thread_stack_guarantee();  // ST4: room left for a stack overflow's report
#endif
        // A crash while a replacement decodes names it; the disc's own movie is the game's (ST10).
        std::optional<galaxy::crash::ScopedActivity> activity;
        if (replacement_) activity.emplace(galaxy::crash::Activity::Movie, std::filesystem::path(name_));
        const auto count = static_cast<std::int32_t>(index_.frames);
        const std::uint32_t width = index_.width;
        const std::uint32_t height = index_.height;
        std::array<std::uint64_t, 3> offsets{};
        std::array<std::uint32_t, 3> pitches{};
        const std::uint64_t bytes = movie_plane_layout(width, height, offsets, pitches, index_.hdr10 ? 2u : 1u);
        const std::uint32_t chroma_rows = (height + 1u) / 2u;
        // A JPEG frame decodes here and is copied over whole: its last pass (smooth_blocks) reads the planes back, and upload
        // memory is write-combined on most devices, where 640x368 took 18 ms to read and the movie fell behind for good.
        std::vector<std::uint8_t> planes;
#if defined(NEBULA_AV1)
        std::unique_ptr<Av1Frames> av1;
        if (index_.codec == CookedMovieCodec::Av1) {
            av1 = std::make_unique<Av1Frames>();
            if (!av1->open()) {
                std::cerr << "[movie] " << name_ << ": the AV1 decoder could not start\n";
                std::lock_guard<std::mutex> lock(mutex_);
                broken_ = true;
                return;
            }
        }
#endif
        for (;;) {
            std::int32_t frame = 0;
            std::uint64_t generation = 0;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                wake_.wait(lock, [&] { return stop_ || ready_.size() < kCookedAhead; });
                if (stop_) return;
                frame = next_;
                next_ = (next_ + 1) % count;
                generation = generation_;
                decoding_ = frame;
                decoding_generation_ = generation;
            }
            std::shared_ptr<TextureBackend::UploadChunk> chunk;
            try {
                while (!(chunk = buffer(bytes))) {
                    std::unique_lock<std::mutex> lock(mutex_);
                    if (stop_) return;
                    wake_.wait_for(lock, std::chrono::milliseconds(4));
                }
            } catch (const std::exception& error) {
                std::cerr << "[movie] " << name_ << ": upload buffer: " << error.what() << "\n";
                std::lock_guard<std::mutex> lock(mutex_);
                broken_ = true;
                return;
            }
            const auto start = std::chrono::steady_clock::now();
            std::uint8_t* const base = chunk->cpu_base;
            std::int32_t result = 0;
            std::uint8_t chroma_siting = 0;  // a THP frame's: in the middle
#if defined(NEBULA_AV1)
            if (av1 != nullptr) {
                result = decode_av1(*av1, frame, generation, base, offsets, pitches, chroma_siting);
                if (result == kStopped) return;
            } else
#endif
            {
                const NebulaMovieFrame entry = index_.frame(static_cast<std::uint32_t>(frame));
                planes.resize(static_cast<std::size_t>(bytes));
                std::uint8_t* const own = planes.data();
                result = galaxy::movie::decode_video(
                    {data_ + entry.at, entry.video},
                    static_cast<std::uint16_t>(width), static_cast<std::uint16_t>(height),
                    {own + offsets[0], static_cast<std::size_t>(pitches[0]) * height},
                    {own + offsets[1], static_cast<std::size_t>(pitches[1]) * chroma_rows},
                    {own + offsets[2], static_cast<std::size_t>(pitches[2]) * chroma_rows},
                    galaxy::movie::VideoKernel::Automatic, pitches);
                if (result == 0) std::memcpy(base, own, planes.size());
            }
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
            Entry entry{};
            entry.frame = frame;
            if (result == 0) {
                entry.picture.frame = frame;
                entry.picture.width = width;
                entry.picture.height = height;
                entry.picture.staging = std::move(chunk);
                entry.picture.offsets = offsets;
                entry.picture.pitches = pitches;
                entry.picture.hdr10 = index_.hdr10;
                entry.picture.chroma_siting = chroma_siting;
            }
            {
                std::lock_guard<std::mutex> lock(mutex_);
                decoding_ = -1;
                if (result == 0) {
                    ++decoded_;
                    decode_ms_ += ms;
                } else if (result != kPassed) {
                    if (failed_ == 0u) {
                        std::cerr << "[movie] " << name_ << " frame " << frame << ": the decoder refused it (" << result << ")\n";
                    }
                    ++failed_;
                }
                if (generation != generation_) {
                    // A jump came meanwhile: this frame is from before it, and shows only until a newer one is there (take).
                    if (result == 0 && before(frame, next_)) overtaken_ = std::move(entry);
                    continue;
                }
                ready_.push_back(std::move(entry));
            }
        }
    }

    static constexpr std::int32_t kStopped = -1000;  // decode_av1: stop_ came while it caught up
    static constexpr std::int32_t kPassed = -1001;   // decode_av1: a jump came while it caught up, and the frame is not needed

#if defined(NEBULA_AV1)
    // The last frame from `frame` back to `least` that a decoder can start at; `least` when there is none.
    [[nodiscard]] std::int32_t av1_start(std::int32_t frame, std::int32_t least) const noexcept {
        for (; frame > least; --frame) {
            const NebulaMovieFrame entry = index_.frame(static_cast<std::uint32_t>(frame));
            if (movie_av1_starts_at(data_ + entry.at, entry.video)) break;
        }
        return frame;
    }

    // Frame `frame` of an AV1 movie into the planes: from the last key frame before it when that is ahead of the decoder's
    // place or the frame is behind it, the frames between decoded and dropped. 0, kStopped, kPassed, or the error (a frame of
    // another size or form than the header's: -2).
    std::int32_t decode_av1(Av1Frames& av1, std::int32_t frame, std::uint64_t generation, std::uint8_t* base,
                            const std::array<std::uint64_t, 3>& offsets, const std::array<std::uint32_t, 3>& pitches,
                            std::uint8_t& chroma_siting) {
        if (frame != av1.next()) {
            const std::int32_t least = frame < av1.next() ? 0 : av1.next();
            if (const std::int32_t start = av1_start(frame, least); start != av1.next()) av1.restart(start);
        }
        for (;;) {
            const std::int32_t at = av1.next();
            Dav1dPicture picture{};
            const NebulaMovieFrame entry = index_.frame(static_cast<std::uint32_t>(at));
            const int result = av1.decode(data_ + entry.at, entry.video, picture);
            if (result < 0) {
                av1.restart();  // the next frame asked for starts clean
                return result;
            }
            if (at == frame) {
                if (result != 0) {
                    return 1;  // the unit showed nothing
                }
                std::int32_t written = -2;
                if (picture.p.w == static_cast<int>(index_.width) && picture.p.h == static_cast<int>(index_.height) &&
                    picture.p.layout == DAV1D_PIXEL_LAYOUT_I420 && (picture.p.bpc == 10 || (picture.p.bpc == 8 && !index_.hdr10))) {
                    const auto* y = static_cast<const std::uint8_t*>(picture.data[0]);
                    const auto* u = static_cast<const std::uint8_t*>(picture.data[1]);
                    const auto* v = static_cast<const std::uint8_t*>(picture.data[2]);
                    const MovieYuvTransform transform = movie_yuv_transform(index_.bt709_limited, !index_.bt709_limited);
                    // Left of the pair of luma columns unless the stream says its samples sit on the corner texel.
                    chroma_siting = picture.seq_hdr != nullptr && picture.seq_hdr->chr == DAV1D_CHR_COLOCATED
                                        ? static_cast<std::uint8_t>(kMovieChromaLeft | kMovieChromaTop)
                                        : kMovieChromaLeft;
                    if (index_.hdr10) {
                        copy_hdr10_to_movie_planes(y, picture.stride[0], u, v, picture.stride[1], index_.width, index_.height,
                                                   base, offsets, pitches);
                    } else if (picture.p.bpc == 10) {
                        convert_i420_10_to_movie_planes(y, picture.stride[0], u, v, picture.stride[1], index_.width,
                                                        index_.height, transform, static_cast<std::uint32_t>(frame), base,
                                                        offsets, pitches);
                    } else {
                        convert_i420_to_movie_planes(y, static_cast<std::int32_t>(picture.stride[0]), u, v,
                                                     static_cast<std::int32_t>(picture.stride[1]), index_.width,
                                                     index_.height, transform, base, offsets, pitches);
                    }
                    written = 0;
                }
                dav1d_picture_unref(&picture);
                return written;
            }
            if (result == 0) {
                dav1d_picture_unref(&picture);
            }
            // Catching up: a stop or a jump ends it.
            std::lock_guard<std::mutex> lock(mutex_);
            if (stop_) {
                return kStopped;
            }
            if (generation != generation_) {
                return kPassed;
            }
        }
    }
#endif

    std::string name_;
    CookedMovieIndex index_;
    std::vector<std::uint8_t> owned_;  // a replacement's bytes (empty: the disc's, at data_)
    const std::uint8_t* data_;
    bool replacement_ = false;
    std::function<TextureBackend::UploadChunk(std::uint64_t)> stager_;
    std::vector<std::shared_ptr<TextureBackend::UploadChunk>> pool_;  // decoder thread only
    mutable std::mutex mutex_;
    std::condition_variable wake_;          // the decoder: room in ready_, a jump, or stop
    std::deque<Entry> ready_;               // consecutive frames from the next one the render thread takes
    Entry overtaken_;                       // the newest frame decoded that a jump forward had already passed
    std::int32_t next_ = 0;                 // the frame the decoder takes next
    std::int32_t decoding_ = -1;            // the frame being decoded, of decoding_generation_
    std::uint64_t decoding_generation_ = 0;
    std::uint64_t generation_ = 0;          // counts jumps; a frame decoded before the last is no longer queued
    bool stop_ = false;
    bool broken_ = false;  // the decoder thread has ended
    std::uint64_t decoded_ = 0;
    std::uint64_t shown_ = 0;
    std::uint64_t late_ = 0;  // takes whose frame was not decoded yet
    std::uint64_t seeks_ = 0;
    std::uint64_t failed_ = 0;
    double decode_ms_ = 0.0;
    std::thread thread_;
};

class MoviePlayback::Worker {
public:
    Worker() : thread_([this] { run(); }) {}
    ~Worker() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            stop_ = true;
        }
        wake_.notify_all();
        thread_.join();  // the jobs posted run first
    }
    Worker(const Worker&) = delete;
    Worker& operator=(const Worker&) = delete;

    void post(std::function<void()> job) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            jobs_.push_back(std::move(job));
        }
        wake_.notify_all();
    }
    // Until every job posted so far has run.
    void drain() {
        std::unique_lock<std::mutex> lock(mutex_);
        idle_.wait(lock, [&] { return jobs_.empty() && !running_; });
    }

private:
    void run() {
#if defined(_WIN32)
        (void)::galaxy::host::set_thread_stack_guarantee();  // ST4: room left for a stack overflow's report
#endif
        std::unique_lock<std::mutex> lock(mutex_);
        for (;;) {
            wake_.wait(lock, [&] { return stop_ || !jobs_.empty(); });
            if (jobs_.empty()) break;  // stopped with nothing left
            std::function<void()> job = std::move(jobs_.front());
            jobs_.pop_front();
            running_ = true;
            lock.unlock();
            try {
                job();
            } catch (const std::exception& error) {
                std::cerr << "[movie] the movie thread's job failed: " << error.what() << '\n';
            }
            job = nullptr;  // what it held (a closed decoder) ends here, on this thread
            lock.lock();
            running_ = false;
            if (jobs_.empty()) idle_.notify_all();
        }
        running_ = false;
        idle_.notify_all();
    }

    std::mutex mutex_;
    std::condition_variable wake_;
    std::condition_variable idle_;
    std::deque<std::function<void()>> jobs_;
    bool stop_ = false;
    bool running_ = false;
    std::thread thread_;  // last: it starts once the rest is made
};

struct MoviePlayback::Found {
    std::mutex mutex;
    // The folders' index (replacement_index) of configure() `index_serial` (0: none read yet).
    std::uint64_t index_serial = 0;
    std::unordered_map<std::string, std::filesystem::path> index;
    // The .nmov read for opening `loose_serial` (0: none waiting): its bytes and their index (empty: not a movie).
    std::uint64_t loose_serial = 0;
    std::vector<std::uint8_t> loose;
    CookedMovieIndex loose_index;
    std::filesystem::path loose_file;
};

namespace {

// The lower-case stem a disc movie's path is looked up by ("/MovieData/StaffRoll.thp": "staffroll"); empty: none.
std::string replacement_stem(const char* disc_path) {
    if (disc_path == nullptr) return {};
    const std::string path(disc_path);
    const std::size_t slash = path.find_last_of('/');
    std::string stem = ascii_lower(path.substr(slash == std::string::npos ? 0 : slash + 1u));
    if (const std::size_t dot = stem.find_last_of('.'); dot != std::string::npos) stem.resize(dot);
    return stem;
}

// Every replacement in `folders` by its lower-case stem: a later folder wins; in a folder a .nmov comes before a video
// of its name (Windows: kExtensions), and of videos the first the folder lists.
std::unordered_map<std::string, std::filesystem::path> replacement_index(const std::vector<std::filesystem::path>& folders) {
    std::unordered_map<std::string, std::filesystem::path> index;
    for (const std::filesystem::path& folder : folders) {
        std::unordered_map<std::string, std::filesystem::path> own;
        std::error_code error;
        for (std::filesystem::directory_iterator it(folder, error), end; !error && it != end; it.increment(error)) {
            if (!it->is_regular_file(error)) continue;
            const std::string name = ascii_lower(galaxy::path_text(it->path().stem()));
            const std::string extension = ascii_lower(galaxy::path_text(it->path().extension()));
            if (extension == ".nmov") {
                own[name] = it->path();  // before any video of its name
                continue;
            }
#if defined(_WIN32)
            for (const char* known : kExtensions) {
                if (extension == known && own.find(name) == own.end()) own[name] = it->path();
            }
#endif
        }
        for (auto& [name, path] : own) index[name] = std::move(path);
    }
    return index;
}

// A whole file in one read (a replacement can be hundreds of megabytes: never byte by byte). False when it cannot be.
bool read_whole(const std::filesystem::path& file, std::vector<std::uint8_t>& bytes) {
    std::ifstream in(file, std::ios::binary | std::ios::ate);
    if (!in) return false;
    const std::streamoff size = in.tellg();
    if (size <= 0) return false;
    bytes.resize(static_cast<std::size_t>(size));
    in.seekg(0);
    return static_cast<bool>(in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(size)));
}

}  // namespace

MoviePlayback::MoviePlayback() : found_(std::make_shared<Found>()), worker_(std::make_unique<Worker>()) {}

MoviePlayback::~MoviePlayback() {
    shutdown();
    worker_.reset();
}

void MoviePlayback::configure(std::vector<std::filesystem::path> folders,
                              std::function<TextureBackend::UploadChunk(std::uint64_t)> stager) {
    if (folders != folders_ || index_serial_ == 0u) {
        close();
        folders_ = std::move(folders);
        // The folders read on the movie thread; an opening looks its name up once they are (resolve).
        const std::uint64_t serial = ++index_serial_;
        worker_->post([found = found_, folders = folders_, serial] {
            std::unordered_map<std::string, std::filesystem::path> index = replacement_index(folders);
            std::lock_guard<std::mutex> lock(found->mutex);
            found->index = std::move(index);
            found->index_serial = serial;
        });
#if defined(_WIN32)
        // The video decoder's device, ready before the first movie opens.
        if (!folders_.empty()) worker_->post([] { (void)video_device_manager(); });
#endif
    }
    stager_ = std::move(stager);
}

void MoviePlayback::shutdown() noexcept {
    close();
    if (worker_) worker_->drain();
}

template <class D>
void MoviePlayback::retire(std::unique_ptr<D> decoder) noexcept {
    if (!decoder) return;
    try {
        end_in_job(std::move(decoder), [&](std::function<void()> job) { worker_->post(std::move(job)); });
    } catch (...) {
        // no room for the job: it ended here, with the job
    }
}

void MoviePlayback::close() noexcept {
    g_replacement_movie_size.store(0u, std::memory_order_release);
    if (decoder_) decoder_->add_stats(retired_);
    if (cooked_) cooked_->add_stats(retired_);
    if (loose_) loose_->add_stats(retired_);
    retire(std::move(decoder_));
    retire(std::move(cooked_));
    retire(std::move(loose_));
    cooked_data_ = nullptr;
    loose_rate_ = 0.0f;
    loose_shown_ = false;
    loose_pending_ = false;
    resolving_ = false;
    ++opening_;
    {
        std::lock_guard<std::mutex> lock(found_->mutex);
        found_->loose_serial = 0u;
        found_->loose = {};
    }
    shown_ = {};
    cooked_shown_ = {};
    clock_.close();
    current_name_.clear();
    current_missing_ = false;
}

std::uint32_t replacement_movie_size() noexcept {
    return g_replacement_movie_size.load(std::memory_order_acquire);
}

std::filesystem::path MoviePlayback::find(const char* disc_path) const {
    const std::string stem = replacement_stem(disc_path);
    if (stem.empty()) return {};
    const std::unordered_map<std::string, std::filesystem::path> index = replacement_index(folders_);
    const auto it = index.find(stem);
    return it == index.end() ? std::filesystem::path{} : it->second;
}

void MoviePlayback::resolve(const std::string& name, double frame_rate) {
    std::filesystem::path file;
    {
        std::lock_guard<std::mutex> lock(found_->mutex);
        if (found_->index_serial != index_serial_) {
            current_missing_ = true;  // the folders are not read yet: the disc's own plays meanwhile
            return;
        }
        const std::string stem = replacement_stem(name.c_str());
        const auto it = found_->index.find(stem);
        if (it != found_->index.end()) file = it->second;
    }
    resolving_ = false;
    current_missing_ = file.empty() || !stager_;
    if (current_missing_) return;
    if (ascii_lower(galaxy::path_text(file.extension())) == ".nmov") {
        // A cooked replacement: read on the movie thread, then the cooked decoder plays it, on every system, in the disc
        // movie's place (take_loose); the disc's own plays until it is read.
        current_missing_ = true;
        loose_pending_ = true;
        worker_->post([found = found_, file, serial = opening_] {
            std::vector<std::uint8_t> bytes;
            CookedMovieIndex index;
            if (read_whole(file, bytes)) index = index_cooked_movie(bytes.data(), bytes.size());
            std::lock_guard<std::mutex> lock(found->mutex);
            found->loose_serial = serial;
            found->loose = std::move(bytes);
            found->loose_index = std::move(index);
            found->loose_file = file;
        });
        return;
    }
    decoder_ = std::make_unique<Decoder>(file, frame_rate, stager_);
    ++opened_;
    std::cerr << "[movie] " << name << " -> " << galaxy::path_text(file) << "\n";
}

void MoviePlayback::take_loose(const std::string& name) {
    std::vector<std::uint8_t> bytes;
    CookedMovieIndex index;
    std::filesystem::path file;
    {
        std::lock_guard<std::mutex> lock(found_->mutex);
        if (found_->loose_serial != opening_) return;
        found_->loose_serial = 0u;
        bytes = std::move(found_->loose);
        index = std::move(found_->loose_index);
        file = std::move(found_->loose_file);
    }
    loose_pending_ = false;
    if (index.empty()) {
        std::cerr << "[movie] " << name << " -> " << galaxy::path_text(file) << ": not a movie this build plays\n";
        return;
    }
    loose_rate_ = index.frame_rate;
    loose_ = std::make_unique<CookedDecoder>(name, std::move(index), nullptr, std::move(bytes), true, stager_);
    ++opened_;
    std::cerr << "[movie] " << name << " -> " << galaxy::path_text(file) << "\n";
}

const MovieFrame* MoviePlayback::frame(const MovieFrameMark& mark, double present_seconds, double refresh_hz) {
    if (mark.frame == MovieFrameMark::kNone) {
        if (!current_name_.empty() || cooked_ || loose_) close();
        return nullptr;
    }
    const std::string name(mark.name.data(), strnlen(mark.name.data(), mark.name.size()));
    if (name != current_name_) {
        // No folder scan, file read or decoder's end here: the movie thread does each (ST9).
        close();
        current_name_ = name;
        resolving_ = true;
    }
    if (resolving_) resolve(name, mark.frame_rate);
    if (loose_pending_) take_loose(name);
    if (mark.data != nullptr && mark.data != cooked_data_ && stager_ && !loose_shown_) {
        if (cooked_) cooked_->add_stats(retired_);
        retire(std::move(cooked_));
        cooked_shown_ = {};
        cooked_data_ = mark.data;
        CookedMovieIndex index = index_cooked_movie(mark.data, mark.size);
        if (index.empty()) {
            std::cerr << "[movie] " << name
                      << (mark.size >= 0x2Cu && std::memcmp(mark.data, "NMOV", 4) == 0 && mark.data[0x24] == 1u &&
                                  !movie_av1_supported()
                              ? ": an AV1 movie, and this build has no AV1 decoder\n"
                              : ": not a cooked movie\n");
        } else {
            cooked_ = std::make_unique<CookedDecoder>(name, std::move(index), mark.data, std::vector<std::uint8_t>{}, false,
                                                      stager_);
        }
    }
    if (mark.frame < 0) {
        return nullptr;
    }
    // The frame of this picture's present moment, from the cadence locked to the sound (the mark's frame without one).
    const std::int32_t wanted = clock_.frame(mark.frame, mark.frame_rate, mark.step_seconds, present_seconds, refresh_hz);
    // A replacement's frame once it has one.
    if (!current_missing_ && decoder_ != nullptr && !decoder_->failed()) {
        decoder_->set_rate(mark.frame_rate);
        MovieFrame next{};
        if (decoder_->take(wanted, shown_.frame, next)) {
            shown_ = std::move(next);
        }
        if (shown_.frame >= 0 && shown_.staging) {
            if (shown_.frame + decoder_->frame_step() <= wanted) {
                ++late_;  // the game's frame is not decoded yet: an older one shows
            }
            ++shown_count_;
            return &shown_;
        }
    }
    if (loose_ != nullptr) {
        // The replacement's frame at the game movie's time. The disc's own plays until the first is there: a replacement read
        // late has frames to catch up on, and one that never decodes leaves the disc's.
        const std::int32_t frame = loose_->wrap(mark.frame_rate > 0.0f && loose_rate_ > 0.0f
            ? static_cast<std::int32_t>(std::floor(static_cast<double>(wanted) * loose_rate_ / mark.frame_rate + 1e-6))
            : wanted);
        MovieFrame next{};
        if ((!loose_shown_ || cooked_shown_.frame != frame) && loose_->take(frame, next)) {
            cooked_shown_ = std::move(next);
            if (!loose_shown_) {
                loose_shown_ = true;
                if (cooked_) cooked_->add_stats(retired_);
                retire(std::move(cooked_));
            }
        }
    }
    if (cooked_ != nullptr) {
        const std::int32_t frame = cooked_->wrap(wanted);
        MovieFrame next{};
        if ((!cooked_shown_.staging || cooked_shown_.frame != frame) && cooked_->take(frame, next)) {
            cooked_shown_ = std::move(next);
        }
    }
    return cooked_shown_.staging ? &cooked_shown_ : nullptr;
}

MoviePlayback::Stats MoviePlayback::stats() const {
    Stats stats = retired_;
    stats.opened += opened_;
    stats.shown += shown_count_;
    stats.late += late_;
    stats.cadence_resyncs += clock_.resyncs();
    if (decoder_) decoder_->add_stats(stats);
    if (cooked_) cooked_->add_stats(stats);
    if (loose_) loose_->add_stats(stats);
    return stats;
}

}  // namespace galaxy::render
