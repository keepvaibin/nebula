// plan_post_process, the AA status texts, the start-up self-test and the scene
// anti-aliasing on the WARP software device (no GPU or window needed).
#include "galaxy/render/colour_assist.h"
#include "galaxy/render/post_process.h"
#include "galaxy/render/renderer_d3d12.h"
#include "galaxy/render/utility_shaders.h"
#include "render/core/utility_pipeline_d3d12.h"

#include <dxgi1_4.h>

#include "galaxy/render/render_config.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>

namespace {

using galaxy::render::AaRun;
using galaxy::render::PostProcessPlan;
using galaxy::render::PostProcessSettings;
using galaxy::render::PostProcessStatus;
using Aa = PostProcessSettings::Aa;

int failures = 0;

void expect(bool ok, const char* what) {
    if (!ok) {
        std::cerr << "FAILED: " << what << '\n';
        ++failures;
    }
}

void expect_text(const std::string& got, const char* want) {
    if (got != want) {
        std::cerr << "FAILED: \"" << got << "\" != \"" << want << "\"\n";
        ++failures;
    }
}

PostProcessSettings with(Aa aa, unsigned sharpness = 0u) {
    PostProcessSettings s{};
    s.aa = aa;
    s.sharpness = static_cast<std::uint8_t>(sharpness);
    return s;
}

bool close_to(float a, float b, float tolerance) { return std::fabs(a - b) <= tolerance; }

// HDR10: the PQ curve, the paper white, the roll-off to the display's peak, the colour primaries and the constants the
// shader reads (post_process.hlsl FinalWriteHdr is these formulas; the SDR write is unchanged).
void hdr_output() {
    using namespace galaxy::render;
    expect(close_to(pq_encode(0.0f), 0.0f, 1e-5f), "pq of black");
    expect(close_to(pq_encode(10000.0f), 1.0f, 1e-5f), "pq of the top of the range");
    expect(close_to(pq_encode(100.0f), 0.5081f, 1e-3f), "pq of 100 nits");
    expect(close_to(pq_encode(1000.0f), 0.7518f, 1e-3f), "pq of 1000 nits");
    for (const float nits : {0.1f, 1.0f, 100.0f, 203.0f, 1000.0f, 4000.0f}) {
        expect(close_to(pq_decode(pq_encode(nits)) / nits, 1.0f, 2e-3f), "pq round trip");
    }
    float code[3]{};
    const float white[3] = {1.0f, 1.0f, 1.0f};
    hdr10_encode(white, 200u, 1000u, code);
    expect(close_to(code[0], pq_encode(200.0f), 2e-3f) && close_to(code[1], code[0], 2e-3f) && close_to(code[2], code[0], 2e-3f),
           "SDR white lands on the paper white, neutral");
    hdr10_encode(white, 400u, 1000u, code);
    expect(close_to(code[0], pq_encode(400.0f), 2e-3f), "a higher paper white is brighter");
    const float black[3] = {0.0f, 0.0f, 0.0f};
    hdr10_encode(black, 200u, 1000u, code);
    expect(close_to(code[0], 0.0f, 1e-5f) && close_to(code[1], 0.0f, 1e-5f) && close_to(code[2], 0.0f, 1e-5f), "black stays black");
    const float red[3] = {1.0f, 0.0f, 0.0f};
    hdr10_encode(red, 200u, 1000u, code);
    expect(code[0] > code[1] && code[1] > code[2], "sRGB red in BT.2020: red leads, green next");
    // Highlights above the paper white (bloom): brighter than white, inside the peak, never past it.
    const float bright[3] = {2.0f, 2.0f, 2.0f};
    hdr10_encode(bright, 200u, 1000u, code);
    expect(code[0] > pq_encode(200.0f) && pq_decode(code[0]) <= 1001.0f, "highlights rise above the paper white");
    // A display under the source range: the curve ends at its peak, rising all the way up.
    const float huge[3] = {4.0f, 4.0f, 4.0f};
    float last = 0.0f;
    bool rising = true;
    for (const float level : {0.5f, 1.0f, 1.5f, 2.0f, 3.0f, 4.0f, 8.0f}) {
        const float picture[3] = {level, level, level};
        hdr10_encode(picture, 200u, 600u, code);
        const float nits = pq_decode(code[0]);
        rising = rising && nits >= last - 0.5f && nits <= 600.5f;
        last = nits;
    }
    expect(rising, "roll-off to a 600 nit display rises and never passes the peak");
    hdr10_encode(huge, 200u, 600u, code);
    expect(close_to(pq_decode(code[0]), 600.0f, 2.0f), "the top of the source range reaches the peak");
    // A hue-preserving roll-off: the channels keep their ratios.
    const float tint[3] = {3.0f, 1.5f, 0.75f};
    hdr10_encode(tint, 200u, 600u, code);
    const float ratio = pq_decode(code[1]) / pq_decode(code[0]);
    float untouched[3]{};
    hdr10_encode(tint, 200u, 10000u, untouched);
    expect(close_to(ratio, pq_decode(untouched[1]) / pq_decode(untouched[0]), 2e-3f), "roll-off keeps the hue");

    // The levels and the constants word.
    RenderConfig cfg{};
    cfg.hdr = true;
    cfg.paper_white = 10u;
    DisplayHdr display{};
    display.available = true;
    PostOutput levels = post_output_for(cfg, display);
    expect(levels.hdr && levels.paper_white_nits == kPaperWhiteMin && levels.peak_nits == 1000u, "paper white floor, 1000 nit default peak");
    cfg.paper_white = 9999u;
    display.peak_nits = 20000u;
    levels = post_output_for(cfg, display);
    expect(levels.paper_white_nits == kPaperWhiteMax && levels.peak_nits == 10000u, "paper white ceiling, PQ range");
    display.peak_nits = 120u;
    cfg.paper_white = 300u;
    levels = post_output_for(cfg, display);
    expect(levels.peak_nits == 300u, "the peak stays at or above the paper white");
    // The calibrated peak and black over the display's report.
    cfg.paper_white = 200u;
    cfg.hdr_peak = 750u;
    cfg.hdr_black = 20u;
    display.peak_nits = 1000u;
    levels = post_output_for(cfg, display);
    expect(levels.peak_nits == 750u && levels.black == 20u && levels.pattern == HdrPattern::None,
           "the calibrated peak and black");
    // The calibration's live levels while it is up, then the settings' again.
    HdrCalibration calibration{};
    calibration.active = true;
    calibration.pattern = HdrPattern::Peak;
    calibration.peak_nits = 1450u;
    calibration.black = 3u;
    calibration.paper_white_nits = 240u;
    set_hdr_calibration(calibration);
    levels = post_output_for(cfg, display);
    expect(levels.peak_nits == 1450u && levels.black == 3u && levels.paper_white_nits == 240u &&
               levels.pattern == HdrPattern::Peak,
           "the calibration's levels while it is up");
    set_hdr_calibration(HdrCalibration{});
    expect(post_output_for(cfg, display).peak_nits == 750u, "the settings' levels after it");
    cfg.hdr_peak = 0u;
    cfg.hdr_black = 0u;
    // The peak's steps: 100 to 10000, rising, each found again by its level.
    bool steps_ok = hdr_peak_at(0u) == kHdrPeakMin && hdr_peak_at(kHdrPeakSteps) == kHdrPeakMax &&
                    hdr_peak_at(36u) == 1000u && normalized_hdr_peak(1013u) == 1000u && normalized_hdr_peak(0u) == 0u;
    for (unsigned step = 0u; step <= kHdrPeakSteps; ++step) {
        steps_ok = steps_ok && hdr_peak_step(hdr_peak_at(step)) == step &&
                   (step == 0u || hdr_peak_at(step) > hdr_peak_at(step - 1u));
    }
    expect(steps_ok, "the peak's steps");
    expect(hdr_black_nits(0u) == 0.0f && close_to(hdr_black_nits(kHdrBlackSteps), 2.0f, 1e-6f) &&
               close_to(hdr_black_nits(kHdrBlackStart), 0.5079f, 1e-4f) &&
               hdr_black_nits(1u) > 0.0f && hdr_black_nits(1u) < 0.0002f,
           "the black's steps");
    levels.paper_white_nits = 200u;
    levels.peak_nits = 1000u;
    levels.black = 100u;
    levels.pattern = HdrPattern::Black;
    const std::int32_t word = post_output_word(levels);
    const std::uint32_t bits = static_cast<std::uint32_t>(word);
    expect((bits & 511u) == 200u && ((bits >> 9u) & 16383u) == 1000u && ((bits >> 23u) & 127u) == 100u && (bits >> 30u) == 2u,
           "the constants word holds paper white, peak, black and pattern");
    PostConstants constants{};
    set_post_output(constants, levels, 1920u, 1080u);
    expect(constants.origin[2] == 2 && constants.origin[3] == word && constants.turn[1] == 1920 && constants.turn[2] == 1080,
           "HDR last write constants");
    set_post_output(constants, PostOutput{}, 1920u, 1080u);
    expect(constants.origin[2] == 1 && constants.origin[3] == 0, "SDR last write constants are the window's, as before HDR");
    // A 10-bit SDR window: the SDR write at 1023 levels; its capture the 8-bit write (the gates' pictures stay 8-bit).
    PostOutput ten_bit{};
    ten_bit.ten_bit = true;
    set_post_output(constants, ten_bit, 1920u, 1080u);
    expect(constants.origin[2] == 3 && constants.origin[3] == 0, "a 10-bit SDR window's last write");
    PostOutput kept{};  // a picture kept: the plain SDR write, marked so that the colour filter stays off it
    kept.capture = true;
    expect(capture_output(ten_bit) == kept, "a 10-bit window's capture: the 8-bit SDR write");
    PostOutput both = levels;
    both.ten_bit = true;
    set_post_output(constants, both, 1920u, 1080u);
    expect(constants.origin[2] == 2, "HDR10 over 10-bit SDR");
    // A capture of the calibration: the SDR write with the test box's word; of any other HDR picture, the plain SDR write.
    const PostOutput capture = capture_output(levels);
    expect(!capture.hdr && capture.pattern == HdrPattern::Black && capture.black == 100u && capture.peak_nits == 1000u,
           "a capture keeps the test box");
    set_post_output(constants, capture, 1920u, 1080u);
    expect(constants.origin[2] == 1 && constants.origin[3] == post_output_word(capture), "the capture's SDR write draws the box");
    PostOutput no_box = levels;
    no_box.pattern = HdrPattern::None;
    expect(capture_output(no_box) == kept && capture_output(PostOutput{}) == kept, "other captures: plain SDR");
    // The black level lift: what is lit rises to the display's black and above, smoothly, white kept; true black (letterbox
    // and pillar bars, a fade's end) stays at code 0 like the bars outside the picture, on the GPU too (post_process.hlsl).
    const float zero[3] = {0.0f, 0.0f, 0.0f};
    const float near_black[3] = {0.01f, 0.01f, 0.01f};
    const float faint[3] = {1e-4f, 0.0f, 0.0f};
    float lifted[3]{};
    hdr10_encode(zero, 200u, 1000u, lifted, 0.05f);
    // PQ's own zero (ST 2084 at 0 nits) is 7e-7: the 10-bit code is 0, as the bars outside the picture.
    expect(std::lround(lifted[0] * 1023.0f) == 0 && std::lround(lifted[1] * 1023.0f) == 0 &&
               std::lround(lifted[2] * 1023.0f) == 0 && pq_decode(lifted[0]) < 1e-6f,
           "true black (a bar) is not lifted");
    hdr10_encode(faint, 200u, 1000u, lifted, 0.05f);
    expect(pq_decode(lifted[0]) >= 0.05f * 0.99f, "the faintest light lifts to the display's black");
    {
        std::ifstream file(GALAXY_POST_PROCESS_HLSL, std::ios::binary);
        std::string text{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
        // A checkout under core.autocrlf writes CRLF: the anchors below are LF, so the text is read as LF.
        text.erase(std::remove(text.begin(), text.end(), '\r'), text.end());
        const std::size_t at = text.find("float3 HdrRolloff(");
        const std::size_t end = at == std::string::npos ? std::string::npos : text.find("float shown", at);
        const std::string head = end == std::string::npos ? std::string() : text.substr(at, end - at);
        expect(head.find("if (brightest <= 0.0) {\n        return float3(0.0, 0.0, 0.0);") != std::string::npos &&
                   head.find("display_black, display_black") == std::string::npos,
               "the shader keeps true black at code 0 as the CPU does");
    }
    float plain[3]{};
    hdr10_encode(near_black, 200u, 1000u, plain);
    hdr10_encode(near_black, 200u, 1000u, lifted, 0.05f);
    expect(pq_decode(lifted[0]) > pq_decode(plain[0]) && pq_decode(lifted[0]) > 0.05f, "shadows lift above the black");
    hdr10_encode(white, 200u, 1000u, plain);
    hdr10_encode(white, 200u, 1000u, lifted, 0.05f);
    expect(close_to(pq_decode(lifted[0]), pq_decode(plain[0]), pq_decode(plain[0]) * 0.01f), "the paper white keeps its level");
    // The test box: the surround at the top of PQ, the cells at the peak, the picture outside.
    PostOutput peak_test{};
    peak_test.hdr = true;
    peak_test.peak_nits = 800u;
    peak_test.pattern = HdrPattern::Peak;
    const int side = static_cast<int>(kHdrBoxSide * 1080.0f + 0.5f);
    const int box_left = (1920 - side) / 2;
    const int box_top = 324 - side / 2;
    expect(hdr_box(1920, 1080).left == box_left && hdr_box(1920, 1080).top == box_top && hdr_box(1920, 1080).side == side,
           "the box centred across, its middle 0.30 of the height down");
    // At 16:9, 48:9, 4:3, 16:10 and an upright phone: inside the picture, its foot above the middle (the window's half).
    const std::array<std::array<int, 2>, 5> shapes{{{1920, 1080}, {1920, 360}, {1440, 1080}, {2560, 1600}, {1080, 2400}}};
    for (const std::array<int, 2>& shape : shapes) {
        const HdrBox b = hdr_box(shape[0], shape[1]);
        expect(b.left > 0 && b.top > 0 && b.left + b.side < shape[0] && b.top + b.side <= shape[1] / 2 + shape[1] / 40,
               "the box over the window's half at every shape");
    }
    // The star: its middle and its five points in, the gaps between the points and past them out.
    expect(hdr_star(0.0f, 0.0f) && hdr_star(0.0f, 0.95f) && hdr_star(0.9f, 0.29f) && hdr_star(-0.55f, -0.75f) &&
               hdr_star(0.55f, -0.75f) && hdr_star(-0.9f, 0.29f),
           "inside the star");
    expect(!hdr_star(0.45f, 0.62f) && !hdr_star(0.0f, -0.6f) && !hdr_star(0.0f, 1.05f) && !hdr_star(0.9f, 0.9f) &&
               !hdr_star(-0.7f, -0.2f),
           "outside the star");
    const int middle_x = box_left + side / 2;
    const int middle_y = box_top + side / 2;
    expect(hdr_pattern_code(peak_test, box_left + 2, box_top + 2, 1920, 1080) == 1.0f, "the surround at 10000 nits");
    expect(close_to(hdr_pattern_code(peak_test, middle_x, middle_y, 1920, 1080), pq_encode(800.0f), 1e-6f), "the star at the peak");
    // The star sits evenly: as far from the box's top to its point as from its feet to the box's foot.
    int star_top = side;
    int star_foot = 0;
    for (int y = 0; y < side; ++y) {
        for (int x = 0; x < side; ++x) {
            if (hdr_pattern_code(peak_test, box_left + x, box_top + y, 1920, 1080) != 1.0f) {
                star_top = std::min(star_top, y);
                star_foot = std::max(star_foot, y);
            }
        }
    }
    expect(std::abs(star_top - (side - 1 - star_foot)) <= 2, "the star centred up and down in the box");
    expect(hdr_pattern_code(peak_test, 4, 4, 1920, 1080) < 0.0f, "the picture outside the box");
    peak_test.pattern = HdrPattern::Black;
    peak_test.black = kHdrBlackSteps;
    expect(hdr_pattern_code(peak_test, box_left + 2, box_top + 2, 1920, 1080) == 0.0f &&
               close_to(hdr_pattern_code(peak_test, middle_x, middle_y, 1920, 1080), pq_encode(2.0f), 1e-6f),
           "the black test: a star at the black level on true black");
    // The paper white step's still: over the test box's rows, 16:9 at most the picture's width, the window's half the
    // game's; its white card at the SDR white, its lights past it, the encode the game's (the live levels apply).
    for (const std::array<int, 2>& shape : shapes) {
        const HdrBox b = hdr_still_box(shape[0], shape[1]);
        const int wide = hdr_still_width(shape[0], shape[1]);
        expect(b.left >= 0 && b.left + wide <= shape[0] && b.top == hdr_box(shape[0], shape[1]).top &&
                   b.side == hdr_box(shape[0], shape[1]).side && wide >= b.side,
               "the still over the test box's rows at every shape");
        float rgb[3]{};
        expect(!hdr_still_picture(b.left + wide / 2, b.top + b.side, shape[0], shape[1], rgb) &&
                   !hdr_still_picture(b.left + wide / 2, shape[1] - 1, shape[0], shape[1], rgb),
               "the window's half is the game's");
    }
    {
        const HdrBox b = hdr_still_box(1920, 1080);
        const int wide = hdr_still_width(1920, 1080);
        expect(wide == static_cast<int>(16.0f / 9.0f * static_cast<float>(b.side) + 0.5f) && b.left == (1920 - wide) / 2,
               "16:9 at 1920x1080, centred");
        const auto at = [&](float u, float v, float rgb[3]) {
            return hdr_still_picture(b.left + static_cast<int>(u * static_cast<float>(wide)),
                                     b.top + static_cast<int>(v * static_cast<float>(b.side)), 1920, 1080, rgb);
        };
        float rgb[3]{};
        expect(at(0.18f, 0.40f, rgb) && rgb[0] == 1.0f && rgb[1] == 1.0f && rgb[2] == 1.0f, "the white card at the SDR white");
        expect(at(0.40f, 0.50f, rgb) && close_to(std::pow(rgb[0], 2.2f), 0.18f, 1e-4f), "the 18% grey card");
        expect(at(0.66f, 0.24f, rgb) && close_to(std::pow(rgb[0], 2.2f), kHdrStillStarLight, 1e-3f), "the star at six times white");
        expect(at(0.84f, 0.24f, rgb) && close_to(std::pow(rgb[0], 2.2f), kHdrStillDiscLight, 1e-3f), "the disc at twice white");
        expect(at(0.08f, 0.86f, rgb) && rgb[0] == 0.0f && at(0.92f, 0.86f, rgb) && rgb[0] == 1.0f, "the ramp, black to white");
        float sky_top[3]{};
        float sky_low[3]{};
        float grass[3]{};
        expect(at(0.40f, 0.02f, sky_top) && at(0.40f, 0.30f, sky_low) && at(0.97f, 0.75f, grass) && sky_top[2] > sky_top[0] &&
                   sky_low[0] > sky_top[0] && grass[1] > grass[0] && grass[1] > grass[2],
               "the sky paling to the horizon, grass below");
        // Through the encode at the live levels: the card at the paper white, the star rolled into the display's peak.
        float card[3]{};
        float star[3]{};
        at(0.18f, 0.40f, rgb);
        hdr10_encode(rgb, 240u, 600u, card);
        at(0.66f, 0.24f, rgb);
        hdr10_encode(rgb, 240u, 600u, star);
        expect(close_to(pq_decode(card[1]), 240.0f, 3.0f), "the card at the paper white");
        expect(pq_decode(star[1]) > pq_decode(card[1]) && pq_decode(star[1]) <= 600.5f, "the star past it, within the peak");
    }
    PostOutput still_shown = levels;
    still_shown.pattern = HdrPattern::None;
    still_shown.still = true;
    set_post_output(constants, still_shown, 1920u, 1080u);
    expect(constants.turn[3] == 1 && constants.origin[2] == 2, "the HDR write draws the still");
    // The player's colour filter is on what is shown, beside the still, and never in a picture kept.
    g_colour_assist.store(colour_assist_word(2u, 80u));
    set_post_output(constants, still_shown, 1920u, 1080u);
    expect(constants.turn[3] == (1 | 2 << 1 | 80 << 3), "the colour filter reaches the last write");
    set_post_output(constants, PostOutput{}, 1920u, 1080u);
    expect(constants.turn[3] == (2 << 1 | 80 << 3), "an SDR write too");
    set_post_output(constants, capture_output(still_shown), 1920u, 1080u);
    expect(constants.turn[3] == 1, "a capture is without it");
    g_colour_assist.store(0u);
    set_post_output(constants, still_shown, 1920u, 1080u);
    const PostOutput still_capture = capture_output(still_shown);
    expect(!still_capture.hdr && still_capture.still, "a capture keeps the still");
    set_post_output(constants, levels, 1920u, 1080u);
    expect(constants.turn[3] == 0, "no still otherwise");
    {
        galaxy::render::HdrCalibration still_up;
        still_up.active = true;
        still_up.still = true;
        galaxy::render::set_hdr_calibration(still_up);
        expect(post_output_for(cfg, display).still, "the calibration's still reaches the write");
        galaxy::render::set_hdr_calibration(galaxy::render::HdrCalibration{});
        expect(!post_output_for(cfg, display).still, "and leaves with it");
    }
    // HDR is wanted only with the setting and a display that offers it.
    cfg.hdr = false;
    expect(!hdr_output_wanted(cfg, display), "HDR off in the settings");
    cfg.hdr = true;
    display.available = false;
    expect(!hdr_output_wanted(cfg, display), "no HDR display");
    display.available = true;
    expect(hdr_output_wanted(cfg, display), "HDR on and offered");
    // The static metadata: BT.2020 primaries, the display's range.
    display.peak_nits = 800u;
    display.full_frame_nits = 600u;
    display.min_nits_10000 = 50u;
    PostOutput reported{};
    reported.hdr = true;
    reported.peak_nits = 800u;
    const HdrMetadata metadata = hdr10_metadata(display, reported);
    expect(close_to(metadata.red[0], 0.708f, 1e-4f) && close_to(metadata.blue[1], 0.046f, 1e-4f) && close_to(metadata.white[0], 0.3127f, 1e-4f),
           "BT.2020 primaries");
    expect(close_to(metadata.max_luminance, 800.0f, 0.5f) && close_to(metadata.min_luminance, 0.005f, 1e-5f) &&
               close_to(metadata.max_frame_average_light, 600.0f, 0.5f),
           "metadata luminances");
    reported.black = 40u;
    expect(close_to(hdr10_metadata(display, reported).min_luminance, hdr_black_nits(40u), 1e-6f), "the calibrated black");
    reported.pattern = HdrPattern::Peak;
    expect(hdr10_metadata(display, reported).max_luminance == 10000.0f, "a test pattern's metadata covers PQ");
}

void plans() {
    using galaxy::render::plan_post_process;
    // 1x game image (640x456) into an 854x480 window: enlarged, not supersampled.
    PostProcessPlan p = plan_post_process(640, 456, 854, 480, with(Aa::kSmaa));
    expect(p.aa_wanted && p.smaa && !p.fxaa && p.easu && !p.resample && !p.rcas, "smaa + easu at 1x");
    p = plan_post_process(640, 456, 854, 480, with(Aa::kAuto));
    expect(p.smaa && !p.supersampled, "auto runs smaa below 1.5x");
    p = plan_post_process(640, 456, 854, 480, with(Aa::kOff));
    expect(!p.aa_wanted && !p.smaa && !p.fxaa, "off runs no aa");
    p = plan_post_process(640, 456, 854, 480, with(Aa::kFxaa));
    expect(p.aa_wanted && p.fxaa && !p.smaa, "fxaa selected");
    // SMAA unavailable: FXAA replaces it; both unavailable: wanted, nothing runs.
    p = plan_post_process(640, 456, 854, 480, with(Aa::kSmaa), false, true);
    expect(p.aa_wanted && !p.smaa && p.fxaa, "fxaa replaces a failed smaa");
    p = plan_post_process(640, 456, 854, 480, with(Aa::kAuto), false, false);
    expect(p.aa_wanted && !p.smaa && !p.fxaa, "no aa pass when both failed");
    p = plan_post_process(640, 456, 854, 480, with(Aa::kFxaa), true, false);
    expect(p.aa_wanted && !p.fxaa && !p.smaa, "a failed fxaa is not replaced by smaa");
    // 6x (3840x2736) into 2560x1440: supersampled on both axes.
    p = plan_post_process(3840, 2736, 2560, 1440, with(Aa::kAuto));
    expect(p.supersampled && !p.aa_wanted && !p.smaa && p.resample && p.resample_to_target && !p.copy, "auto skips supersampled");
    p = plan_post_process(3840, 2736, 2560, 1440, with(Aa::kSmaa));
    expect(p.smaa && p.resample, "forced smaa on a supersampled image");
    // 6x into 3840x2160: 1.0x horizontally, so not supersampled.
    p = plan_post_process(3840, 2736, 3840, 2160, with(Aa::kAuto));
    expect(!p.supersampled && p.smaa && !p.easu && p.resample, "6x into 4K is not supersampled");
    // Same size: RCAS alone writes the window; without RCAS the copy does.
    p = plan_post_process(1280, 720, 1280, 720, with(Aa::kOff, 20));
    expect(p.rcas && !p.resample && !p.easu && !p.copy, "same size + rcas");
    p = plan_post_process(1280, 720, 1280, 720, with(Aa::kOff, 0));
    expect(!p.rcas && p.resample && p.resample_to_target && p.copy, "same size copy");
    // Enlarging with RCAS: EASU into the intermediate, RCAS to the window.
    p = plan_post_process(640, 456, 1920, 1080, with(Aa::kOff, 20));
    expect(p.easu && p.rcas && !p.resample, "easu then rcas");
    PostProcessSettings bilinear = with(Aa::kOff, 0);
    bilinear.upscaler = PostProcessSettings::Upscaler::kBilinear;
    p = plan_post_process(640, 456, 1920, 1080, bilinear);
    expect(!p.easu && p.resample && p.resample_to_target && !p.copy, "bilinear enlargement");
    p = plan_post_process(1280, 720, 1280, 720, bilinear);
    expect(!p.easu && p.resample && p.resample_to_target && p.copy, "same size copy with bilinear");
    p = plan_post_process(1280, 720, 1280, 721, bilinear);
    expect(p.resample_to_target && !p.copy, "one row taller is a resample");
    p = plan_post_process(0, 456, 1920, 1080, with(Aa::kSmaa));
    expect(!p.aa_wanted && !p.smaa && !p.resample, "empty source draws nothing");
}

PostProcessStatus live(Aa aa, unsigned quality, AaRun ran, bool wanted = true) {
    PostProcessStatus s{};
    s.initialized = true;
    s.smaa_ok = true;
    s.fxaa_ok = true;
    s.live_aa = static_cast<std::uint8_t>(aa);
    s.live_quality = static_cast<std::uint8_t>(quality);
    s.last_run = ran;
    s.last_wanted = wanted;
    s.frames = 10;
    return s;
}

void auto_follows_the_look() {
    galaxy::render::RenderConfig config{};
    config.aa_mode = 2u;
    config.ray_tracing_enabled = true;
    expect(galaxy::render::post_process_settings_from(config).aa == Aa::kAuto, "auto smooths the traced picture");
    config.ray_tracing_enabled = false;
    expect(galaxy::render::post_process_settings_from(config).aa == Aa::kOff, "auto leaves the original look's edges");
    config.aa_mode = 1u;
    expect(galaxy::render::post_process_settings_from(config).aa == Aa::kSmaa, "SMAA chosen smooths every look");
}

void texts() {
    using galaxy::render::anti_aliasing_row_text;
    using galaxy::render::post_process_caps_text;
    expect_text(anti_aliasing_row_text(1, 3, live(Aa::kSmaa, 3, AaRun::kSmaa)), "ANTI-ALIASING: SMAA ULTRA");
    expect_text(anti_aliasing_row_text(2, 0, live(Aa::kAuto, 0, AaRun::kSmaa)), "ANTI-ALIASING: AUTO (SMAA LOW)");
    PostProcessStatus ss = live(Aa::kAuto, 2, AaRun::kNone, false);
    ss.last_supersampled = true;
    expect_text(anti_aliasing_row_text(2, 2, ss), "ANTI-ALIASING: AUTO (SUPERSAMPLED)");
    expect_text(anti_aliasing_row_text(0, 2, live(Aa::kOff, 2, AaRun::kNone, false)), "ANTI-ALIASING: OFF");
    expect_text(anti_aliasing_row_text(3, 2, live(Aa::kFxaa, 2, AaRun::kFxaa)), "ANTI-ALIASING: FXAA");
    PostProcessStatus fallback = live(Aa::kSmaa, 2, AaRun::kFxaa);
    fallback.smaa_ok = false;
    std::snprintf(fallback.smaa_reason.data(), fallback.smaa_reason.size(), "SELF-TEST");
    expect_text(anti_aliasing_row_text(1, 2, fallback), "ANTI-ALIASING: FXAA (SMAA: SELF-TEST)");
    PostProcessStatus none = live(Aa::kSmaa, 2, AaRun::kNone);
    std::snprintf(none.skip_reason.data(), none.skip_reason.size(), "NO MEMORY");
    expect_text(anti_aliasing_row_text(1, 2, none), "ANTI-ALIASING: NOT RUNNING (NO MEMORY)");
    // An unapplied overlay change shows the choice alone.
    expect_text(anti_aliasing_row_text(3, 2, live(Aa::kSmaa, 2, AaRun::kSmaa)), "ANTI-ALIASING: FXAA");
    expect_text(anti_aliasing_row_text(1, 0, live(Aa::kSmaa, 2, AaRun::kSmaa)), "ANTI-ALIASING: SMAA");
    PostProcessStatus off{};
    std::snprintf(off.skip_reason.data(), off.skip_reason.size(), "INIT FAILED");
    expect_text(anti_aliasing_row_text(1, 2, off), "ANTI-ALIASING: NOT RUNNING (INIT FAILED)");
    expect_text(post_process_caps_text(off), "POST-PROCESS: OFF (INIT FAILED)");
    expect_text(post_process_caps_text(live(Aa::kSmaa, 2, AaRun::kSmaa)), "POST-PROCESS: SMAA PASS, FXAA PASS");
    expect_text(post_process_caps_text(fallback), "POST-PROCESS: SMAA FAIL, FXAA PASS");
    PostProcessStatus auto_fxaa = fallback;
    auto_fxaa.live_aa = static_cast<std::uint8_t>(Aa::kAuto);
    expect_text(anti_aliasing_row_text(2, 2, auto_fxaa), "ANTI-ALIASING: AUTO (FXAA)");
    // Every row fits the overlay panel at text scale 4 (39 characters).
    PostProcessStatus worst = fallback;
    std::snprintf(worst.smaa_reason.data(), worst.smaa_reason.size(), "DEVICE LOST");
    expect(anti_aliasing_row_text(1, 2, worst).size() <= 39u, "fallback row fits the panel");
    std::snprintf(off.skip_reason.data(), off.skip_reason.size(), "FAILED");
    expect(anti_aliasing_row_text(2, 2, off).size() <= 39u, "not-running row fits the panel");
}

// The start's rules for a pass that cannot run, and the self-test's judge on pictures that must fail.
void fallbacks() {
    using galaxy::render::aa_availability;
    const auto all = aa_availability(true, true, true);
    expect(all.smaa_ok && all.fxaa_ok && all.smaa_reason[0] == '\0' && all.fxaa_reason[0] == '\0', "both passes");
    const auto no_smaa = aa_availability(false, true, true);
    expect(!no_smaa.smaa_ok && no_smaa.fxaa_ok && std::strcmp(no_smaa.smaa_reason, "PIPELINES") == 0,
           "smaa pipelines missing: reported, fxaa kept");
    const auto no_lookup = aa_availability(true, false, true);
    expect(!no_lookup.smaa_ok && std::strcmp(no_lookup.smaa_reason, "LOOKUP") == 0, "lookup textures missing");
    const auto none = aa_availability(false, true, false);
    expect(!none.smaa_ok && !none.fxaa_ok && std::strcmp(none.fxaa_reason, "PIPELINES") == 0, "no aa pipelines");
    using galaxy::render::kPostSelfTestSize;
    constexpr unsigned kPitch = kPostSelfTestSize * 4u;
    std::array<std::uint8_t, kPitch * kPostSelfTestSize> pattern{};
    galaxy::render::write_post_self_test_pattern(pattern.data(), kPitch);
    expect(!galaxy::render::check_post_self_test(pattern.data(), pattern.data(), kPitch).passed,
           "a pass that changes nothing fails the self-test");
    std::array<std::uint8_t, kPitch * kPostSelfTestSize> stray = pattern;
    for (unsigned y = 0; y < kPostSelfTestSize; ++y) {
        for (unsigned x = 0; x < kPostSelfTestSize; ++x) {
            std::uint8_t* p = stray.data() + y * kPitch + x * 4u;
            p[0] = p[1] = p[2] = static_cast<std::uint8_t>(255u - p[0]);
        }
    }
    expect(!galaxy::render::check_post_self_test(pattern.data(), stray.data(), kPitch).passed,
           "a pass that changes flat areas fails the self-test");
}

void self_test_on_warp() {
    Microsoft::WRL::ComPtr<IDXGIFactory4> factory;
    Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
    Microsoft::WRL::ComPtr<ID3D12Device> device;
    Microsoft::WRL::ComPtr<ID3D12CommandQueue> queue;
    D3D12_COMMAND_QUEUE_DESC qd{};
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) ||
        FAILED(factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter))) ||
        FAILED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device))) ||
        FAILED(device->CreateCommandQueue(&qd, IID_PPV_ARGS(&queue)))) {
        std::cerr << "FAILED: WARP device\n";
        ++failures;
        return;
    }
    galaxy::render::PostProcessor post;
    expect(post.initialize(device.Get(), queue.Get(), PostProcessSettings{}), "initialize on WARP");
    const PostProcessStatus& s = post.status();
    expect(s.initialized, "status initialized");
    expect(s.smaa_ok, "smaa self-test passes");
    expect(s.fxaa_ok, "fxaa self-test passes");
    expect(device->GetDeviceRemovedReason() == S_OK, "device alive after self-test");
    galaxy::render::PostProcessor nothing;
    expect(!nothing.initialize(nullptr, nullptr, PostProcessSettings{}), "no device: initialize fails");
    expect(!nothing.status().initialized && !nothing.status().smaa_ok, "no device: nothing available");
}

// The scene passes on a 64x64 scene target-like target with a stair-stepped edge and an alpha ramp:
// they change colour near the edge and never the alpha; with the scene's image traded to them (RendererD3D12's
// swap_scene_color) the image that takes its place ends as the copy's scene target does, every bit.
void scene_aa_on_warp() {
    using Microsoft::WRL::ComPtr;
    ComPtr<IDXGIFactory4> factory;
    ComPtr<IDXGIAdapter> adapter;
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    D3D12_COMMAND_QUEUE_DESC qd{};
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) ||
        FAILED(factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter))) ||
        FAILED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device))) ||
        FAILED(device->CreateCommandQueue(&qd, IID_PPV_ARGS(&queue)))) {
        std::cerr << "FAILED: WARP device\n";
        ++failures;
        return;
    }
    constexpr unsigned kSize = 64u;
    constexpr unsigned kPitch = kSize * 4u;
    std::array<unsigned char, kPitch * kSize> pattern{};
    for (unsigned y = 0; y < kSize; ++y) {
        for (unsigned x = 0; x < kSize; ++x) {
            // The scene's format: ten bits a colour, two of alpha.
            const std::uint32_t v = y < 20u + x / 4u ? 1023u : 0u;
            const std::uint32_t texel = v | v << 10u | v << 20u | (x * 4u / 64u) << 30u;
            std::memcpy(&pattern[y * kPitch + x * 4u], &texel, sizeof(texel));
        }
    }
    const auto run = [&](Aa aa, unsigned display, AaRun& ran, bool trade = false) {
        std::array<unsigned char, kPitch * kSize> out{};
        PostProcessSettings settings{};
        settings.aa = aa;
        galaxy::render::PostProcessor post;
        ComPtr<ID3D12CommandAllocator> allocator;
        ComPtr<ID3D12GraphicsCommandList> list;
        ComPtr<ID3D12Fence> fence;
        ComPtr<ID3D12DescriptorHeap> rtv_heap;
        ComPtr<ID3D12Resource> target, other, upload, readback;
        galaxy::render::DescriptorRing ring;
        D3D12_DESCRIPTOR_HEAP_DESC hd{};
        hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        hd.NumDescriptors = 1;
        D3D12_HEAP_PROPERTIES def{}, up{}, rb{};
        def.Type = D3D12_HEAP_TYPE_DEFAULT;
        up.Type = D3D12_HEAP_TYPE_UPLOAD;
        rb.Type = D3D12_HEAP_TYPE_READBACK;
        D3D12_RESOURCE_DESC td{};
        td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        td.Width = kSize;
        td.Height = kSize;
        td.DepthOrArraySize = 1;
        td.MipLevels = 1;
        td.Format = DXGI_FORMAT_R10G10B10A2_UNORM;
        td.SampleDesc.Count = 1;
        td.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        D3D12_RESOURCE_DESC bd{};
        bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        bd.Width = pattern.size();
        bd.Height = 1;
        bd.DepthOrArraySize = 1;
        bd.MipLevels = 1;
        bd.SampleDesc.Count = 1;
        bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        unsigned char* mapped = nullptr;
        if (!post.initialize(device.Get(), queue.Get(), settings) ||
            FAILED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator))) ||
            FAILED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr,
                                             IID_PPV_ARGS(&list))) ||
            FAILED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence))) ||
            FAILED(device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&rtv_heap))) ||
            !ring.initialize(device.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 64u, 1u) ||
            FAILED(device->CreateCommittedResource(&def, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_COPY_DEST,
                                                   nullptr, IID_PPV_ARGS(&target))) ||
            FAILED(device->CreateCommittedResource(&def, D3D12_HEAP_FLAG_NONE, &td,
                                                   D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr,
                                                   IID_PPV_ARGS(&other))) ||
            FAILED(device->CreateCommittedResource(&up, D3D12_HEAP_FLAG_NONE, &bd,
                                                   D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                                                   IID_PPV_ARGS(&upload))) ||
            FAILED(device->CreateCommittedResource(&rb, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_COPY_DEST,
                                                   nullptr, IID_PPV_ARGS(&readback))) ||
            FAILED(upload->Map(0, nullptr, reinterpret_cast<void**>(&mapped)))) {
            std::cerr << "FAILED: scene AA test setup\n";
            ++failures;
            return out;
        }
        std::memcpy(mapped, pattern.data(), pattern.size());
        upload->Unmap(0, nullptr);
        const D3D12_CPU_DESCRIPTOR_HANDLE rtv = rtv_heap->GetCPUDescriptorHandleForHeapStart();
        device->CreateRenderTargetView(target.Get(), nullptr, rtv);
        ring.begin_frame(0);
        D3D12_TEXTURE_COPY_LOCATION buffer{};
        buffer.pResource = upload.Get();
        buffer.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        buffer.PlacedFootprint.Footprint = {DXGI_FORMAT_R10G10B10A2_UNORM, kSize, kSize, 1, kPitch};
        D3D12_TEXTURE_COPY_LOCATION texture{};
        texture.pResource = target.Get();
        texture.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        list->CopyTextureRegion(&texture, 0, 0, 0, &buffer, nullptr);
        D3D12_RESOURCE_BARRIER b{};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition.pResource = target.Get();
        b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        b.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
        b.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
        list->ResourceBarrier(1, &b);
        ring.bind(list.Get());
        galaxy::render::PostProcessor::SceneTrade traded;
        if (trade) {
            // The scene's image goes to the passes shader-readable; the scene target's view takes the other image.
            traded = [&](ComPtr<ID3D12Resource>) {
                b.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
                b.Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
                list->ResourceBarrier(1, &b);
                device->CreateRenderTargetView(other.Get(), nullptr, rtv);
                ComPtr<ID3D12Resource> scene = std::move(target);
                target = other;
                return scene;
            };
        }
        ran = post.record_scene_aa(list.Get(), ring, target.Get(), rtv, kSize, kSize, kSize, kSize, display,
                                   display, 1u, 1u, 1u, traded);
        b.Transition.pResource = target.Get();
        texture.pResource = target.Get();
        b.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
        b.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
        list->ResourceBarrier(1, &b);
        buffer.pResource = readback.Get();
        list->CopyTextureRegion(&buffer, 0, 0, 0, &texture, nullptr);
        ring.flush();
        list->Close();
        ID3D12CommandList* lists[] = {list.Get()};
        queue->ExecuteCommandLists(1, lists);
        queue->Signal(fence.Get(), 1);
        HANDLE done = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        fence->SetEventOnCompletion(1, done);
        WaitForSingleObject(done, INFINITE);
        CloseHandle(done);
        readback->Map(0, nullptr, reinterpret_cast<void**>(&mapped));
        std::memcpy(out.data(), mapped, out.size());
        readback->Unmap(0, nullptr);
        return out;
    };
    const auto check = [&](Aa aa, AaRun want, const char* name) {
        AaRun ran = AaRun::kNone;
        const auto out = run(aa, kSize, ran);
        bool alpha_kept = true;
        unsigned changed = 0u;
        unsigned columns = 0u;
        for (unsigned x = 0; x < kSize; ++x) {
            bool column = false;
            for (unsigned y = 0; y < kSize; ++y) {
                const unsigned i = y * kPitch + x * 4u;
                std::uint32_t got = 0u;
                std::uint32_t was = 0u;
                std::memcpy(&got, &out[i], sizeof(got));
                std::memcpy(&was, &pattern[i], sizeof(was));
                alpha_kept = alpha_kept && got >> 30u == was >> 30u;
                if ((got & 0x3FFFFFFFu) != (was & 0x3FFFFFFFu)) {
                    ++changed;
                    column = true;
                }
            }
            columns += column;
        }
        std::string what = std::string(name) + " runs on the scene";
        expect(ran == want, what.c_str());
        what = std::string(name) + " keeps the alpha the game left";
        expect(alpha_kept, what.c_str());
        what = std::string(name) + " smooths the edge";
        expect(changed >= 8u, what.c_str());
        if (want == AaRun::kFxaa) {
            // The edge runs along the rows, a step down every four columns: FXAA blends across it in every column,
            // not only at the steps.
            what = std::string(name) + " blends along the whole edge";
            expect(columns == kSize, what.c_str());
        }
        AaRun traded_ran = AaRun::kNone;
        const auto traded = run(aa, kSize, traded_ran, true);
        what = std::string(name) + " on the traded image ends as on the copy";
        expect(traded_ran == want && traded == out, what.c_str());
    };
    check(Aa::kSmaa, AaRun::kSmaa, "SMAA");
    check(Aa::kFxaa, AaRun::kFxaa, "FXAA");
    AaRun ran = AaRun::kSmaa;
    const auto out = run(Aa::kAuto, kSize / 2u, ran);
    expect(ran == AaRun::kNone && out == pattern, "AUTO leaves a supersampled scene alone");
    expect(device->GetDeviceRemovedReason() == S_OK, "device alive after the scene passes");
}

// DescriptorRing::write_view (P-026): each view is made in its table's slot, the same one written again and again,
// null views and UAVs too, over more frames than are in flight, and no view holds the resource it names.
void write_view_on_warp() {
    using Microsoft::WRL::ComPtr;
    ComPtr<IDXGIFactory4> factory;
    ComPtr<IDXGIAdapter> adapter;
    ComPtr<ID3D12Device> device;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) ||
        FAILED(factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter))) ||
        FAILED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device)))) {
        std::cerr << "FAILED: WARP device\n";
        ++failures;
        return;
    }
    constexpr unsigned kFrames = 2u;
    galaxy::render::DescriptorRing ring;
    expect(ring.initialize(device.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 16u, kFrames), "ring on WARP");
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC rd{};
    rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    rd.Width = 4u;
    rd.Height = 4u;
    rd.DepthOrArraySize = 1;
    rd.MipLevels = 1;
    rd.Format = DXGI_FORMAT_R8G8B8A8_TYPELESS;
    rd.SampleDesc.Count = 1;
    rd.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    ComPtr<ID3D12Resource> texture;
    if (FAILED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_COMMON, nullptr,
                                               IID_PPV_ARGS(&texture)))) {
        std::cerr << "FAILED: WARP texture\n";
        ++failures;
        return;
    }
    const auto references = [&] {
        texture->AddRef();
        return texture->Release();
    };
    const ULONG alone = references();
    const UINT step = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    const auto slot = [&](const galaxy::render::DescriptorRing::Table& t, unsigned i) {
        D3D12_CPU_DESCRIPTOR_HANDLE h = t.cpu;
        h.ptr += static_cast<SIZE_T>(i) * step;
        return h;
    };
    D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
    srv.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srv.Texture2D.MipLevels = 1;
    D3D12_UNORDERED_ACCESS_VIEW_DESC uav{};
    uav.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    uav.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;

    for (unsigned frame = 0u; frame < kFrames * 40u; ++frame) {
        ring.begin_frame(frame % kFrames);
        galaxy::render::DescriptorRing::Table t = ring.allocate(6u);
        ring.write_view(slot(t, 0), texture.Get(), srv);
        ring.write_view(slot(t, 1), texture.Get(), srv);
        D3D12_SHADER_RESOURCE_VIEW_DESC srgb = srv;
        srgb.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
        ring.write_view(slot(t, 2), texture.Get(), srgb);
        ring.write_view(slot(t, 3), nullptr, srv);
        ring.write_view(slot(t, 4), texture.Get(), uav);
        ring.write_view(slot(t, 5), nullptr, uav);
        ring.flush();
    }
    expect(references() == alone, "no view holds the resource it names");
    expect(device->GetDeviceRemovedReason() == S_OK, "device alive after the views");
}

// P-052: the passes' pipelines go through the driver cache: a second post-processor loads every pipeline the first
// made and makes none, and the loaded pipelines pass the self-test. (A second device on one adapter is the same device
// in Direct3D 12, so the cache's guard against another device is not reached here.)
void utility_pipelines_on_warp() {
    using Microsoft::WRL::ComPtr;
    const auto warp = [](ComPtr<ID3D12Device>& device, ComPtr<ID3D12CommandQueue>& queue) {
        ComPtr<IDXGIFactory4> factory;
        ComPtr<IDXGIAdapter> adapter;
        D3D12_COMMAND_QUEUE_DESC qd{};
        return SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) &&
               SUCCEEDED(factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter))) &&
               SUCCEEDED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device))) &&
               SUCCEEDED(device->CreateCommandQueue(&qd, IID_PPV_ARGS(&queue)));
    };
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    if (!warp(device, queue)) {
        std::cerr << "FAILED: WARP device\n";
        ++failures;
        return;
    }
    using galaxy::render::core::utility_pipeline_counts;
    galaxy::render::PostProcessor first;
    expect(first.initialize(device.Get(), queue.Get(), PostProcessSettings{}), "first post-processor on WARP");
    const auto made = utility_pipeline_counts();
    expect(made.made > 0u, "the first post-processor makes its pipelines");
    galaxy::render::PostProcessor second;
    expect(second.initialize(device.Get(), queue.Get(), PostProcessSettings{}), "second post-processor on WARP");
    const auto loaded = utility_pipeline_counts();
    expect(loaded.made == made.made, "the second makes none");
    expect(loaded.loaded > made.loaded, "the second loads them from the cache");
    expect(second.status().smaa_ok && second.status().fxaa_ok, "loaded pipelines pass the self-test");

    // What is handed over as a blob holds no sampler's number, and one program under another root signature has its own name.
    const auto vs = galaxy::render::utility_shader(galaxy::render::UtilityShader::BlitVs);
    const auto pipeline = [&](const D3D12_ROOT_SIGNATURE_DESC& root) {
        ComPtr<ID3D12RootSignature> signature;
        ComPtr<ID3D12PipelineState> out;
        D3D12_GRAPHICS_PIPELINE_STATE_DESC pd{};
        pd.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
        pd.RasterizerState = {.FillMode = D3D12_FILL_MODE_SOLID, .CullMode = D3D12_CULL_MODE_NONE};
        pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        pd.SampleMask = UINT_MAX;
        pd.SampleDesc.Count = 1u;
        if (FAILED(galaxy::render::core::make_root_signature(device.Get(), root, &signature))) {
            return false;
        }
        pd.pRootSignature = signature.Get();
        return SUCCEEDED(galaxy::render::core::utility_pipeline(device.Get(), pd, &out));
    };
    const D3D12_ROOT_PARAMETER constants{.ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV};
    constexpr auto wrap = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
    const D3D12_STATIC_SAMPLER_DESC sampler{.AddressU = wrap, .AddressV = wrap, .AddressW = wrap, .MaxLOD = D3D12_FLOAT32_MAX};
    const D3D12_ROOT_SIGNATURE_DESC plain{}, other{.NumParameters = 1u, .pParameters = &constants};
    expect(!pipeline({.NumStaticSamplers = 1u, .pStaticSamplers = &sampler}), "a root signature with a static sampler is refused");
    expect(pipeline(plain) && pipeline(other) && pipeline(other) && utility_pipeline_counts().made == loaded.made + 2u,
           "a pipeline is named by its root signature too");
}

// P-052: the multisampled scene passes are made by prepare_pipelines, before any frame: two (FXAA's, SMAA's) for each
// sample count the device draws up to the count asked, none again when asked once more, and all again in the wide format.
void prepared_pipelines_on_warp() {
    using Microsoft::WRL::ComPtr;
    ComPtr<IDXGIFactory4> factory;
    ComPtr<IDXGIAdapter> adapter;
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    D3D12_COMMAND_QUEUE_DESC qd{};
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) ||
        FAILED(factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter))) ||
        FAILED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device))) ||
        FAILED(device->CreateCommandQueue(&qd, IID_PPV_ARGS(&queue)))) {
        std::cerr << "FAILED: WARP device\n";
        ++failures;
        return;
    }
    const auto drawn = [&](DXGI_FORMAT format) {
        std::uint64_t counts = 0u;
        for (UINT samples = 2u; samples <= 8u; samples *= 2u) {
            D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS q{format, samples};
            if (SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS, &q, sizeof(q))) &&
                q.NumQualityLevels > 0u) {
                ++counts;
            }
        }
        return counts * 2u;
    };
    const auto total = [] {
        const auto counts = galaxy::render::core::utility_pipeline_counts();
        return counts.made + counts.loaded;
    };
    galaxy::render::PostProcessor post;
    if (!post.initialize(device.Get(), queue.Get(), PostProcessSettings{})) {
        expect(false, "post-processor on WARP");
        return;
    }
    const std::uint64_t start = total();
    post.prepare_pipelines(8u);
    const std::uint64_t prepared = total();
    expect(drawn(DXGI_FORMAT_R10G10B10A2_UNORM) > 0u, "WARP draws the scene's format multisampled");
    expect(prepared - start == drawn(DXGI_FORMAT_R10G10B10A2_UNORM), "a scene pass per AA and sample count, made at once");
    post.prepare_pipelines(8u);
    expect(total() == prepared, "kept: none made again");
    expect(post.set_wide(true), "the wide format");
    const std::uint64_t wide = total();
    const std::uint64_t chain = 6u;  // set_wide's own chain (easu, resample, the SMAA blends, FXAA's two)
    expect(wide - prepared == chain + drawn(DXGI_FORMAT_R16G16B16A16_FLOAT),
           "the scene passes made again in the wide format with it");
}

}  // namespace

int main() {
    // The driver cache reads its file from the data folder: a folder of this run's own, never the user's.
    const std::filesystem::path data = std::filesystem::temp_directory_path() / "nebula-post-process-tests";
    std::error_code ignored;
    std::filesystem::remove_all(data, ignored);
    std::filesystem::create_directories(data, ignored);
    SetEnvironmentVariableW(L"LOCALAPPDATA", data.c_str());
    // First: the driver cache opens on the first device a pipeline is made on.
    utility_pipelines_on_warp();
    hdr_output();
    plans();
    texts();
    auto_follows_the_look();
    fallbacks();
    self_test_on_warp();
    scene_aa_on_warp();
    write_view_on_warp();
    prepared_pipelines_on_warp();
    if (failures != 0) {
        std::cerr << failures << " post-process checks failed\n";
        return 1;
    }
    std::cout << "post-process checks passed\n";
    return 0;
}
