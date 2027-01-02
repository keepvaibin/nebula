// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The game's movies, decoded off the game thread. The game names the frame it shows (its sound keeps the time) and
// draws its movie quad with the reserved texture ids NEBULA_TEXTURE_MOVIE_Y, _U and _V; the texture store shows that
// frame's planes there. The planes are JPEG's full-range BT.601 YCbCr, as the movie material converts them; each is a
// one-byte texture whose view repeats its value in every channel.
//
// The frame comes from one of two decoders, each on its own thread, ahead of the game, into upload buffers (the
// render thread only records copies):
// - the cooked movie (NMOV in the asset store, galaxy/movie_video.h's JPEG frames): the frame the game names once it
//   is decoded, else the newest one before it; the render thread never waits for the decoder;
// - an HD replacement video (MP4 and what else the platform decodes): <folder>/<name>.<ext> for the disc's
//   /MovieData/<name>.thp, from the folders configure() gives (a later folder wins), the frame of the same time at the
//   replacement's resolution, in place of the cooked one once its first frame is decoded.

#include "galaxy/render/gpu_texture_backend.h"
#include "galaxy/render/movie_upscale.h"

#include <nebula_movie.h>

#include <array>
#include <atomic>
#include <cstring>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace galaxy::render {

// The movie frame a submission draws (the game's movie draw), carried with it to the render thread.
struct MovieFrameMark {
    static constexpr std::int32_t kNone = -1;     // no movie in this submission
    std::array<char, 64> name{};  // the disc path, e.g. /MovieData/PrologueA.thp
    std::int32_t frame = kNone;   // below 0: the movie is opening
    float frame_rate = 0.0f;
    const std::uint8_t* data = nullptr;  // the cooked movie, mapped for the session; null before the game opens it
    std::uint64_t size = 0;
    std::uint32_t width = 0;  // the Y plane; U and V are half each way
    std::uint32_t height = 0;
    // The moment of the game step that named `frame`, in seconds on the presentation clock (qpc_now's); below 0 not
    // known. With it each picture shows the frame of its own present moment (MovieFrameClock), not the step's.
    double step_seconds = -1.0;
};

// A decoded frame: Y (width x height) and U, V (half each way), a byte per texel, in one upload buffer.
struct MovieFrame {
    std::int32_t frame = -1;
    std::int64_t time = 0;  // a replacement's presentation time, 100 ns units
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::shared_ptr<TextureBackend::UploadChunk> staging;
    std::array<std::uint64_t, 3> offsets{};
    std::array<std::uint32_t, 3> pitches{};
    bool hdr10 = false;  // two bytes a texel: ten-bit codes over 1023 in 16, BT.2020 studio range, PQ (else as JPEG's)
    // Where the chroma samples sit against the 2x2 luma texels they colour (kMovieChromaLeft, kMovieChromaTop; 0: in
    // their middle, as JPEG's and as a picture's blocks averaged here).
    std::uint8_t chroma_siting = 0;
};

// A video's chroma sample on the left luma column of its two (MPEG-2, H.264, VP9, AV1), and on the top row as well.
inline constexpr std::uint8_t kMovieChromaLeft = 1u;
inline constexpr std::uint8_t kMovieChromaTop = 2u;

// Full-range BT.601 planes of a BGRA picture (tightly packed rows of `stride` bytes), a byte per texel at
// `offsets`/`pitches` (Y full size, U and V at half each way, rounding up).
void convert_bgra_to_movie_planes(const std::uint8_t* bgra, std::uint32_t width, std::uint32_t height,
                                  std::int32_t stride, std::uint8_t* out, const std::array<std::uint64_t, 3>& offsets,
                                  const std::array<std::uint32_t, 3>& pitches) noexcept;
// A source's YCbCr (its matrix, BT.601 or BT.709, and its range) re-encoded as JPEG's: Y' = ky(Y - y0) + kyb(Cb - 128)
// + kyr(Cr - 128), Cb' = 128 + kbb(Cb - 128) + kbr(Cr - 128), Cr' = 128 + krb(Cb - 128) + krr(Cr - 128), in 16.16 fixed
// point. Luma's chroma terms vanish for a BT.601 source; the chroma never takes luma (the RGB weights sum to one).
struct MovieYuvTransform {
    std::int32_t y0 = 0;
    std::int32_t ky = 65536;
    std::int32_t kyb = 0, kyr = 0;
    std::int32_t kbb = 65536, kbr = 0;
    std::int32_t krb = 0, krr = 65536;
};
[[nodiscard]] MovieYuvTransform movie_yuv_transform(bool bt709, bool full_range) noexcept;
// I420 (`y` rows; `u` and `v` rows at half size, `uv_pitch` apart) into the planes as convert_bgra_to_movie_planes
// writes them.
void convert_i420_to_movie_planes(const std::uint8_t* y, std::int32_t y_pitch, const std::uint8_t* u,
                                  const std::uint8_t* v, std::int32_t uv_pitch, std::uint32_t width,
                                  std::uint32_t height, const MovieYuvTransform& transform, std::uint8_t* out,
                                  const std::array<std::uint64_t, 3>& offsets,
                                  const std::array<std::uint32_t, 3>& pitches) noexcept;
// NV12 (`y` rows, then interleaved Cb Cr rows at half size) into the planes as convert_bgra_to_movie_planes writes them.
void convert_nv12_to_movie_planes(const std::uint8_t* y, std::int32_t y_pitch, const std::uint8_t* uv,
                                  std::int32_t uv_pitch, std::uint32_t width, std::uint32_t height,
                                  const MovieYuvTransform& transform, std::uint8_t* out,
                                  const std::array<std::uint64_t, 3>& offsets,
                                  const std::array<std::uint32_t, 3>& pitches) noexcept;
// The upload layout of the three planes, `texel` bytes a texel; returns the total size.
std::uint64_t movie_plane_layout(std::uint32_t width, std::uint32_t height, std::array<std::uint64_t, 3>& offsets,
                                 std::array<std::uint32_t, 3>& pitches, std::uint32_t texel = 1u) noexcept;
// A ten-bit video's I420 (two bytes a texel, pitches in bytes) into byte planes as convert_i420_to_movie_planes makes
// them, the two bits dropped spread by blue noise (`frame` moves it), so a slow shade keeps its steps apart.
void convert_i420_10_to_movie_planes(const std::uint8_t* y, std::ptrdiff_t y_pitch, const std::uint8_t* u,
                                     const std::uint8_t* v, std::ptrdiff_t uv_pitch, std::uint32_t width,
                                     std::uint32_t height, const MovieYuvTransform& transform, std::uint32_t frame,
                                     std::uint8_t* out, const std::array<std::uint64_t, 3>& offsets,
                                     const std::array<std::uint32_t, 3>& pitches) noexcept;
// HDR10's as it is: each ten-bit code c as the 16-bit unorm nearest c / 1023.
void copy_hdr10_to_movie_planes(const std::uint8_t* y, std::ptrdiff_t y_pitch, const std::uint8_t* u, const std::uint8_t* v,
                                std::ptrdiff_t uv_pitch, std::uint32_t width, std::uint32_t height, std::uint8_t* out,
                                const std::array<std::uint64_t, 3>& offsets,
                                const std::array<std::uint32_t, 3>& pitches) noexcept;

// One cooked movie's frame table (native/include/nebula_movie.h), read where the file holds it: each entry is checked
// once when the index is made, then a frame's video is found by its entry. Empty when the bytes are not a whole NMOV, or
// hold video this build cannot decode.
// The header's word at 0x24 is the codec: 0 the game's JPEG frames, 1 AV1 (a mod's movie; each frame one
// temporal unit of OBUs, frame 0 a key frame, 4:2:0, 8 or 10 bits; only where the build has dav1d, NEBULA_AV1). The word at
// 0x28 is an AV1 movie's colour: 0 BT.601 full range (JPEG's), 1 BT.709 limited range, 2 HDR10 (ten bits, BT.2020 limited
// range through PQ).
enum class CookedMovieCodec : std::uint32_t { Jpeg = 0, Av1 = 1 };
struct CookedMovieIndex {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    CookedMovieCodec codec = CookedMovieCodec::Jpeg;
    bool bt709_limited = false;
    bool hdr10 = false;
    float frame_rate = 0.0f;  // frames a second, as its header says
    const std::uint8_t* data = nullptr;  // the file (the mapped store, which outlives the index)
    std::uint32_t table_at = 0;
    std::uint32_t frames = 0;  // 0: no table

    [[nodiscard]] bool empty() const noexcept { return frames == 0u; }
    // Frame `f`'s entry (f below frames): its video is `video` bytes at `at`.
    [[nodiscard]] NebulaMovieFrame frame(std::uint32_t f) const noexcept {
        NebulaMovieFrame entry;
        std::memcpy(&entry, data + table_at + std::uint64_t{f} * sizeof(entry), sizeof(entry));
        return entry;
    }
};
// Whether an AV1 frame's unit is a key frame that shows: with its sequence header, and no frame after it needs one before it,
// so a decoder can start there.
[[nodiscard]] bool movie_av1_starts_at(const std::uint8_t* unit, std::size_t size) noexcept;
// Whether this build decodes AV1 movies (built with dav1d).
[[nodiscard]] bool movie_av1_supported() noexcept;
// Active replacement movie dimensions (width << 16 | height), or 0 when playing the disc's own movie.
[[nodiscard]] std::uint32_t replacement_movie_size() noexcept;
[[nodiscard]] CookedMovieIndex index_cooked_movie(const std::uint8_t* data, std::uint64_t size);

// Ends `last` in a job given to `post`, and nowhere else: the job alone holds it. A copy kept here until `post` came back made the
// caller the last holder whenever the job was done first, and a closed movie's decoder was then joined on the render thread.
template <class D, class Post>
void end_in_job(std::unique_ptr<D> last, Post&& post) {
    std::shared_ptr<D> held(std::move(last));
    post(std::function<void()>([held = std::move(held)]() mutable { held.reset(); }));
}

class MoviePlayback {
public:
    MoviePlayback();
    MoviePlayback(const MoviePlayback&) = delete;
    MoviePlayback& operator=(const MoviePlayback&) = delete;
    ~MoviePlayback();

    // The folders searched for replacements (a later folder wins) and the upload buffers' maker (any thread). The
    // folders are read on the movie thread (ST9): a movie that opens before they are read plays the disc's own.
    void configure(std::vector<std::filesystem::path> folders,
                   std::function<TextureBackend::UploadChunk(std::uint64_t)> stager);
    // The movie closed and every decoder of it ended, before the upload buffers' maker goes (the renderer's end).
    void shutdown() noexcept;

    // Render thread, each picture: the frame for a picture presented at `present_seconds` (the mark's clock; below 0:
    // not known, the frame the mark names) on a display refreshing at `refresh_hz` (0: not known), or null (no movie,
    // or no frame). Valid until the next call.
    [[nodiscard]] const MovieFrame* frame(const MovieFrameMark& mark, double present_seconds = -1.0,
                                          double refresh_hz = 0.0);

    // The replacement file for a disc movie path (none: empty): `<name>.nmov`, a cooked movie (`nebula-import movie`)
    // played on every system; on Windows also a video file Media Foundation reads (kExtensions). In a folder a .nmov
    // comes before a video of its name. Reads the folders on the calling thread; frame() reads the movie thread's index.
    [[nodiscard]] std::filesystem::path find(const char* disc_path) const;

    struct Stats {
        std::uint64_t opened = 0;  // replacements
        std::uint64_t decoded = 0;
        std::uint64_t shown = 0;
        std::uint64_t late = 0;  // submissions that showed an older replacement frame as its decoder caught up
        std::uint64_t seeks = 0;
        double convert_ms = 0.0;
        std::uint64_t cooked_decoded = 0;  // the cooked movie's frames
        std::uint64_t cooked_shown = 0;
        std::uint64_t cooked_late = 0;  // submissions whose frame was not decoded yet (an earlier one, or the last, showed)
        std::uint64_t cooked_seeks = 0;
        std::uint64_t cooked_failed = 0;  // frames whose data did not decode
        double cooked_decode_ms = 0.0;
        std::uint64_t cadence_resyncs = 0;  // the picture's cadence started again at the sound (a seek, a pause)
    };
    [[nodiscard]] Stats stats() const;

private:
    class Decoder;
    class CookedDecoder;
    // The movie thread (ST9): what must not wait on the render thread, in order: the replacement folders' index, a
    // cooked replacement's file read, and the end of a closed movie's decoders (each joins its own thread).
    class Worker;
    // What the movie thread hands back: the folders' index, a .nmov read (shared with its jobs).
    struct Found;
    void close() noexcept;
    // A closed movie's decoder, ended on the movie thread (its thread joined there, not on the render thread).
    template <class D>
    void retire(std::unique_ptr<D> decoder) noexcept;
    // The opening's replacement from the movie thread's index, once it is read (render thread).
    void resolve(const std::string& name, double frame_rate);
    // The opening's .nmov, once the movie thread has read it: it plays in place of the disc's from its first picture on
    // (render thread).
    void take_loose(const std::string& name);

    std::vector<std::filesystem::path> folders_;
    std::function<TextureBackend::UploadChunk(std::uint64_t)> stager_;
    std::shared_ptr<Found> found_;
    std::uint64_t index_serial_ = 0;  // each configure() with other folders: the index the openings look up
    std::uint64_t opening_ = 0;       // each opening and close: a read for another is dropped
    bool resolving_ = false;          // the opening waits for the folders' index
    bool loose_pending_ = false;      // the opening's .nmov is being read (the disc's own plays meanwhile)
    bool loose_shown_ = false;        // loose_ has given a picture: the disc's own is no longer decoded
    std::unique_ptr<Decoder> decoder_;
    std::unique_ptr<CookedDecoder> cooked_;  // the disc's own
    std::unique_ptr<CookedDecoder> loose_;   // the opening's .nmov
    const std::uint8_t* cooked_data_ = nullptr;
    float loose_rate_ = 0.0f;
    std::string current_name_;
    bool current_missing_ = false;  // no file for current_name_ (looked up once per opening)
    MovieFrame shown_;
    MovieFrame cooked_shown_;
    MovieFrameClock clock_;
    std::uint64_t shown_count_ = 0;
    std::uint64_t late_ = 0;
    std::uint64_t opened_ = 0;
    Stats retired_;  // the closed decoders' counts
    std::unique_ptr<Worker> worker_;  // declared last, so it ends first: the decoders it ends go before the rest
};

}  // namespace galaxy::render
