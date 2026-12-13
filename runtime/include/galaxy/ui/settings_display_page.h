// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "galaxy/ui/settings_model.h"
#include <optional>
#include <utility>

namespace galaxy::ui {

// HDR is offered where the renderer writes HDR10 (RenderFeatureCaps::hdr_output: Direct3D 12 and Vulkan, not Direct3D 11
// or Metal) to a display in HDR, or one Windows can turn HDR on for (P-032).
[[nodiscard]] bool hdr_offered(const render::RenderFeatureStatus& renderer_hdr, bool display_hdr, bool display_switchable) noexcept;

struct DisplayMonitorChoice {
    std::string id;
    std::string name;
};
struct DisplayPageState {
    std::vector<DisplayMonitorChoice> monitors;
    std::optional<std::size_t> current_monitor;
    std::pair<unsigned, unsigned> output_size;
    std::vector<std::pair<unsigned, unsigned>> window_sizes;
    FrameRateCaps frame_rates;
    bool fullscreen_only = false;
    bool fast_offered = false;        // the renderer shows the newest picture at the next refresh (RenderFeatureCaps::present_fast)
    bool hdr_offered = false;         // the display is in HDR mode, or Windows turns it on for the game (get_display_hdr)
    bool hdr_display_on = false;      // the display is in HDR mode now
    bool hdr_active = false;          // the swap chain is HDR10 now
    bool hdr_in_use = false;          // the settings in use (not the draft) have HDR on
    bool hdr_held_sdr = false;        // frame generation keeps the picture SDR
    bool hdr_refused = false;         // Windows keeps HDR off for the display (it refused, or it was turned off outside the game)
    bool ten_bit_offered = false;     // the renderer presents SDR at 10 bits (RenderFeatureCaps::ten_bit_output)
    bool ten_bit_in_use = false;      // the settings in use (not the draft) have 10-BIT OUTPUT on
    bool ten_bit_active = false;      // the SDR swap chain is 10 bits now
};
enum class DisplayChange { Monitor, Mode, Resolution, Aspect };
class DisplayPageHost {
public:
    virtual ~DisplayPageHost() = default;
    virtual DisplayPageState query(const RenderConfig& render) const = 0;
    virtual void changed(DisplayChange change, RenderConfig& render) const = 0;
    // HDR CALIBRATION's button: the calibration opens from `render`'s levels (ui/hdr_calibration.h).
    virtual void calibrate_hdr(const RenderConfig& render) const { (void)render; }
};

// The host outlives the returned row actions.
std::vector<SettingsRow> display_page(const RenderConfig& render, const DisplayPageHost& host);

}  // namespace galaxy::ui
