#include "galaxy/native_input.h"
#include "galaxy/pointer_control.h"

#include <algorithm>
#include <cmath>

namespace galaxy::input {

float normalize_xinput_axis(std::int16_t raw, std::int16_t deadzone) noexcept {
    const int value = static_cast<int>(raw);
    const int dz = static_cast<int>(deadzone);
    const int magnitude = value < 0 ? -value : value;
    if (magnitude <= dz) {
        return 0.0f;
    }
    const int range = value < 0 ? 32768 - dz : 32767 - dz;
    const float scaled =
        static_cast<float>(magnitude - dz) / static_cast<float>(range);
    return std::clamp(value < 0 ? -scaled : scaled, -1.0f, 1.0f);
}

NativeMousePointerProjection project_native_mouse_pointer(
    const NativeMousePointerSample& sample) noexcept {
    NativeMousePointerProjection projection{};
    if (!sample.absolute_valid || !sample.inside_client ||
        sample.client_width <= 1 ||
        sample.client_height <= 1 || sample.viewport.width <= 1 ||
        sample.viewport.height <= 1 || sample.viewport.left < 0 ||
        sample.viewport.top < 0 ||
        sample.viewport.width > sample.client_width - sample.viewport.left ||
        sample.viewport.height > sample.client_height - sample.viewport.top ||
        sample.client_x < 0 || sample.client_y < 0 ||
        sample.client_x >= sample.client_width ||
        sample.client_y >= sample.client_height ||
        sample.client_x < sample.viewport.left ||
        sample.client_y < sample.viewport.top ||
        sample.client_x >= sample.viewport.left + sample.viewport.width ||
        sample.client_y >= sample.viewport.top + sample.viewport.height) {
        return projection;
    }

    const auto project_axis = [](int coordinate, float fraction, int origin, int extent) noexcept {
        const float normalized =
            ((static_cast<float>(coordinate - origin) + fraction) /
             static_cast<float>(extent - 1)) *
                2.0f -
            1.0f;
        return std::clamp(normalized, -1.0f, 1.0f);
    };

    projection.x = project_axis(
        sample.client_x, sample.fraction_x, sample.viewport.left, sample.viewport.width);
    projection.y = project_axis(
        sample.client_y, sample.fraction_y, sample.viewport.top, sample.viewport.height);
    projection.visible = true;
    return projection;
}

std::uint32_t button_bits(const ButtonState& b) noexcept {
    return (b.a ? kButtonA : 0u) | (b.b ? kButtonB : 0u) | (b.one ? kButton1 : 0u) | (b.two ? kButton2 : 0u) |
           (b.plus ? kButtonPlus : 0u) | (b.minus ? kButtonMinus : 0u) | (b.home ? kButtonHome : 0u) |
           (b.up ? kButtonUp : 0u) | (b.down ? kButtonDown : 0u) | (b.left ? kButtonLeft : 0u) |
           (b.right ? kButtonRight : 0u) | (b.c ? kButtonC : 0u) | (b.z ? kButtonZ : 0u);
}

void set_pointer(PlayerInput& input, float x, float y, bool active) noexcept {
    input.pointer_on = active;
    if (!active) {
        return;
    }
    input.pointer_x = std::clamp(x, -1.0f, 1.0f);
    input.pointer_y = std::clamp(y, -1.0f, 1.0f);
    input.has_roll = false;
    input.has_distance = false;
}

StickValue nunchuk_stick(float x, float y) noexcept {
    if (!std::isfinite(x) || !std::isfinite(y)) return {};
    StickValue stick{x, y};
    const float length = x * x + y * y;
    if (length > 1.0f) {
        const float scale = 1.0f / std::sqrt(length);
        stick.x *= scale;
        stick.y *= scale;
    }
    return stick;
}

bool nunchuk_stick_calibration(const std::uint8_t* block, NunchukStickCalibration& out) noexcept {
    NunchukStickCalibration read;
    for (int axis = 0; axis < 2; ++axis) {
        const float high = block[8 + axis * 3];
        const float low = block[9 + axis * 3];
        const float centre = block[10 + axis * 3];
        if (!(low < centre && centre < high)) return false;
        read.high[axis] = high;
        read.low[axis] = low;
        read.centre[axis] = centre;
    }
    out = read;
    return true;
}

StickValue nunchuk_stick_counts(float x, float y, const NunchukStickCalibration& calibration) noexcept {
    const auto axis = [&calibration](float counts, int i) noexcept {
        const float away = counts - calibration.centre[i];
        const float reach = away >= 0.0f ? calibration.high[i] - calibration.centre[i] : calibration.centre[i] - calibration.low[i];
        return reach > 0.0f ? away / reach : 0.0f;
    };
    const StickVector stick = apply_radial_deadzone(axis(x, 0), axis(y, 1), kNunchukDeadZone);
    return nunchuk_stick(stick.x, stick.y);
}

}  // namespace galaxy::input
