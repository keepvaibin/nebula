// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// A controller's feel settings (input_bindings.h SchemeTuning: stick_outer, stick_curve, trigger_threshold): read and
// written in runtime_settings.ini, held to their ranges, stepped by the controls page, and the trigger threshold a pad's
// own in the controls engine (a trigger pressed from its scheme's threshold, not one shared for every controller).
#include "galaxy/input/live_controls_engine.h"
#include "galaxy/input/stick_shape.h"
#include "galaxy/input_bindings.h"
#include "galaxy/ui/controls_rows.h"

#if defined(_WINDOWS_) || defined(_INC_WINDOWS)
#error Stick feel tests must not include Windows.h
#endif

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <sstream>
#include <string>

namespace {
using namespace galaxy::input;
using namespace galaxy::host::controls;
int failures = 0;
void check(bool ok, const char* what) {
    if (!ok) {
        ++failures;
        std::printf("FAIL: %s\n", what);
    }
}
bool near(float a, float b) { return std::fabs(a - b) <= 1e-5f; }

struct Host final : LiveControlsHost {
    std::uint64_t clock = 1'000'000;
    std::uint64_t now_ms() override { return clock / 1000; }
    std::uint64_t now_us() override { return clock; }
    bool injected(bool) override { return false; }
    PointerSample pointer(bool, bool) override { return {}; }
    NativeMousePointerProjection cursor() override { return {}; }
};

void settings_round_trip() {
    const ControlsConfig defaults = default_controls_config();
    const SchemeTuning& xbox = defaults.tune(ControlScheme::Xbox);
    check(xbox.stick_outer == 1.0f && xbox.stick_curve == 1.0f && near(xbox.trigger_threshold, kTriggerThresholdDefault),
          "the defaults keep the feel the controls had");
    ControlsConfig config = defaults;
    check(apply_controls_setting(config, "tune.xbox.stick_outer", "0.86") && near(config.tune(ControlScheme::Xbox).stick_outer, 0.86f),
          "stick_outer reads");
    check(apply_controls_setting(config, "tune.playstation.stick_curve", "1.7") &&
              near(config.tune(ControlScheme::PlayStation).stick_curve, 1.7f),
          "stick_curve reads");
    check(apply_controls_setting(config, "tune.steam.trigger_threshold", "0.6") &&
              near(config.tune(ControlScheme::Steam).trigger_threshold, 0.6f),
          "trigger_threshold reads");
    const std::string text = format_controls_settings(config);
    // Written as numbers of nine digits (format_g9_c): read back, not compared as text.
    const auto written = [&text](const char* key) {
        const std::size_t at = text.find(key);
        return at == std::string::npos ? std::numeric_limits<float>::quiet_NaN()
                                       : std::strtof(text.c_str() + at + std::strlen(key), nullptr);
    };
    check(near(written("tune.xbox.stick_outer="), 0.86f) && near(written("tune.playstation.stick_curve="), 1.7f) &&
              near(written("tune.steam.trigger_threshold="), 0.6f),
          "the feel settings are written for each controller");
    check(text.find("tune.keyboard.stick_outer") == std::string::npos, "the keyboard has no stick to shape");
    ControlsConfig read = defaults;
    std::istringstream lines(text);
    std::string line;
    while (std::getline(lines, line)) {
        const std::size_t eq = line.find('=');
        if (eq != std::string::npos) (void)apply_controls_setting(read, line.substr(0, eq), line.substr(eq + 1u));
    }
    check(read.tune(ControlScheme::Xbox) == config.tune(ControlScheme::Xbox) &&
              read.tune(ControlScheme::PlayStation) == config.tune(ControlScheme::PlayStation) &&
              read.tune(ControlScheme::Steam) == config.tune(ControlScheme::Steam),
          "the feel settings round-trip");
}

void ranges() {
    ControlsConfig config = default_controls_config();
    SchemeTuning& xbox = config.tune(ControlScheme::Xbox);
    xbox.stick_deadzone = 0.4f;
    xbox.stick_outer = 0.2f;
    xbox.stick_curve = 7.0f;
    xbox.trigger_threshold = std::numeric_limits<float>::quiet_NaN();
    const SchemeTuning sane = sanitize_controls_config(config).tune(ControlScheme::Xbox);
    check(near(sane.stick_outer, kStickOuterLeast) && near(sane.stick_deadzone, 0.4f),
          "an outer dead zone below half the travel takes half; the inner one is kept");
    check(near(sane.stick_curve, kStickCurveMost), "the curve stays within its steps");
    check(near(sane.trigger_threshold, kTriggerThresholdDefault), "a threshold that is not a number takes the default");
}

void controls_page() {
    using galaxy::ui::ControlsRow;
    SchemeTuning tuning = default_controls_config().tune(ControlScheme::Xbox);
    const galaxy::ui::ControlsSensors none{};
    const auto rows = galaxy::ui::controls_tail_rows(ControlScheme::Xbox, tuning, none);
    const auto has = [&rows](ControlsRow row) { return std::find(rows.begin(), rows.end(), row) != rows.end(); };
    check(has(ControlsRow::StickOuter) && has(ControlsRow::StickCurve) && has(ControlsRow::TriggerThreshold),
          "a controller's page has the feel rows");
    const auto keyboard = galaxy::ui::controls_tail_rows(ControlScheme::Keyboard, tuning, none);
    check(std::find(keyboard.begin(), keyboard.end(), ControlsRow::StickOuter) == keyboard.end(), "the keyboard's page has none");
    check(galaxy::ui::change_tuning(ControlsRow::StickOuter, tuning, none, -1) && near(tuning.stick_outer, 0.98f),
          "the outer dead zone steps by 2%");
    check(galaxy::ui::change_tuning(ControlsRow::StickCurve, tuning, none, 3) && near(tuning.stick_curve, 1.3f),
          "the curve steps by 0.1");
    for (int i = 0; i < 40; ++i) (void)galaxy::ui::change_tuning(ControlsRow::StickCurve, tuning, none, 1);
    check(near(tuning.stick_curve, kStickCurveMost), "the curve stops at its most");
    check(galaxy::ui::change_tuning(ControlsRow::TriggerThreshold, tuning, none, 1) && near(tuning.trigger_threshold, 0.4f),
          "the trigger threshold steps to the next 5%");
    for (int i = 0; i < 40; ++i) (void)galaxy::ui::change_tuning(ControlsRow::TriggerThreshold, tuning, none, -1);
    check(near(tuning.trigger_threshold, kTriggerThresholdLeast), "the trigger threshold stops at its least");
}

bool trigger_presses(float threshold, float pull) {
    auto config = default_controls_config();
    config.table(ControlScheme::Xbox) = {};
    config.table(ControlScheme::Xbox)[GameInput::A] = {InputSource{SourceKind::AxisPositive, static_cast<std::uint8_t>(PadAxis::RightTrigger)}};
    config.tune(ControlScheme::Xbox).trigger_threshold = threshold;
    LivePad device;
    device.sample.connected = true;
    device.sample.scheme = ControlScheme::Xbox;
    device.device_slot = 0;
    device.sample.axes[static_cast<std::size_t>(PadAxis::RightTrigger)] = pull;
    LiveControlsFrame frame{config, {}};
    frame.pads = std::span(&device, 1);
    frame.use_pads = true;
    frame.window_focused = true;
    LiveControlsEngine engine;
    Host host;
    return engine.sample(frame, host).input.buttons.a;
}

void trigger_threshold_in_the_engine() {
    check(!trigger_presses(kTriggerThresholdDefault, 0.3f), "a light pull under the default presses nothing");
    check(trigger_presses(0.2f, 0.3f), "the same pull presses at a lighter threshold");
    check(!trigger_presses(0.8f, 0.7f), "a deep threshold waits for a deeper pull");
    check(trigger_presses(0.8f, 0.85f), "and presses past it");
}
}  // namespace

int main() {
    settings_round_trip();
    ranges();
    controls_page();
    trigger_threshold_in_the_engine();
    if (failures == 0) std::printf("stick feel: settings, ranges, controls page and trigger threshold pass\n");
    return failures == 0 ? 0 : 1;
}
