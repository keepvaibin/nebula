// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The menu's settings from the first changed row to the files: one draft of every setting, one count of its changes, one
// Apply that takes all of them or none, one Undo. What a setting is comes from galaxy/ui/settings_keys.inc, so a setting
// added there is drafted, counted, applied, undone and written with no line here.
//
// Apply in three steps, so that the menu's thread never waits on the disk:
//   prepare   the changed rows over what runs now, the rules settled, the device made again where a row needs it;
//   write     every file as one (settings_journal.h), on the settings' own thread;
//   finish    published to the engine when the files hold them; else the device goes back and the draft stays as it was.

#include "galaxy/controller_roster.h"
#include "galaxy/input_bindings.h"
#include "galaxy/render/render_config.h"
#include "galaxy/runtime_settings.h"
#include "galaxy/ui/commit_token.h"
#include "galaxy/ui/settings_journal.h"
#include "galaxy/ui/settings_schema.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace galaxy::ui {

// The phone's on-screen controls, which the host keeps.
struct TouchChoices {
    unsigned size = 0u;  // percent; 0 automatic
    unsigned opacity = 60u;
    bool vibration = true;
    friend bool operator==(const TouchChoices&, const TouchChoices&) = default;
};

// The update check's own file.
struct UpdateChoices {
    bool check_at_start = true;
    friend bool operator==(const UpdateChoices&, const UpdateChoices&) = default;
};

// A mod's actions the player has bound, "<mod id>/<action id>" to its sources, for each control scheme.
using ModBinds = std::array<std::map<std::string, input::TargetBindings>, input::kControlSchemeCount>;

// Every setting a page can change, but the Mods page's list (SettingsPart).
struct SettingsValues {
    render::ConfigFile config{};
    RuntimeSettings runtime{};
    input::ControlsConfig controls{};
    ModBinds mod_binds{};
    TouchChoices touch{};
    UpdateChoices update{};
    bool gpu_timing = false;         // this session's only: no file holds it
    bool reset_touch_places = false; // BUTTON PLACES' Reset: done by Apply, nothing to keep
};

// Settings with no fixed list of keys (the Mods page's list), drafted by their owner and applied with the rest.
class SettingsPart {
public:
    virtual ~SettingsPart() = default;
    [[nodiscard]] virtual unsigned changes() const = 0;
    // The draft back to what runs, or, while its files are being written, to what they are given.
    virtual void revert() = 0;
    // The files as the draft would have them: none when nothing changed. False: they cannot be made.
    [[nodiscard]] virtual bool stage(std::vector<settings::StagedFile>& files) const = 0;
    // The files hold what stage() gave: it is what runs now.
    virtual void publish(const CommitToken& token) = 0;
    // They could not be written: what stage() gave is forgotten, nothing changed.
    virtual void not_written() {}
};

// What the transaction needs of the game it runs in; the tests give their own.
class SettingsHost {
public:
    virtual ~SettingsHost() = default;
    // The settings as the engine runs them now.
    [[nodiscard]] virtual SettingsValues live() const = 0;
    // Choices that cannot stand together brought to ones that can (graphics_rules.h).
    virtual void settle(SettingsValues& next) const = 0;
    // A choice that cannot run before the player answers something (an upscaler to download first) put back in `next` to
    // what `now` has. It stays a change of the draft's.
    virtual void hold_back(SettingsValues& next, const SettingsValues& now) = 0;
    // The device and swap chain made again for `next`. False with `why`: it runs as before.
    [[nodiscard]] virtual bool rebuild(const SettingsValues& next, std::string& why) = 0;
    // Every file that holds one of these settings, whole.
    [[nodiscard]] virtual std::vector<settings::StagedFile> files(const SettingsValues& next) const = 0;
    [[nodiscard]] virtual std::filesystem::path journal_folder() const = 0;
    virtual void publish(const SettingsValues& next, const CommitToken& token) = 0;
    // A change of scope Confirm runs and waits for the player's answer: until it, the files keep `before`'s rows of that
    // scope, whoever writes them. Null: answered.
    virtual void unconfirmed(const SettingsValues* before) = 0;
    // Whether the Apply that changes a setting of scope Confirm from `before` to `next` asks the player to keep it.
    [[nodiscard]] virtual bool asks(const SettingsValues& /*next*/, const SettingsValues& /*before*/) const { return true; }
};

// A choice of input mode that leaves dead the controller it was made with (keyboard and mouse only, or a Wii Remote's
// modes): asked about, and gone back from by itself, since without a keyboard there would be no way back.
[[nodiscard]] inline bool input_mode_asks(RuntimeInputMode next, const std::optional<input::DeviceKey>& chosen_with) noexcept {
    return chosen_with.has_value() && chosen_with->scheme != input::ControlScheme::Keyboard &&
           (next == RuntimeInputMode::KeyboardMouse || is_wii_remote_mode(next));
}

// The device and swap chain made again for `next`, whole or not at all (false with `why`: it runs as before). A renderer
// that can do it while the game runs sets this; with none set the settings of scope Rebuild take effect as the renderer
// reads them. Called on the thread that presses Apply.
using DeviceRebuild = bool (*)(const render::RenderConfig& next, std::string& why);
void set_device_rebuild(DeviceRebuild rebuild);

// The descriptors of one store; an empty list for Mods, which has none.
[[nodiscard]] std::span<const settings::Descriptor> tune_descriptors();
[[nodiscard]] std::span<const settings::Descriptor> touch_descriptors();
[[nodiscard]] std::span<const settings::Descriptor> update_descriptors();

// The rows `a` and `b` differ in, each once ("Graphics/RenderScale", "bind.xbox.a"), in the order of the list.
[[nodiscard]] std::vector<std::string> changed_rows(const SettingsValues& a, const SettingsValues& b);
// Whether `a` and `b` differ in the one setting of this id of the list ("Hdr"): what else publishing a change does.
[[nodiscard]] bool setting_differs(const SettingsValues& a, const SettingsValues& b, std::string_view id);
// The rows `draft` changed from `base`, over `into`: a row is taken whole, every other keeps `into`'s.
void take_changed_rows(SettingsValues& into, const SettingsValues& draft, const SettingsValues& base);

class SettingsTransaction {
public:
    enum class Step { Idle, Prepared, Written };
    enum class Outcome {
        Nothing,        // no change to apply
        Applied,
        RebuildFailed,  // nothing written, nothing changed; why() says what the device said
        WriteFailed,    // nothing changed; the draft stays
    };

    // Starts over from what runs now (the menu opened, or Undo).
    void begin(const SettingsHost& host);
    void add_part(SettingsPart& part) { parts_.push_back(&part); }

    [[nodiscard]] SettingsValues& draft() noexcept { return draft_; }
    [[nodiscard]] const SettingsValues& draft() const noexcept { return draft_; }
    [[nodiscard]] const SettingsValues& base() const noexcept { return base_; }
    [[nodiscard]] unsigned changes() const;
    void revert();

    // What runs now changed without this menu (the window dragged, Alt+Enter, a file edited outside): rows the player has
    // not touched follow it, the others keep the player's choice.
    void rebase(const SettingsHost& host);

    // A change of the window's made without this menu, published: the window dragged or sized, Alt+Enter. Only settings of
    // scope Confirm are taken from `change`; it is no change of the player's on a page.
    void from_outside(SettingsHost& host, const std::function<void(SettingsValues&)>& change);

    // False: nothing to do, or the rebuild failed (outcome()).
    [[nodiscard]] bool prepare(SettingsHost& host);
    // On any one thread, once, between prepare and finish.
    // False: the files could not be written, and are as they were.
    bool write();
    Outcome finish(SettingsHost& host);
    // The three in turn, for a caller that may wait on the disk.
    Outcome apply(SettingsHost& host);

    [[nodiscard]] Step step() const noexcept { return step_.load(std::memory_order_acquire); }
    [[nodiscard]] Outcome outcome() const noexcept { return outcome_; }
    [[nodiscard]] const std::string& why() const noexcept { return why_; }

    // A change of scope Confirm runs but is in no file until the player keeps it.
    [[nodiscard]] bool confirming() const noexcept { return before_confirm_.has_value(); }
    // The player keeps it: the next save writes it.
    void keep(SettingsHost& host);
    // Back to what ran before it, the other rows of that Apply kept. While an Apply is being written, its display is given up
    // too: finish publishes the rest.
    void go_back(SettingsHost& host);

    // One question's answer, written and published by itself: a mod asks during play, and no page's draft is open. The
    // answer's own button is its Apply. False: not written, nothing changed.
    [[nodiscard]] static bool apply_alone(SettingsPart& part, const std::filesystem::path& journal_folder);

    // Tests: asked before each step of the write (settings_journal.h commit_files).
    void set_write_hook(std::function<bool(std::size_t)> hook) { write_hook_ = std::move(hook); }

private:
    [[nodiscard]] std::vector<settings::StagedFile> staged(const SettingsHost& host, const SettingsValues& next) const;

    SettingsValues base_{};
    SettingsValues draft_{};
    SettingsValues next_{};
    SettingsValues prepared_over_{};  // the base next_ was made from: the window may change while the files are written
    SettingsValues mark_{};  // while the files are written: a row of the draft that differs from it was changed since
    bool dropped_ = false;   // Undo, or the menu closed, while the files are written
    bool given_up_ = false;  // go_back while the files are written
    bool asked_ = false;     // what is being written asks to be kept (SettingsHost::asks)
    std::optional<SettingsValues> before_confirm_;  // what ran before the display change now waiting for an answer
    std::vector<SettingsPart*> parts_;
    std::vector<SettingsPart*> staged_parts_;  // the ones that had changes at prepare
    std::vector<settings::StagedFile> files_;
    std::filesystem::path folder_;
    std::function<bool(std::size_t)> write_hook_;
    std::string why_;
    // The settings' thread writes between prepare and finish; everything it reads was set before Prepared, and what it
    // leaves is read after Written.
    std::atomic<Step> step_{Step::Idle};
    Outcome outcome_ = Outcome::Nothing;
    settings::Committed committed_ = settings::Committed::No;
    bool rebuilt_ = false;
    bool parts_staged_ = true;
};

// The menu's own, to read: the tests compare its draft with what each row does. Under no lock: not while a game runs.
[[nodiscard]] const SettingsTransaction& menu_settings();

}  // namespace galaxy::ui
