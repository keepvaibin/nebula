#pragma once

#include "galaxy/controller_roster.h"
#include "galaxy/input_bindings.h"
#include "galaxy/native_settings_pad.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>

namespace galaxy::input {

// What every host does with its controllers for Nebula's own menus: all of them drive the menu together, and one of them
// gives the input a binding row waits for. A host reads its devices and calls this once a sample; nothing here is of one
// system, so a controller binds and steers the same on all of them.

// One controller's sample, and the slot the CONTROLS page knows it by.
struct MenuPad {
    PadSample sample{};
    std::uint32_t slot = 0u;
};

// The binding row that waits. `id` tells one wait from the next (never 0).
struct MenuPadWait {
    DeviceKey device{};
    std::uint64_t id = 0u;
};

// The controllers as one, for native_settings_pad_step: the menu's buttons of them all, and of each stick axis the one
// pushed furthest.
struct MenuPadWord {
    bool connected = false;  // any controller
    bool withheld = false;   // a press that went to a binding is still down: the game sees nothing of the controllers
    std::uint16_t held_back = 0u;  // the buttons still down of that press, left out of `buttons`
    std::uint16_t buttons = 0u;
    float stick_x = 0.0f;
    float stick_y = 0.0f;
    float right_y = 0.0f;
};

// What of the controllers is the menu's after its step, and not the game's: buttons of the menu's word, and whether the
// sticks and triggers rest as well.
struct MenuPadHold {
    std::uint16_t buttons = 0u;
    bool neutral = false;
};

// `game_buttons`, `game_neutral`: native_settings_pad_step's answer to `word`.
[[nodiscard]] constexpr MenuPadHold menu_pad_hold(const MenuPadWord& word, std::uint16_t game_buttons, bool game_neutral) noexcept {
    return {static_cast<std::uint16_t>(word.held_back | (word.buttons & ~game_buttons)), game_neutral || word.withheld};
}

// A controller's sample as the game may see it.
inline void hold_from_game(PadSample& sample, MenuPadHold hold) noexcept {
    if (!sample.connected) {
        return;
    }
    const std::uint16_t own = settings_pad_buttons(sample.scheme, sample.buttons);
    sample.buttons = unified_from_settings_pad(sample.scheme, static_cast<std::uint16_t>(own & ~hold.buttons),
                                               hold.neutral ? 0u : sample.buttons);
    if (hold.neutral) {
        sample.axes = {};
    }
}

class MenuPads {
public:
    // The fresh press of the waiting row's controller. What is held when the wait begins (the A that asked for it, on any
    // controller) is not one. With no slot given (kKeyboardSlot) the first controller of the scheme is meant.
    [[nodiscard]] std::optional<InputSource> capture(const std::optional<MenuPadWait>& wait, std::span<const MenuPad> pads) noexcept {
        if (!wait.has_value()) {
            before_for_ = 0u;
            return std::nullopt;
        }
        const MenuPad* match = nullptr;
        for (const MenuPad& pad : pads) {
            if (pad.sample.connected && pad.sample.scheme == wait->device.scheme &&
                (wait->device.slot == kKeyboardSlot || pad.slot == wait->device.slot)) {
                match = &pad;
                break;
            }
        }
        if (match == nullptr) {
            return std::nullopt;
        }
        if (before_for_ != wait->id) {
            before_ = match->sample;
            before_for_ = wait->id;
            return std::nullopt;
        }
        const std::optional<InputSource> source = detect_pad_capture(before_, match->sample);
        before_ = match->sample;
        gave_ = gave_ || source.has_value();
        return source;
    }

    // `waiting`: a row waits, or got its press in this sample. The controllers then move no menu, and what is held stays
    // away from it until it is let go: the X a row was bound to does not clear the row, and the stick a row was bound
    // to does not move the selection. The step after a press was given counts as waiting whatever the host says: the menu's
    // thread may have taken the press, and so ended the wait, between the two (#117).
    [[nodiscard]] MenuPadWord word(bool waiting, std::span<const MenuPad> pads) noexcept {
        waiting = std::exchange(gave_, false) || waiting;
        MenuPadWord all{};
        for (const MenuPad& pad : pads) {
            if (!pad.sample.connected) {
                continue;
            }
            all.connected = true;
            all.buttons = static_cast<std::uint16_t>(all.buttons | settings_pad_buttons(pad.sample.scheme, pad.sample.buttons));
            further(all.stick_x, pad.sample.axes[0]);
            further(all.stick_y, pad.sample.axes[1]);
            further(all.right_y, pad.sample.axes[3]);
        }
        withheld_ = waiting ? all.buttons : static_cast<std::uint16_t>(withheld_ & all.buttons);
        all.held_back = withheld_;
        all.buttons = static_cast<std::uint16_t>(all.buttons & ~withheld_);
        all.withheld = waiting || withheld_ != 0u;
        withhold_stick(all.stick_x, 1u, waiting);
        withhold_stick(all.stick_y, 2u, waiting);
        withhold_stick(all.right_y, 4u, waiting);
        return all;
    }

private:
    // A stick pushed during the wait moves no menu until it has come back near its middle.
    void withhold_stick(float& value, std::uint8_t axis, bool waiting) noexcept {
        const bool pushed = std::fabs(value) >= kStickDirectionRelease;
        if (waiting && pushed) {
            withheld_sticks_ = static_cast<std::uint8_t>(withheld_sticks_ | axis);
        } else if (!pushed) {
            withheld_sticks_ = static_cast<std::uint8_t>(withheld_sticks_ & ~axis);
        }
        if (waiting || (withheld_sticks_ & axis) != 0u) {
            value = 0.0f;
        }
    }

    static void further(float& kept, float value) noexcept {
        if (std::fabs(value) > std::fabs(kept)) {
            kept = value;
        }
    }

    PadSample before_{};
    std::uint64_t before_for_ = 0u;
    bool gave_ = false;  // capture() gave a press that word() has not seen yet
    std::uint16_t withheld_ = 0u;
    std::uint8_t withheld_sticks_ = 0u;
};

// The CONTROLS page's wait for a press, of a host whose window thread reads the controllers: asked for and answered on the
// menu's side, filled on the reader's (the caller holds its input lock for both).
class BindingWait {
public:
    void arm(DeviceKey device) noexcept {
        wait_ = MenuPadWait{device, ++count_};
        result_.reset();
    }
    void cancel() noexcept {
        wait_.reset();
        result_.reset();
    }
    // The controllers move no menu: a row waits, or its press is not taken yet.
    [[nodiscard]] bool waiting() const noexcept { return wait_.has_value(); }
    // True when this sample brought the press; the menu is told then (kBindingCaptureKey).
    [[nodiscard]] bool sample(MenuPads& menu, std::span<const MenuPad> pads) noexcept {
        if (result_.has_value()) {
            return false;
        }
        result_ = menu.capture(wait_, pads);
        return result_.has_value();
    }
    [[nodiscard]] std::optional<InputSource> take() noexcept {
        const std::optional<InputSource> result = result_;
        if (result.has_value()) {
            cancel();
        }
        return result;
    }

private:
    std::optional<MenuPadWait> wait_;
    std::optional<InputSource> result_;
    std::uint64_t count_ = 0u;
};

}  // namespace galaxy::input
