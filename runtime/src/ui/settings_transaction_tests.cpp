// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The settings from a changed row to the files and back (galaxy/ui/settings_transaction.h), over the real readers and
// writers of config.ini and runtime_settings.ini: every setting of settings_keys.inc and every value it takes is counted
// once, applied, undone and read back by the next start; a kill at any step of the write leaves all of the old settings or
// all of the new; every row of every page changes a setting of the list and every setting of a page has its row there.
//
// The two walks over every value and every pair wait for the disk after each change (five minutes on GitHub's Windows
// runners), so ctest runs them in parts side by side (cmake/unit_tests.cmake):
//     (no argument)   everything, in one process
//     rest            everything but the two walks
//     values K N      part K of N of the walk over every value
//     pairs K N       part K of N of the walk over every pair of rows
//     parts LIST...   LIST is the arguments of the registered parts: together they must be everything, each once
#include "galaxy/ui/settings_transaction.h"

#include "galaxy/launch_args.h"
#include "galaxy/render_api.h"
#include "galaxy/test_temp.h"
#include "galaxy/ui/controls_rows.h"
#include "galaxy/ui/graphics_rules.h"
#include "galaxy/ui/settings_access_page.h"
#include "galaxy/ui/settings_display_page.h"
#include "galaxy/ui/settings_general_page.h"
#include "galaxy/ui/settings_graphics_page.h"
#include "galaxy/ui/settings_system_page.h"
#include "galaxy/ui/settings_threads.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

using namespace galaxy::ui;
using galaxy::settings::Descriptor;
using galaxy::settings::Page;
using galaxy::settings::Scope;
using galaxy::settings::StagedFile;
using galaxy::settings::Store;
using Outcome = SettingsTransaction::Outcome;
using Step = SettingsTransaction::Step;
namespace fs = std::filesystem;
namespace input = galaxy::input;
namespace render = galaxy::render;

int s_failures = 0;
bool expect(bool condition, const std::string& what) {
    if (!condition) {
        ++s_failures;
        if (s_failures <= 60) std::fprintf(stderr, "FAIL: %s\n", what.c_str());
    }
    return condition;
}

std::string whole(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}
std::string listed(const std::vector<std::string>& rows) {
    std::string text;
    for (const std::string& row : rows) text += (text.empty() ? "" : ", ") + row;
    return "[" + text + "]";
}

constexpr fs::perms kWrite = fs::perms::owner_write | fs::perms::group_write | fs::perms::others_write;

constexpr Offer kRuns{true, nullptr};
constexpr Offer kNot{false, "NOT HERE"};
Capabilities everything() {
    return {.enhanced = kRuns,
            .ray_traced = kRuns,
            .upscalers = {kRuns, kRuns, kRuns, kRuns, kRuns, kRuns, kRuns},
            .ray_reconstruction = kRuns,
            .dlss_frames = kRuns,
            .fsr_frames = kRuns,
            .reflex = kRuns,
            .present_fast = kRuns};
}

// The game's two settings files and the host's two, with the real engine state behind them. The host's own two values
// (the phone's controls, the update check) are kept here and written as the platform writes them: a line each.
class TestHost final : public SettingsHost {
public:
    explicit TestHost(fs::path folder) : folder_(std::move(folder)) {
        std::error_code error;
        fs::remove_all(folder_, error);
        fs::create_directories(folder_);
        galaxy::g_launch_args.settings = folder_;
        reset();
    }
    ~TestHost() override {
        std::error_code error;
        for (const auto& entry : fs::directory_iterator(folder_, error)) {
            fs::permissions(entry.path(), kWrite, fs::perm_options::add, error);
        }
        fs::remove_all(folder_, error);
    }

    // The settings a player starts with, in the engine and in the files.
    void reset() {
        defaults();
        save();
    }
    // Another start of the game: nothing in memory, everything from the files.
    void restart() {
        defaults();
        galaxy::load_runtime_settings_from_file();
        render::load_render_config_from_file();
        touch_ = {};
        update_ = {};
        std::ifstream touch(folder_ / "touch.txt");
        unsigned vibration = 1u;
        if (touch >> touch_.size >> touch_.opacity >> vibration) touch_.vibration = vibration != 0u;
        std::ifstream update(folder_ / "update.txt");
        unsigned enabled = 1u;
        if (update >> enabled) update_.check_at_start = enabled != 0u;
    }
    void save() {
        expect(galaxy::settings::commit_files(folder_, files(live())) == galaxy::settings::Committed::Yes, "the test's files are written");
    }

    SettingsValues live() const override {
        SettingsValues now;
        now.config = {render::get_render_config_chosen(), render::next_start_choices(), 1080u};
        now.runtime = galaxy::get_runtime_settings();
        now.controls = input::get_controls_config();
        now.mod_binds = mod_binds_;
        now.touch = touch_;
        now.update = update_;
        now.gpu_timing = gpu_timing_;
        return now;
    }
    void settle(SettingsValues& next) const override { (void)normalize(next.config.render, can); }
    void hold_back(SettingsValues& next, const SettingsValues& now) override {
        if (hold_upscaler) next.config.render.chosen.upscaler = now.config.render.chosen.upscaler;
    }
    bool rebuild(const SettingsValues& next, std::string& why) override {
        rebuilds.push_back(next.config.render);
        if (rebuild_fails) why = "THE DEVICE SAID NO";
        return !rebuild_fails;
    }
    std::vector<StagedFile> files(const SettingsValues& next) const override {
        return {{folder_ / "config.ini", render::config_text(next.config)},
                {folder_ / "runtime_settings.ini", galaxy::runtime_settings_text_to_apply(next.runtime, next.controls, {})},
                {folder_ / "touch.txt", std::to_string(next.touch.size) + " " + std::to_string(next.touch.opacity) + " " +
                                            (next.touch.vibration ? "1" : "0") + "\n"},
                {folder_ / "update.txt", next.update.check_at_start ? "1\n" : "0\n"}};
    }
    fs::path journal_folder() const override { return folder_; }
    void publish(const SettingsValues& next, const CommitToken& token) override {
        ++published;
        render::set_render_config(next.config.render, token);
        render::set_next_start_choices(next.config.start, token);
        galaxy::set_runtime_settings(next.runtime, token);
        input::set_controls_config(next.controls);
        mod_binds_ = next.mod_binds;
        touch_ = next.touch;
        update_ = next.update;
        gpu_timing_ = next.gpu_timing;
        if (next.reset_touch_places) ++places_reset;
    }
    void unconfirmed(const SettingsValues* before) override {
        waiting = before != nullptr;
        if (before != nullptr) waiting_before = *before;
        galaxy::hold_unconfirmed_input_mode(before != nullptr ? std::optional<galaxy::RuntimeInputMode>(before->runtime.input_mode)
                                                              : std::nullopt);
    }

    const fs::path& folder() const { return folder_; }
    std::map<std::string, std::string> contents() const {
        std::map<std::string, std::string> all;
        for (const auto& entry : fs::directory_iterator(folder_)) all[entry.path().filename().string()] = whole(entry.path());
        return all;
    }

    Capabilities can = everything();
    bool rebuild_fails = false;
    bool hold_upscaler = false;
    std::vector<render::RenderConfig> rebuilds;
    unsigned published = 0u;
    unsigned places_reset = 0u;
    bool waiting = false;
    SettingsValues waiting_before{};

    void defaults() {
        render::set_render_config(render::RenderConfig{});
        galaxy::set_runtime_settings(galaxy::RuntimeSettings{});
        input::set_controls_config(input::default_controls_config());
        mod_binds_ = {};
        touch_ = {};
        update_ = {};
        gpu_timing_ = false;
    }

private:
    fs::path folder_;
    ModBinds mod_binds_{};
    TouchChoices touch_{};
    UpdateChoices update_{};
    bool gpu_timing_ = false;
};

// One setting of the list at its place in the values: for a control scheme's, that scheme's.
struct Setting {
    const Descriptor* what;
    std::size_t scheme = 0u;

    void* in(SettingsValues& values) const {
        switch (what->store) {
        case Store::Config: return &values.config;
        case Store::Runtime: return &values.runtime;
        case Store::Controls: return &values.controls.tuning[scheme];
        case Store::Touch: return &values.touch;
        case Store::Update: return &values.update;
        case Store::Mods: break;
        }
        return nullptr;
    }
    std::string row() const {
        if (what->page == Page::None) return std::string(galaxy::settings::kStoreNames[static_cast<std::size_t>(what->store)]) + "/" + what->key;
        return std::string(galaxy::settings::kPageNames[static_cast<std::size_t>(what->page)]) + "/" + what->row;
    }
    std::string name() const {
        return std::string(what->id) + (what->store == Store::Controls ? " of scheme " + std::to_string(scheme) : std::string());
    }
    std::string value(const SettingsValues& values) const { return what->write(in(const_cast<SettingsValues&>(values))); }
};

// What the game writes of itself (the output's lines): no choice, never a change.
bool state(const Descriptor& setting) { return std::string_view(setting.id) == "OutputLines"; }

// Whether a kind of controller has the setting: the engine keeps none of a sensor the controller lacks.
bool scheme_has(const Descriptor& setting, std::size_t of) {
    const auto scheme = static_cast<input::ControlScheme>(of);
    input::SchemeTuning pointing{};
    pointing.gyro_pointer = pointing.touch_pointer = true;
    const ControlsSensors have{input::scheme_has_motion(scheme), input::scheme_has_motion(scheme), input::scheme_has_touch(scheme), input::scheme_has_motion(scheme), true, true};
    const ControlsSensors lent = with_device_motion(scheme, have);
    const std::string_view id = setting.id;
    if (id == "GyroPointer") return have.gyro;
    if (id == "StandInPointer" || id == "StandInShake") return lent.stands_in;
    if (id == "MotionShake") return input::scheme_has_motion(scheme);  // the others' is StandInShake, on the same row
    if (id == "TouchPointer") return have.touch;
    if (id == "PointerHideRadius") return input::scheme_is_gamepad(scheme);  // beside PointerHide, on no page
    for (const ControlsRow row : controls_tail_rows(scheme, pointing, lent)) {
        const char* const name = row == ControlsRow::PointerSpeed       ? "PointerSpeed"
                                 : row == ControlsRow::InvertPointerY    ? "InvertPointerY"
                                 : row == ControlsRow::MouseShake        ? "MouseShake"
                                 : row == ControlsRow::StickDeadzone     ? "StickDeadzone"
                                 : row == ControlsRow::StickOuter        ? "StickOuter"
                                 : row == ControlsRow::StickCurve        ? "StickCurve"
                                 : row == ControlsRow::TriggerThreshold  ? "TriggerThreshold"
                                 : row == ControlsRow::PointerDeadzone   ? "PointerDeadzone"
                                 : row == ControlsRow::PointerHide       ? "PointerHide"
                                 : row == ControlsRow::Vibration         ? "Vibration"
                                 : row == ControlsRow::VibrationStrength ? "VibrationStrength"
                                 : row == ControlsRow::MotionShake       ? "MotionShake"
                                 : row == ControlsRow::ShakeSensitivity  ? "ShakeSensitivity"
                                 : row == ControlsRow::GyroSensitivity   ? "GyroSensitivity"
                                 : row == ControlsRow::TouchSensitivity  ? "TouchSensitivity"
                                                                         : "";
        if (std::string_view(setting.row) == name) return true;
    }
    return false;
}

// A controller with every row of CONTROLS.
constexpr auto kFullScheme = static_cast<std::size_t>(input::ControlScheme::PlayStation);

std::vector<Setting> every_setting() {
    std::vector<Setting> all;
    for (const auto list : {render::config_descriptors(), galaxy::runtime_descriptors(), touch_descriptors(), update_descriptors()}) {
        for (const Descriptor& setting : list) {
            if (!state(setting)) all.push_back({&setting});
        }
    }
    for (std::size_t scheme = 0; scheme < input::kControlSchemeCount; ++scheme) {
        for (const Descriptor& setting : tune_descriptors()) {
            if (scheme_has(setting, scheme)) all.push_back({&setting, scheme});
        }
    }
    return all;
}

// The same choices. What a renderer reads follows from them, and the engine's own copies (the card and the renderer this
// session runs) are not the player's.
bool same_choices(const SettingsValues& a, const SettingsValues& b) { return changed_rows(a, b).empty(); }

// One part of a walk: every `of`th of its cases, from case `at` on.
struct Share {
    unsigned at = 0u, of = 1u;
    bool mine(std::size_t index) const { return index % of == at; }
};

// What another part's setting adds to the walk's count, counted in memory: the same values read over the same start, and
// no Apply. Every part so holds the whole walk's count to the same bound.
unsigned changes_of(TestHost& host, const Setting& setting) {
    host.defaults();
    SettingsValues before = host.live();
    std::vector<std::string> walk = setting.what->values();
    if (setting.what->store == Store::Controls && setting.scheme != kFullScheme) walk = {walk.front(), walk.back()};
    walk.push_back(setting.value(before));
    unsigned changes = 0u;
    for (const std::string& value : walk) {
        SettingsValues next = before;
        (void)setting.what->read(setting.in(next), value);
        render::derive_engine_fields(next.config.render, render::auto_upscaler());
        if (!setting.what->same(setting.in(next), setting.in(before))) {
            ++changes;
            before = next;
        }
    }
    return changes;
}

// ---- Every setting, every value: one change, applied, read back by the next start, and back again.
void every_value(TestHost& host, Share share) {
    unsigned walked = 0u;
    std::size_t index = 0u;
    for (const Setting& setting : every_setting()) {
        if (!share.mine(index++)) {
            walked += changes_of(host, setting);
            continue;
        }
        const std::vector<std::string> values = setting.what->values();
        expect(values.size() >= 2u, setting.name() + " has values to walk");
        host.reset();
        const SettingsValues first = host.live();
        // The other schemes keep their tuning the same way: their first and last value each.
        std::vector<std::string> walk = values;
        if (setting.what->store == Store::Controls && setting.scheme != kFullScheme) walk = {values.front(), values.back()};
        walk.push_back(setting.value(first));  // and back to where it began
        SettingsTransaction draft;
        draft.begin(host);
        for (const std::string& value : walk) {
            const std::string what = setting.name() + " to \"" + value + "\"";
            const SettingsValues before = host.live();
            const bool read = setting.what->read(setting.in(draft.draft()), value);
            expect(read, what + " is a value of it");
            render::derive_engine_fields(draft.draft().config.render, render::auto_upscaler());
            const bool moved = !setting.what->same(setting.in(draft.draft()), setting.in(const_cast<SettingsValues&>(before)));
            const std::vector<std::string> rows = changed_rows(draft.draft(), draft.base());
            expect(draft.changes() == (moved ? 1u : 0u) && (!moved || rows == std::vector<std::string>{setting.row()}),
                   what + " is one change of its own row; counted " + std::to_string(draft.changes()) + " " + listed(rows));
            if (!moved) continue;
            ++walked;
            // Undo.
            const SettingsValues wanted = draft.draft();
            draft.revert();
            expect(draft.changes() == 0u && same_choices(draft.draft(), before), what + " undone");
            expect(same_choices(host.live(), before), what + " changed nothing before Apply");
            // Apply.
            draft.draft() = wanted;
            const bool rebuild = setting.what->scope == Scope::Rebuild;
            const bool confirm = setting.what->scope == Scope::Confirm;
            host.rebuilds.clear();
            expect(draft.apply(host) == Outcome::Applied, what + " applied");
            expect(host.rebuilds.size() == (rebuild ? 1u : 0u), what + (rebuild ? " makes the device again" : " leaves the device as it is"));
            expect(draft.confirming() == confirm && host.waiting == confirm, what + (confirm ? " waits for the answer" : " waits for none"));
            if (confirm) {
                draft.keep(host);
                host.save();
            }
            expect(draft.changes() == 0u, what + " is no change any more");
            const SettingsValues live = host.live();
            expect(setting.value(live) == value && same_choices(live, wanted),
                   what + " runs, and only it: " + listed(changed_rows(live, wanted)) + " " + setting.value(live));
            // The next start.
            host.restart();
            const SettingsValues again = host.live();
            expect(same_choices(again, live), what + " is what the next start reads: " + listed(changed_rows(again, live)));
            draft.begin(host);
        }
    }
    std::printf("settings transaction: %u changes of %zu settings, part %u of %u applied and read back\n", walked, every_setting().size(),
                share.at + 1u, share.of);
    expect(walked > 400u, "the walk changed every setting");
}

// Two settings of a page that are different rows: two changes, both applied.
void every_pair(TestHost& host, Share share) {
    std::map<Page, std::vector<Setting>> pages;
    std::set<std::string> rows;
    for (const Setting& setting : every_setting()) {
        const bool one = setting.what->store != Store::Controls || setting.scheme == kFullScheme;
        if (one && rows.insert(setting.row()).second) pages[setting.what->page].push_back(setting);
    }
    unsigned pairs = 0u;
    for (const auto& [page, settings] : pages) {
        for (std::size_t i = 0; i < settings.size(); ++i) {
            for (std::size_t j = i + 1u; j < settings.size(); ++j) {
                if (!share.mine(pairs++)) continue;
                host.defaults();  // Apply writes every file
                SettingsTransaction draft;
                draft.begin(host);
                const SettingsValues before = host.live();
                for (const Setting* setting : {&settings[i], &settings[j]}) {
                    for (const std::string& value : setting->what->values()) {
                        if (setting->value(before) != value && setting->what->read(setting->in(draft.draft()), value) &&
                            setting->value(draft.draft()) != setting->value(before)) {
                            break;
                        }
                    }
                }
                const std::string what = settings[i].name() + " with " + settings[j].name();
                const SettingsValues wanted = draft.draft();
                std::vector<std::string> changed = changed_rows(wanted, before);
                std::vector<std::string> both{settings[i].row(), settings[j].row()};
                std::sort(changed.begin(), changed.end());
                std::sort(both.begin(), both.end());
                expect(changed == both && draft.changes() == 2u, what + " are two changes: " + listed(changed));
                expect(draft.apply(host) == Outcome::Applied, what + " applied");
                if (draft.confirming()) {
                    draft.keep(host);
                    host.save();
                }
                expect(same_choices(host.live(), wanted), what + " both run: " + listed(changed_rows(host.live(), wanted)));
                host.restart();
                expect(same_choices(host.live(), wanted), what + " both read back: " + listed(changed_rows(host.live(), wanted)));
            }
        }
    }
    std::printf("settings transaction: %u pairs of rows, part %u of %u run\n", pairs, share.at + 1u, share.of);
    expect(pairs > 300u, "every page's pairs");
}

// Three settings of three files, for the tests of one Apply.
void change_three(SettingsValues& draft) {
    draft.config.render.bloom = 40u;
    draft.runtime.text_speed = 3u;
    draft.update.check_at_start = false;
}

// ---- All or nothing.
void write_failures(TestHost& host) {
    host.reset();
    const auto before_files = host.contents();
    const SettingsValues before = host.live();
    // How many steps one Apply has, and which of them makes it hold.
    std::size_t steps = 0u;
    {
        SettingsTransaction draft;
        draft.begin(host);
        change_three(draft.draft());
        draft.set_write_hook([&steps](std::size_t) { return ++steps, true; });
        expect(draft.apply(host) == Outcome::Applied, "three changes applied");
    }
    const SettingsValues after = host.live();
    expect(steps == 1u + 4u + 1u + 4u + 1u, "a step for the names, each file's text, the journal, each file's place and the journal's end");
    unsigned old_kept = 0u;
    unsigned new_taken = 0u;
    for (std::size_t killed = 0; killed <= steps; ++killed) {
        host.reset();
        SettingsTransaction draft;
        draft.begin(host);
        change_three(draft.draft());
        expect(draft.prepare(host), "prepared");
        draft.set_write_hook([killed](std::size_t step) { return step != killed; });
        (void)draft.write();
        // The game is gone here: no finish. The next start finds the files as the kill left them.
        host.restart();
        const SettingsValues start = host.live();
        const bool all_old = same_choices(start, before);
        const bool all_new = same_choices(start, after);
        old_kept += all_old ? 1u : 0u;
        new_taken += all_new ? 1u : 0u;
        expect(all_old != all_new, "killed at step " + std::to_string(killed) + ": all of the old settings or all of the new, not " +
                                       listed(changed_rows(start, before)));
        expect(all_new == (killed > 5u), "killed at step " + std::to_string(killed) + ": the journal decides");
        for (const auto& [name, text] : host.contents()) {
            expect(before_files.contains(name), "killed at step " + std::to_string(killed) + ": " + name + " is left behind");
        }
    }
    expect(old_kept == 6u && new_taken == steps + 1u - 6u, "six kills keep the old settings, the rest take the new");

    // A write that cannot be made: nothing changed anywhere, the draft stays, and Apply again goes through.
    host.reset();
    std::error_code error;
    const fs::path held = host.folder() / "runtime_settings.ini";
    fs::permissions(held, kWrite, fs::perm_options::remove, error);
    expect(!error, "a file made read-only");
    const auto files = host.contents();
    SettingsTransaction draft;
    draft.begin(host);
    change_three(draft.draft());
    const unsigned published = host.published;
    expect(draft.apply(host) == Outcome::WriteFailed, "a read-only file: the Apply says so");
    expect(host.contents() == files, "and no file is changed or left behind");
    expect(host.published == published && same_choices(host.live(), before), "nothing runs that no file holds");
    expect(draft.changes() == 3u, "the three changes stay to be applied");
    fs::permissions(held, kWrite, fs::perm_options::add, error);
    expect(draft.apply(host) == Outcome::Applied && draft.changes() == 0u && same_choices(host.live(), after), "then Apply again");
    host.restart();
    expect(same_choices(host.live(), after), "and the files hold all three");
}

// ---- The device made again by Apply.
void rebuild_failures(TestHost& host) {
    host.reset();
    const SettingsValues before = host.live();
    const auto files = host.contents();
    const auto change = [](SettingsValues& draft) {
        draft.config.render.chosen.upscaler = render::UpscalerChoice::Dlss;
        draft.config.render.chosen.frame_generation = render::FrameGeneration::Dlss;  // scope Rebuild
        draft.config.render.bloom = 40u;
        draft.runtime.text_speed = 3u;
    };
    // The device refuses: nothing written, nothing changed.
    SettingsTransaction draft;
    draft.begin(host);
    change(draft.draft());
    host.rebuild_fails = true;
    host.rebuilds.clear();
    const unsigned published = host.published;
    expect(draft.apply(host) == Outcome::RebuildFailed && draft.why() == "THE DEVICE SAID NO", "a device that refuses is said");
    expect(draft.step() == Step::Idle && host.contents() == files && host.published == published && same_choices(host.live(), before),
           "and nothing is written or run");
    expect(draft.changes() == 4u, "the changes stay");
    host.rebuild_fails = false;
    // The write fails at each of its steps before the journal holds: the device goes back to what the files say.
    for (std::size_t at = 0; at <= 5u; ++at) {
        host.rebuilds.clear();
        draft.set_write_hook([at](std::size_t step) { return step != at; });
        expect(draft.apply(host) == Outcome::WriteFailed, "the write fails at step " + std::to_string(at));
        expect(host.rebuilds.size() == 2u && host.rebuilds.front().chosen.frame_generation == render::FrameGeneration::Dlss &&
                   host.rebuilds.back() == before.config.render,
               "the device made again for the new settings, and back");
        expect(same_choices(host.live(), before) && draft.changes() == 4u, "nothing runs, the changes stay");
        expect(whole(host.folder() / "config.ini") == files.at("config.ini"), "config.ini is as it was");
    }
    draft.set_write_hook({});
    host.rebuilds.clear();
    expect(draft.apply(host) == Outcome::Applied && host.rebuilds.size() == 1u && draft.changes() == 0u, "then it goes through, the device made once");
    host.restart();
    expect(host.live().config.render.chosen.frame_generation == render::FrameGeneration::Dlss && host.live().runtime.text_speed == 3u,
           "and the files hold it");
}

// ---- A change of the display, until the player keeps it.
// Row 887: an input mode that leaves the controller it was chosen with dead is kept only when the player says so.
void input_mode(TestHost& host) {
    using galaxy::RuntimeInputMode;
    const std::optional<input::DeviceKey> pad = input::DeviceKey{input::ControlScheme::Xbox, 0u};
    const std::optional<input::DeviceKey> keyboard = input::DeviceKey{};
    expect(input_mode_asks(RuntimeInputMode::KeyboardMouse, pad) && input_mode_asks(RuntimeInputMode::RealWiimote, pad) &&
               input_mode_asks(RuntimeInputMode::WiimoteMotion, pad),
           "keyboard and mouse only or a Wii Remote mode chosen with a controller is asked about");
    expect(!input_mode_asks(RuntimeInputMode::KeyboardMouse, keyboard) &&
               !input_mode_asks(RuntimeInputMode::KeyboardMouse, std::nullopt) && !input_mode_asks(RuntimeInputMode::Auto, pad) &&
               !input_mode_asks(RuntimeInputMode::Controller, pad),
           "chosen with the keyboard or the mouse, or a mode that keeps the pad: no question");
    for (const bool keep : {true, false}) {
        host.reset();
        const RuntimeInputMode was = host.live().runtime.input_mode;
        const auto written = [&](RuntimeInputMode mode) {
            return whole(host.folder() / "runtime_settings.ini")
                       .find(std::string("input_mode=") + galaxy::runtime_input_mode_name(mode) + "\n") != std::string::npos;
        };
        SettingsTransaction draft;
        draft.begin(host);
        draft.draft().runtime.input_mode = RuntimeInputMode::KeyboardMouse;
        expect(draft.apply(host) == Outcome::Applied && draft.confirming(), "the input mode is asked about");
        expect(host.live().runtime.input_mode == RuntimeInputMode::KeyboardMouse, "and runs meanwhile");
        expect(written(was), "the files hold the mode that worked while the question waits");
        expect(galaxy::save_runtime_settings_to_file() && written(was), "also after a save made for something else");
        if (keep) {
            draft.keep(host);
            expect(galaxy::save_runtime_settings_to_file() && written(RuntimeInputMode::KeyboardMouse), "kept: the next save has it");
        } else {
            draft.go_back(host);
            expect(host.live().runtime.input_mode == was && written(was), "undone: the old mode runs and is in the files");
        }
        expect(!draft.confirming() && !host.waiting, "answered");
    }
    std::printf("settings transaction: the input mode is asked about, kept or undone\n");
}

void confirm(TestHost& host) {
    for (const bool keep : {true, false}) {
        host.reset();
        const SettingsValues before = host.live();
        SettingsTransaction draft;
        draft.begin(host);
        draft.draft().config.render.display_mode = render::kDisplayWindowed;
        draft.draft().config.render.window_width = 1600u;
        draft.draft().config.render.window_height = 900u;
        draft.draft().runtime.text_speed = 4u;
        expect(draft.changes() == 3u, "the mode, the size and the text speed");
        expect(draft.apply(host) == Outcome::Applied && draft.confirming(), "applied, and asked about");
        expect(host.waiting && host.waiting_before.config.render.display_mode == before.config.render.display_mode,
               "the saves are told what was there before");
        const SettingsValues shown = host.live();
        expect(shown.config.render.display_mode == render::kDisplayWindowed && shown.config.render.window_width == 1600u &&
                   shown.runtime.text_speed == 4u,
               "all three run");
        const auto display_as_it_was = [&](const char* when) {
            const render::ConfigFile file = render::read_config_text(whole(host.folder() / "config.ini"), {});
            expect(file.render.display_mode == before.config.render.display_mode && file.render.window_width == before.config.render.window_width,
                   std::string("the files hold the display as it was ") + when);
        };
        display_as_it_was("while the question waits");
        // A second Apply while the question stands: its own rows are written, the display's still are not.
        draft.draft().config.render.bloom = 20u;
        expect(draft.apply(host) == Outcome::Applied && draft.confirming(), "another row applied meanwhile");
        {
            // The files while the question waits: a kill now starts on the display that worked.
            display_as_it_was("after another Apply");
            expect(render::read_config_text(whole(host.folder() / "config.ini"), {}).render.bloom == 20u, "and the other rows");
            expect(whole(host.folder() / "runtime_settings.ini").find("text_speed=4") != std::string::npos, "the text speed is written");
        }
        if (keep) {
            draft.keep(host);
            host.save();
        } else {
            draft.go_back(host);
        }
        expect(!draft.confirming() && !host.waiting && draft.changes() == 0u, "answered");
        const unsigned mode = keep ? render::kDisplayWindowed : before.config.render.display_mode;
        const unsigned width = keep ? 1600u : before.config.render.window_width;
        for (const bool restarted : {false, true}) {
            if (restarted) host.restart();
            const SettingsValues live = host.live();
            expect(live.config.render.display_mode == mode && live.config.render.window_width == width && live.runtime.text_speed == 4u &&
                       live.config.render.bloom == 20u,
                   std::string(keep ? "kept" : "gone back, the other rows kept") + (restarted ? ", after a start" : ""));
        }
    }
}

// ---- The menu closed while an Apply with a display change is still being written: the other rows run, the display never does.
void display_given_up_while_written(TestHost& host) {
    for (const bool earlier : {false, true}) {
        host.reset();
        const SettingsValues before = host.live();
        SettingsTransaction draft;
        draft.begin(host);
        if (earlier) {
            // An earlier Apply's display still waits for its answer.
            draft.draft().config.render.window_height = 901u;
            expect(draft.apply(host) == Outcome::Applied && draft.confirming(), "a display waits");
        }
        draft.draft().config.render.display_mode = render::kDisplayWindowed;
        draft.draft().config.render.window_width = 1600u;
        draft.draft().runtime.text_speed = 4u;
        expect(draft.prepare(host) && draft.step() == SettingsTransaction::Step::Prepared, "the Apply is being written");
        draft.go_back(host);
        draft.begin(host);
        expect(draft.write() && draft.finish(host) == Outcome::Applied, "the write ends after the menu");
        expect(!draft.confirming() && !host.waiting && draft.changes() == 0u, "nothing waits for an answer");
        for (const bool restarted : {false, true}) {
            if (restarted) host.restart();
            const SettingsValues live = host.live();
            expect(live.config.render.display_mode == before.config.render.display_mode &&
                       live.config.render.window_width == before.config.render.window_width &&
                       live.config.render.window_height == before.config.render.window_height && live.runtime.text_speed == 4u,
                   std::string("the display as it was, the other row kept") + (restarted ? ", after a start" : ""));
        }
    }
}

// ---- The window sized, or Alt+Enter: no change of the player's on a page.
void from_outside(TestHost& host) {
    const auto size = [](SettingsValues& values) {
        values.config.render.window_width = 1111u;
        values.config.render.window_height = 777u;
        values.runtime.text_speed = 4u;  // not the window's to change
    };
    host.reset();
    SettingsTransaction draft;
    draft.begin(host);
    draft.draft().config.render.bloom = 40u;
    draft.from_outside(host, size);
    expect(host.live().config.render.window_width == 1111u && host.live().config.render.window_height == 777u, "the window's size runs");
    expect(host.live().runtime.text_speed == 1u, "and nothing else of it");
    expect(draft.changes() == 1u && draft.draft().config.render.bloom == 40u && draft.draft().config.render.window_width == 1111u,
           "the player's change stays the only one");
    // A size the player chose on the page stays the choice.
    draft.draft().config.render.window_width = 1280u;
    draft.draft().config.render.window_height = 720u;
    draft.from_outside(host, [](SettingsValues& values) { values.config.render.window_width = 1234u; });
    expect(draft.draft().config.render.window_width == 1280u && draft.changes() == 2u, "a size chosen on the page is kept in the draft");
    // While the files are written.
    host.reset();
    draft.begin(host);
    draft.draft().config.render.bloom = 40u;
    expect(draft.prepare(host), "prepared");
    draft.from_outside(host, size);
    (void)draft.write();
    expect(draft.finish(host) == Outcome::Applied && host.live().config.render.window_width == 1111u && host.live().config.render.bloom == 40u &&
               draft.changes() == 0u && !draft.confirming(),
           "sized while the files were written: the size stays, the change is applied, nothing is asked");
}

// ---- The menu goes on while the files are written.
void during_a_write(TestHost& host) {
    const auto started = [&](SettingsTransaction& draft) {
        host.reset();
        draft.begin(host);
        change_three(draft.draft());
        expect(draft.prepare(host) && draft.step() == Step::Prepared, "prepared");
        expect(!draft.prepare(host), "no second Apply before the first ends");
    };
    {
        // A row changed meanwhile, and one changed back.
        SettingsTransaction draft;
        started(draft);
        draft.draft().config.render.sharpness = 30u;
        draft.draft().runtime.text_speed = 1u;
        (void)draft.write();
        expect(draft.finish(host) == Outcome::Applied, "applied");
        expect(host.live().config.render.bloom == 40u && host.live().config.render.sharpness == 0u && host.live().runtime.text_speed == 3u,
               "what was asked for at Apply runs, and no more");
        expect(changed_rows(draft.draft(), draft.base()) == std::vector<std::string>{"Graphics/Sharpness", "General/TextSpeed"},
               "the two rows changed since are changes: " + listed(changed_rows(draft.draft(), draft.base())));
    }
    for (const bool fails : {false, true}) {
        // Undo, or the menu closed and opened, meanwhile.
        for (const bool closed : {false, true}) {
            const std::string what = std::string(closed ? "closed and opened" : "Undo") + (fails ? ", the write fails" : "");
            SettingsTransaction draft;
            started(draft);
            const SettingsValues before = host.live();
            draft.draft().config.render.sharpness = 30u;
            if (closed) {
                draft.begin(host);
            } else {
                draft.revert();
            }
            expect(draft.changes() == 0u, what + ": nothing is left to apply");
            if (fails) draft.set_write_hook([](std::size_t) { return false; });
            (void)draft.write();
            expect(draft.finish(host) == (fails ? Outcome::WriteFailed : Outcome::Applied), what + ": ended");
            expect(draft.changes() == 0u, what + ": and still nothing, not " + listed(changed_rows(draft.draft(), draft.base())));
            expect(changed_rows(draft.draft(), host.live()).empty(),
                   what + ": the pages show what runs, not " + listed(changed_rows(draft.draft(), host.live())));
            expect((host.live().config.render.bloom == 40u) == !fails && host.live().config.render.sharpness == before.config.render.sharpness,
                   what + ": what Apply took runs when it is written, and only then");
        }
    }
    {
        // A choice the host holds back (an upscaler to download first) stays a change; the rest is applied.
        host.reset();
        SettingsTransaction draft;
        draft.begin(host);
        draft.draft().config.render.chosen.upscaler = render::UpscalerChoice::Dlss;
        draft.draft().config.render.bloom = 40u;
        host.hold_upscaler = true;
        expect(draft.apply(host) == Outcome::Applied && host.live().config.render.bloom == 40u &&
                   host.live().config.render.chosen.upscaler == render::UpscalerChoice::Off,
               "held back");
        expect(changed_rows(draft.draft(), draft.base()) == std::vector<std::string>{"Graphics/Upscaler"}, "it stays to be applied");
        expect(draft.apply(host) == Outcome::Nothing, "alone it applies nothing");
        host.hold_upscaler = false;
        expect(draft.apply(host) == Outcome::Applied && draft.changes() == 0u, "answered, it goes through");
        // Contradictions are settled before anything is written.
        draft.draft().config.render.chosen.look = render::Look::RayTraced;
        draft.draft().config.render.chosen.upscaler = render::UpscalerChoice::Sgsr2;
        draft.draft().config.render.chosen.render_scale = 150u;
        expect(draft.apply(host) == Outcome::Applied, "applied");
        const render::GraphicsChoices chosen = host.live().config.render.chosen;
        expect(chosen.upscaler == render::UpscalerChoice::Auto && chosen.render_scale == 100u, "SGSR 2 ray traced, above the output: settled");
    }
}

// ---- Settings with their own draft (the Mods page's list).
class TestPart final : public SettingsPart {
public:
    explicit TestPart(fs::path file) : file_(std::move(file)) {}
    unsigned changes() const override { return draft == live ? 0u : 1u; }
    void revert() override { draft = written_ ? *written_ : live; }
    bool stage(std::vector<StagedFile>& files) const override {
        if (cannot) return false;
        written_ = draft;
        files.push_back({file_, draft});
        return true;
    }
    void publish(const CommitToken&) override {
        live = *written_;
        written_.reset();
        ++published;
    }
    void not_written() override {
        written_.reset();
        ++refused;
    }
    std::string live = "a";
    std::string draft = "a";
    bool cannot = false;
    int published = 0;
    int refused = 0;

private:
    fs::path file_;
    mutable std::optional<std::string> written_;
};

void parts(TestHost& host) {
    host.reset();
    TestPart mods(host.folder() / "mods.ini");
    TestPart still(host.folder() / "still.ini");
    SettingsTransaction draft;
    draft.add_part(mods);
    draft.add_part(still);
    draft.begin(host);
    mods.draft = "b";
    draft.draft().config.render.bloom = 40u;
    expect(draft.changes() == 2u, "a part's change counts with the rest");
    draft.revert();
    expect(draft.changes() == 0u && mods.draft == "a", "and is undone with it");
    mods.draft = "b";
    expect(draft.apply(host) == Outcome::Applied && mods.live == "b" && mods.published == 1 && whole(host.folder() / "mods.ini") == "b",
           "applied alone");
    expect(still.published == 0 && !fs::exists(host.folder() / "still.ini"), "a part without a change is left alone");
    // Its file and the settings' are one write.
    mods.draft = "c";
    draft.draft().config.render.bloom = 40u;
    draft.set_write_hook([](std::size_t step) { return step != 4u; });
    expect(draft.apply(host) == Outcome::WriteFailed && mods.live == "b" && mods.refused == 1 && host.live().config.render.bloom == 100u &&
               whole(host.folder() / "mods.ini") == "b",
           "neither without the other");
    draft.set_write_hook({});
    mods.cannot = true;
    expect(draft.apply(host) == Outcome::WriteFailed && host.live().config.render.bloom == 100u && draft.changes() == 2u,
           "a part that cannot make its file stops the Apply");
    mods.cannot = false;
    expect(draft.apply(host) == Outcome::Applied && mods.live == "c" && host.live().config.render.bloom == 40u, "then both");
    // Undo while it is written.
    mods.draft = "d";
    expect(draft.prepare(host), "prepared");
    mods.draft = "e";
    draft.revert();
    (void)draft.write();
    expect(draft.finish(host) == Outcome::Applied && mods.live == "d" && mods.changes() == 0u, "Undo goes back to what is being written");
    // A mod's question answered by itself.
    mods.draft = "f";
    expect(SettingsTransaction::apply_alone(mods, host.folder()) && mods.live == "f" && whole(host.folder() / "mods.ini") == "f", "one answer alone");
    // A binding of a mod's action, and the session's own switches.
    draft.begin(host);
    draft.draft().mod_binds[0]["mod/jump"] = {};
    expect(draft.changes() == 0u, "an action that follows its default on both sides is no change");
    input::TargetBindings key{};
    key[0] = {input::SourceKind::Key, 'J'};
    draft.draft().mod_binds[0]["mod/jump"] = key;
    draft.draft().controls.tables[0].targets[3] = key;
    draft.draft().gpu_timing = true;
    draft.draft().reset_touch_places = true;
    expect(draft.changes() == 4u, "a mod's key, the game's key, the timing and the buttons' places: four changes");
    expect(draft.apply(host) == Outcome::Applied && draft.changes() == 0u && host.places_reset == 1u && host.live().gpu_timing,
           "applied, the places reset once");
    expect(draft.apply(host) == Outcome::Nothing && host.places_reset == 1u, "and not again");
    host.restart();
    expect(host.live().controls.tables[0].targets[3] == key, "the key is in the file");
}

// ---- A random player: rows changed, undone, applied, the window sized, the write failing; the files and what runs agree
// at every start.
void long_play(TestHost& host) {
    std::uint64_t seed = 0x6a09e667f3bcc909ull;
    const auto next = [&seed](std::size_t count) {
        seed ^= seed << 13u;
        seed ^= seed >> 7u;
        seed ^= seed << 17u;
        return static_cast<std::size_t>(seed % count);
    };
    const std::vector<Setting> all = every_setting();
    host.reset();
    SettingsTransaction draft;
    draft.begin(host);
    unsigned applied = 0u;
    for (int turn = 0; turn < 1500 && s_failures == 0; ++turn) {
        switch (next(12u)) {
        default: {
            const Setting& setting = all[next(all.size())];
            const std::vector<std::string> values = setting.what->values();
            (void)setting.what->read(setting.in(draft.draft()), values[next(values.size())]);
            break;
        }
        case 0: draft.revert(); break;
        case 1: draft.from_outside(host, [&](SettingsValues& v) { v.config.render.window_width = 640u + static_cast<unsigned>(next(2000u)); }); break;
        case 2:
        case 3: {
            const bool fails = next(4u) == 0u;
            if (fails) draft.set_write_hook([](std::size_t step) { return step != 2u; });
            host.settle(draft.draft());
            const SettingsValues wanted = draft.draft();
            const SettingsValues before = host.live();
            const unsigned changes = draft.changes();
            const Outcome outcome = draft.apply(host);
            draft.set_write_hook({});
            expect(outcome == (changes == 0u ? Outcome::Nothing : fails ? Outcome::WriteFailed : Outcome::Applied), "turn " + std::to_string(turn));
            if (draft.confirming()) {
                if (next(2u) == 0u) {
                    draft.keep(host);
                } else {
                    draft.go_back(host);
                }
            } else {
                expect(same_choices(host.live(), outcome == Outcome::Applied ? wanted : before),
                       "turn " + std::to_string(turn) + ": " + listed(changed_rows(host.live(), outcome == Outcome::Applied ? wanted : before)));
            }
            applied += outcome == Outcome::Applied ? 1u : 0u;
            host.save();
            const SettingsValues ran = host.live();
            host.restart();
            expect(same_choices(host.live(), ran), "turn " + std::to_string(turn) + ": the next start: " + listed(changed_rows(host.live(), ran)));
            draft.begin(host);
            break;
        }
        }
    }
    expect(applied > 100u, "the random player applied");
}

// ---- The rules: every look, upscaler, frame generation, denoiser and scale on every kind of device.
void rules() {
    using render::FrameGeneration;
    using render::Look;
    using render::RtDenoiser;
    using render::UpscalerChoice;
    std::uint64_t cases = 0u;
    for (unsigned device = 0; device < 1024u; ++device) {
        const auto offer = [device](unsigned bit) { return ((device >> bit) & 1u) != 0u ? kRuns : kNot; };
        Capabilities can = everything();
        can.enhanced = offer(0u);
        can.ray_traced = offer(1u);
        can.upscalers = {kRuns, offer(2u), offer(3u), offer(4u), offer(5u), offer(6u), offer(7u)};
        can.ray_reconstruction = offer(8u);
        can.dlss_frames = can.fsr_frames = offer(9u);
        for (unsigned combination = 0; combination < 3u * 8u * 3u * 3u; ++combination) {
            unsigned left = combination;
            const auto take = [&left](unsigned count) { return std::exchange(left, left / count) % count; };
            render::RenderConfig config;
            config.chosen.look = static_cast<Look>(take(3u));
            config.chosen.upscaler = static_cast<UpscalerChoice>(take(8u));
            config.chosen.frame_generation = static_cast<FrameGeneration>(take(3u));
            config.chosen.rt_denoiser = static_cast<RtDenoiser>(take(3u));
            for (const unsigned scale : {25u, 33u, 45u, 67u, 100u, 150u}) {
                ++cases;
                config.chosen.render_scale = scale;
                render::RenderConfig settled = config;
                const Normalized done = normalize(settled, can);
                render::RenderConfig again = settled;
                const bool once = !normalize(again, can).any() && again == settled;
                const unsigned runs = upscaler_run(settled, can);
                const Look look = look_run(settled, can);
                const render::GraphicsChoices& chosen = settled.chosen;
                const bool stands = !contradictions(chosen, runs).any() && can.upscalers[runs].runs &&
                                    !(runs == kEngineSgsr2 && look == Look::RayTraced) && (chosen.upscaler == UpscalerChoice::Off ? runs == 0u : chosen.render_scale <= 100u) &&
                                    !(look == Look::RayTraced && !can.ray_traced.runs) && !(look == Look::Enhanced && !can.enhanced.runs);
                // Nothing is changed without saying so, and what only this device lacks stays chosen.
                const bool kept = chosen.look == config.chosen.look && chosen.rt_denoiser == config.chosen.rt_denoiser &&
                                  (chosen.upscaler == config.chosen.upscaler) == !done.upscaler_auto &&
                                  (chosen.frame_generation == config.chosen.frame_generation) == !done.frames_off &&
                                  (chosen.render_scale == scale) == !done.scale_to_100;
                // A choice either runs or its row has a reason to show.
                const bool said = (chosen.frame_generation == FrameGeneration::Off || frames_need(settled, can) != nullptr ||
                                   (chosen.frame_generation == FrameGeneration::Dlss ? runs == kEngineDlss && can.dlss_frames.runs
                                                                                    : feeds_fsr_frames(runs) && can.fsr_frames.runs)) &&
                                  (chosen.rt_denoiser != RtDenoiser::RayReconstruction || denoiser_needs(settled, can) != nullptr ||
                                   (runs == kEngineDlss && can.ray_reconstruction.runs));
                if (!(once && stands && kept && said)) {
                    expect(false, "the rules: device " + std::to_string(device) + ", choices " + std::to_string(combination) + " at " +
                                      std::to_string(scale) + " %: " + (once ? "" : "not settled once; ") + (stands ? "" : "a contradiction left; ") +
                                      (kept ? "" : "changed without saying; ") + (said ? "" : "neither runs nor says why"));
                    if (s_failures > 20) return;
                }
            }
        }
    }
    std::printf("settings transaction: %llu combinations of graphics choices\n", static_cast<unsigned long long>(cases));
}

// ---- The pages: every setting of a page is changed by one of its rows, and every row that changes one is one change.
class Display final : public DisplayPageHost {
public:
    DisplayPageState query(const render::RenderConfig& render) const override {
        DisplayPageState state;
        state.monitors = {{"", "Automatic"}, {"one", "One"}, {"two", "Two"}};
        for (std::size_t i = 0; i < state.monitors.size(); ++i) {
            if (state.monitors[i].id == render.monitor.data()) state.current_monitor = i;
        }
        state.output_size = {1280u, 720u};
        state.window_sizes = {{640u, 480u}, {854u, 480u}, {1280u, 720u}, {1920u, 1080u}};
        state.frame_rates.refresh_hz = 240u;
        state.fast_offered = state.hdr_offered = state.hdr_display_on = state.ten_bit_offered = true;
        return state;
    }
    void changed(DisplayChange, render::RenderConfig&) const override {}
};
class Graphics final : public GraphicsPageHost {
public:
    GraphicsPageState query(const render::RenderConfig&) const override {
        GraphicsPageState state{.can = everything(), .upscalers = {0u, 1u, 2u, 3u, 4u, 5u}, .output_size = {1920u, 1080u}};
        state.dlss_supported = state.dlss_installed = state.xess_supported = state.xess_installed = true;
        state.curved_surfaces_offered = state.dynamic_resolution_offered = true;
        state.frame_rates.refresh_hz = 240u;
        state.frame_rates.generated_offered = state.frame_rates.generated_supported = state.frame_rates.fsr_generation_offered = true;
        return state;
    }
    void open_folder(GraphicsFolder) const override {}
};
class General final : public GeneralPageHost {
public:
    GeneralPageState query(const galaxy::RuntimeSettings& runtime) const override {
        GeneralPageState state;
        state.story_languages = {"English", "French"};
        state.saved_language = runtime.language;
        state.column = state.saved_column = runtime.language.empty() ? std::string_view("UsEnglish") : galaxy::host_text_column(runtime.language, "US");
        state.focus_loss_offered = state.discord_offered = true;
        return state;
    }
    void act(GeneralPageAction) const override {}
    void step_import_target(unsigned, int) const override {}
};

// The rows of settings_keys.inc for `page` that `reached` has not.
void all_reached(Page page, const std::set<std::string>& reached, std::initializer_list<std::string_view> elsewhere = {}) {
    for (const Setting& setting : every_setting()) {
        if (setting.what->page != page || reached.contains(setting.row())) continue;
        if (std::find(elsewhere.begin(), elsewhere.end(), setting.what->row) != elsewhere.end()) continue;
        expect(false, "no row of the page changes " + setting.row() + " (" + setting.name() + ")");
    }
}

using Rows = std::function<std::vector<SettingsRow>(SettingsValues&)>;

// Every row of the page each of `starts` shows, stepped both ways and its buttons pressed: at most the rows it says, each
// counted, and the draft applied is the draft shown.
void page_rows(const char* page, const std::vector<SettingsValues>& starts, const Rows& rows, std::set<std::string>& reached) {
    for (const SettingsValues& start : starts) {
        SettingsValues shown = start;
        const std::vector<SettingsRow> first = rows(shown);
        for (std::size_t at = 0; at < first.size(); ++at) {
            const int moves = first[at].press ? static_cast<int>(first[at].buttons.size()) : 2;
            for (int move = 0; move < moves; ++move) {
                SettingsValues draft = start;
                std::vector<SettingsRow> now = rows(draft);
                if (first[at].press) {
                    now[at].press(draft.config.render, static_cast<unsigned>(move));
                } else if (now[at].change) {
                    now[at].change(draft.config.render, move == 0 ? 1 : -1);
                }
                const std::vector<std::string> changed = changed_rows(draft, start);
                for (const std::string& row : changed) reached.insert(row);
                SettingsValues applied = start;
                take_changed_rows(applied, draft, start);
                render::derive_engine_fields(draft.config.render, render::auto_upscaler());
                expect(same_choices(applied, draft) && applied.config.render == draft.config.render && applied.runtime == draft.runtime,
                       std::string(page) + ", " + first[at].label + ": Apply takes what the page shows");
                // What the row shows moved: then a setting did.
                std::vector<SettingsRow> after = rows(draft);
                const auto text = [](const std::vector<SettingsRow>& list) {
                    std::string all;
                    for (const SettingsRow& row : list) all += row.label + "=" + row.value + ";";
                    return all;
                };
                if (text(after) != text(first)) {
                    expect(!changed.empty(), std::string(page) + ", " + first[at].label + ": changes the page but is no change to apply");
                }
            }
        }
    }
}

void pages() {
    render::set_ray_tracing_offered(true);
    render::set_dynamic_resolution_offered(true);
    render::set_curved_surfaces_offered(true);
    const auto settle = [](SettingsValues values) {
        render::derive_engine_fields(values.config.render, render::auto_upscaler());
        return values;
    };
    {
        std::vector<SettingsValues> starts;
        SettingsValues base;
        base.config.render.display_mode = render::kDisplayWindowed;
        starts.push_back(settle(base));
        base.config.render.hdr = true;
        starts.push_back(settle(base));
        base.config.render.display_mode = render::kDisplayBorderless;
        starts.push_back(settle(base));
        const Display host;
        std::set<std::string> reached;
        page_rows("DISPLAY", starts, [&host](SettingsValues& v) {
            std::vector<SettingsRow> rows = display_page(v.config.render, host);
            for (SettingsRow& row : hud_rows(v.runtime, v.runtime)) rows.push_back(std::move(row));
            return rows;
        }, reached);
        // The calibration's own screen sets these two (hdr_calibration_tests.cpp).
        all_reached(Page::Display, reached, {"HdrPeak", "HdrBlack"});
    }
    {
        std::vector<SettingsValues> starts;
        for (const render::Look look : {render::Look::Original, render::Look::Enhanced, render::Look::RayTraced}) {
            for (const render::UpscalerChoice upscaler : {render::UpscalerChoice::Off, render::UpscalerChoice::Dlss, render::UpscalerChoice::Fsr3}) {
                SettingsValues base;
                base.config.render.chosen.look = look;
                base.config.render.chosen.upscaler = upscaler;
                base.config.render.aa_mode = 1u;
                base.config.render.max_fps = 120.0f;
                starts.push_back(settle(base));
                base.config.render.internal_height = 720u;
                base.config.render.texture_packs = false;
                base.config.render.ambient_occlusion = true;
                starts.push_back(settle(base));
            }
        }
        const Graphics host;
        std::set<std::string> reached;
        page_rows("GRAPHICS", starts, [&host](SettingsValues& v) { return graphics_page(v.config.render, host); }, reached);
        all_reached(Page::Graphics, reached);
    }
    {
        const General host;
        std::set<std::string> reached;
        SettingsValues base;
        page_rows("GENERAL", {base}, [&host](SettingsValues& v) { return general_page(v.runtime, v.runtime, host); }, reached);
        all_reached(Page::General, reached, {"ScreenshotKey"});  // set by the key pressed (screenshot_tests.cpp)
    }
    {
        // With a colour filter on the page has its strength too; values off their ends move both ways.
        std::set<std::string> reached;
        SettingsValues base;
        SettingsValues other;
        other.runtime.access.colour_filter = galaxy::ColourFilter::Deuteranopia;
        other.runtime.access.colour_strength = 50u;
        other.runtime.access.screen_shake = 0u;
        page_rows("ACCESSIBILITY", {base, other}, [](SettingsValues& v) { return access_page(v.runtime, v.runtime); }, reached);
        all_reached(Page::Accessibility, reached);
    }
    {
        // SYSTEM: its views change the draft through the menu's calls; here each call is the setting it stands for.
        render::RenderFeatureCaps caps{};
        std::set<std::string> reached;
        SettingsValues base;
        const auto rows = [&caps](SettingsValues& v) {
            GpuPickerView gpus;
            gpus.choices = {render::GpuChoice{}, render::GpuChoice{}};
            gpus.choices[0].identity = "10de:0001:00000000";
            gpus.choices[0].name = "One";
            gpus.choices[1].identity = "10de:0002:00000000";
            gpus.choices[1].name = "Two";
            gpus.next = v.config.start.gpu.data();
            gpus.choose = [&v](const std::string& id) {
                v.config.start.gpu.fill('\0');
                std::copy_n(id.begin(), std::min(id.size(), v.config.start.gpu.size() - 1u), v.config.start.gpu.begin());
            };
            UpdatesView updates;
            updates.check_at_start = v.update.check_at_start;
            updates.toggle = [&v] { v.update.check_at_start = !v.update.check_at_start; };
            RendererPickerView renderers;
            renderers.checked = true;
            for (const render::RendererKind kind : render::kRendererPreference) renderers.card.set(kind, render::RendererRefusal::kNone);
            renderers.next = static_cast<render::RendererKind>(v.config.start.renderer);
            renderers.choose = [&v](render::RendererKind kind) { v.config.start.renderer = static_cast<unsigned>(kind); };
            const CaptureView capture{v.runtime.capture_while_hidden,
                                      [&v] { v.runtime.capture_while_hidden = !v.runtime.capture_while_hidden; }};
            return system_page(caps, "POST: SMAA", nullptr, nullptr, &gpus, &updates, nullptr, &renderers, &capture);
        };
        page_rows("SYSTEM", {base}, rows, reached);
        all_reached(Page::System, reached);
    }
    {
        // CONTROLS: the rows of each kind of controller, over what each changes.
        std::set<std::string> reached;
        for (std::size_t s = 0; s < input::kControlSchemeCount; ++s) {
            const auto scheme = static_cast<input::ControlScheme>(s);
            const ControlsSensors have = with_device_motion(scheme, {input::scheme_has_motion(scheme), input::scheme_has_motion(scheme), input::scheme_has_touch(scheme), input::scheme_has_motion(scheme), true, true});
            for (const bool pointers : {false, true}) {
                SettingsValues start;
                start.controls = input::default_controls_config();
                start.controls.tuning[s].gyro_pointer = start.controls.tuning[s].touch_pointer = pointers;
                for (const ControlsRow row : controls_tail_rows(scheme, start.controls.tuning[s], have)) {
                    if (row == ControlsRow::Reset || row == ControlsRow::DeviceMotion) continue;
                    unsigned moved = 0u;
                    for (const int delta : {1, -1}) {
                        SettingsValues draft = start;
                        expect(change_tuning(row, draft.controls.tuning[s], have, delta), "a row of a controller changes its tuning");
                        const std::vector<std::string> changed = changed_rows(draft, start);
                        expect(changed.size() <= 1u, "one row of CONTROLS is one change: " + listed(changed));
                        for (const std::string& one : changed) reached.insert(one);
                        moved += changed.empty() ? 0u : 1u;
                    }
                    expect(moved != 0u, "a row of CONTROLS that changes nothing, scheme " + std::to_string(s));
                }
            }
        }
        for (const ControlsRow row : {ControlsRow::TouchSize, ControlsRow::TouchOpacity, ControlsRow::TouchVibration}) {
            SettingsValues start;
            SettingsValues draft;
            expect(change_touch(row, draft.touch, 1), "a row of the phone's controls");
            for (const std::string& one : changed_rows(draft, start)) reached.insert(one);
        }
        // The phone's motion rows, with every one of them on the page.
        for (const ControlsRow row : phone_motion_rows(
                 [] { galaxy::RuntimeSettings on; on.phone_gyro_pointer = true; return on; }(), true, true)) {
            if (row == ControlsRow::PhoneRecentre) continue;  // a button: it changes no setting
            unsigned moved = 0u;
            for (const int delta : {1, -1}) {
                SettingsValues start;
                start.runtime.phone_gyro_pointer = true;
                start.runtime.phone_gyro_sensitivity = 1.0f;
                SettingsValues draft = start;
                expect(change_phone_motion(row, draft.runtime, delta), "a row of the phone's motion");
                const std::vector<std::string> changed = changed_rows(draft, start);
                expect(changed.size() <= 1u, "one row of CONTROLS is one change: " + listed(changed));
                for (const std::string& one : changed) reached.insert(one);
                moved += changed.empty() ? 0u : 1u;
            }
            expect(moved != 0u, "a phone's motion row that changes nothing");
        }
        all_reached(Page::Controls, reached, {"InputMode", "CoStar", "DeviceMotion"});  // the menu's own rows, below
    }
}

// ---- The menu itself, over the same files: its rows reach the settings, and Apply writes them.
void the_menu(const fs::path& folder) {
    using render::NativeSettingsInput;
    const auto send = [](NativeSettingsInput in, int arg) { render::native_settings_input(in, arg); };
    const auto view = [] { return render::native_settings_view(); };
    {
        galaxy::RuntimeSettings lent = galaxy::get_runtime_settings();
        lent.device_motion = galaxy::DeviceMotionUse::On;
        galaxy::set_runtime_settings(lent);
    }
    send(NativeSettingsInput::Open, 0);
    const render::NativeSettingsView opened = view();
    expect(opened.open, "the menu opens");
    const auto page_of = [&opened](const char* name) {
        const auto found = std::find(opened.pages.begin(), opened.pages.end(), name);
        return found != opened.pages.end() ? static_cast<int>(found - opened.pages.begin()) : -1;
    };
    const auto changed = [] { return changed_rows(menu_settings().draft(), menu_settings().base()); };
    std::set<std::string> audio;
    std::set<std::string> controls;
    for (const char* name : {"AUDIO", "CONTROLS"}) {
        const int page = page_of(name);
        expect(page >= 0, std::string("the page ") + name);
        if (page < 0) continue;
        std::set<std::string>& reached = std::string_view(name) == "AUDIO" ? audio : controls;
        send(NativeSettingsInput::SelectPage, page);
        const std::size_t count = view().rows.size();
        for (std::size_t row = 0; row < count; ++row) {
            if (!view().rows[row].changes) continue;
            // A binding's row waits for a key: not a step of a setting.
            if (view().rows[row].inputs) continue;
            for (const int delta : {1, -1}) {
                send(NativeSettingsInput::SelectRow, static_cast<int>(row));
                send(NativeSettingsInput::Change, delta);
                const std::vector<std::string> now = changed();
                expect(now.size() <= 1u, std::string(name) + ": one row is one change: " + listed(now));
                reached.insert(now.begin(), now.end());
                send(NativeSettingsInput::Revert, 0);
                expect(changed().empty(), std::string(name) + ": undone");
            }
        }
    }
    all_reached(Page::Audio, audio);
    expect(controls.contains("Controls/InputMode") && controls.contains("Controls/CoStar"), "CONTROLS: the input mode and Co-Star: " +
                                                                                               listed({controls.begin(), controls.end()}));
    // A controller's "Reset to defaults" turns device motion off again, the one value of every controller's page.
    send(NativeSettingsInput::SelectPage, page_of("CONTROLS"));
    {
        const auto rows = view().rows;
        const auto reset = std::find_if(rows.begin(), rows.end(), [](const auto& row) { return row.value == "RESET"; });
        expect(reset != rows.end(), "CONTROLS has a reset row");
        if (reset != rows.end()) {
            send(NativeSettingsInput::SelectRow, static_cast<int>(reset - rows.begin()));
            send(NativeSettingsInput::Change, 1);
            expect(menu_settings().draft().runtime.device_motion == galaxy::DeviceMotionUse::Auto, "the reset puts device motion back to Auto");
            send(NativeSettingsInput::Revert, 0);
        }
    }
    // Apply: the key, the write on its thread, the files, what runs.
    send(NativeSettingsInput::SelectPage, page_of("AUDIO"));
    send(NativeSettingsInput::SelectRow, 1);
    send(NativeSettingsInput::Change, -1);
    const float wanted = menu_settings().draft().runtime.audio.music;
    expect(view().pending && wanted != galaxy::get_runtime_settings().audio.music, "the music's volume waits for Apply");
    send(NativeSettingsInput::Apply, 0);
    for (int tries = 0; tries < 500 && view().pending; ++tries) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    expect(!view().pending && galaxy::get_runtime_settings().audio.music == wanted, "applied");
    const auto line = [&folder](const std::string& key) {
        const std::string text = whole(folder / "runtime_settings.ini");
        const std::size_t at = text.find(key + "=");
        return at == std::string::npos ? std::string() : text.substr(at, text.find('\n', at) - at);
    };
    expect(line("audio_music_gain") == "audio_music_gain=" + galaxy::settings::detail::write_number(wanted),
           "and in the file: " + line("audio_music_gain"));
    expect(!fs::exists(folder / galaxy::settings::kJournalName), "the write is complete");
    // Closed without Apply: nothing changed.
    send(NativeSettingsInput::SelectRow, 1);
    send(NativeSettingsInput::Change, -1);
    send(NativeSettingsInput::Close, 0);
    expect(view().open && changed().size() == 1u, "closing with a change left asks about it first");
    send(NativeSettingsInput::Revert, 0);  // Discard
    if (view().open) send(NativeSettingsInput::Close, 0);
    expect(!view().open, "then the menu closes");
    expect(galaxy::get_runtime_settings().audio.music == wanted && changed().empty(), "a change never applied is gone with the menu");
    galaxy::ui::finish_settings_threads(5000);
}

// ---- The readable list, runtime/src/ui/settings_table.tsv: made from the same declarations, with what only the program
// knows of a setting (its type, its values and its default).

const char* const kTableHead =
    "# Every setting of Nebula, made from runtime/include/galaxy/ui/settings_keys.inc by\n"
    "#     galaxy_settings_transaction_tests --table runtime/src/ui/settings_table.tsv\n"
    "# Do not edit it by hand: the test refuses a table that is not its own, and so does tools/settings_table.py --check.\n"
    "#\n"
    "# key       the key in its file; tune.*.<name> is one per control scheme, bind.*.* every binding\n"
    "# file      config (config.ini), runtime (runtime_settings.ini), touch (the phone's on-screen controls), update (the\n"
    "#           update check's file)\n"
    "# field     the member that holds it; for an old key, the key it is read into now\n"
    "# type      bool, int, float, enum, set, text, state (written by the game for itself), old (a key of 2.0.0)\n"
    "# values    what the menu offers: names, the allowed numbers, or lo..hi/step (0; first: 0 is automatic)\n"
    "# default   the value without a line in the file; scheme: each control scheme has its own\n"
    "# page row  where it is changed; the settings of one row are one change\n"
    "# scope     when a change takes effect: now; confirm, kept when the player says so; rebuild, the device is made again;\n"
    "#           next start; restart, offered by the menu\n"
    "# android game macos    y offered, n missing, s shown only, - not there\n"
    "# capability            when it is offered, or what an old key loads as\n"
    "key\tfile\tfield\ttype\tvalues\tdefault\tpage\trow\tscope\tandroid\tgame\tmacos\tcapability\tlabel\n";

std::string table_text() {
    const render::ConfigFile config = [] {
        render::ConfigFile file;
#if defined(__APPLE__)
        file.render.chosen.present_mode = render::PresentMode::Immediate;  // the table has the other systems' (its row says so)
#endif
        return file;
    }();
    const galaxy::RuntimeSettings runtime;
    const TouchChoices touch;
    const UpdateChoices update;
    std::string text = kTableHead;
    const auto line = [&text](std::initializer_list<std::string> cells) {
        std::size_t at = 0u;
        for (const std::string& cell : cells) text += (at++ == 0u ? "" : "\t") + (cell.empty() ? std::string("-") : cell);
        text += '\n';
    };
    const auto seen_at = [](const char* seen, std::size_t i) { return std::string(1u, seen[i]); };
    const auto setting = [&](std::span<const Descriptor> list, std::string_view id, const char* file, const std::string& before,
                             const void* owner) {
        const auto at = std::find_if(list.begin(), list.end(), [id](const Descriptor& d) { return d.id == id; });
        if (!expect(at != list.end(), std::string(id) + " is a setting of its store")) return;
        line({before + at->key, file, at->path, at->type, at->domain(), owner != nullptr ? at->write(owner) : "scheme",
              galaxy::settings::kPageNames[static_cast<std::size_t>(at->page)], std::string_view(at->row) == "None" ? "-" : at->row,
              galaxy::settings::kScopeNames[static_cast<std::size_t>(at->scope)], seen_at(at->seen, 0u), seen_at(at->seen, 1u),
              seen_at(at->seen, 2u), at->offered, at->label});
    };
    const auto store = [](Store s) { return galaxy::settings::kStoreNames[static_cast<std::size_t>(s)]; };
#define SETTING_CONFIG(id_, ...) setting(render::config_descriptors(), #id_, "config", "", &config);
#define SETTING_RUNTIME(id_, ...) setting(galaxy::runtime_descriptors(), #id_, "runtime", "", &runtime);
#define SETTING_TUNE(id_, ...) setting(tune_descriptors(), #id_, "runtime", "tune.*.", nullptr);
#define SETTING_TOUCH(id_, ...) setting(touch_descriptors(), #id_, "touch", "", &touch);
#define SETTING_UPDATE(id_, ...) setting(update_descriptors(), #id_, "update", "", &update);
#define SETTING_OLD(store_, key_, now_, values_, why_) \
    line({key_, store(Store::store_), now_, "old", values_, "-", "-", "-", "-", "-", "-", "-", why_, "-"});
#define SETTING_LINE(store_, key_, type_, values_, page_, seen_, label_, what_)                                                \
    line({key_, store(Store::store_), "-", type_, values_, "-", galaxy::settings::kPageNames[static_cast<std::size_t>(Page::page_)], \
          "-", "-", seen_at(seen_, 0u), seen_at(seen_, 1u), seen_at(seen_, 2u), what_, label_});
#include "galaxy/ui/settings_keys.inc"
    return text;
}

void the_table() {
    std::string found = whole(SETTINGS_TABLE);
    std::erase(found, '\r');
    const std::string wanted = table_text();
    if (found == wanted) return;
    const auto at = static_cast<std::size_t>(std::mismatch(found.begin(), found.end(), wanted.begin(), wanted.end()).second - wanted.begin());
    const std::size_t first = at == 0u ? 0u : wanted.rfind('\n', at - 1u) + 1u;
    expect(false, "settings_table.tsv is not this list's: write it with --table; first different line: " +
                      wanted.substr(first, wanted.find('\n', at) - first));
}

}  // namespace

unsigned number(std::string_view text) {
    return static_cast<unsigned>(std::strtoul(std::string(text).c_str(), nullptr, 10));
}

// Whether the registered parts are everything, each once: rest, and parts 1 to N of each walk.
bool the_parts(const std::vector<std::string_view>& list) {
    unsigned rest = 0u;
    std::map<std::string_view, std::pair<unsigned, std::multiset<unsigned>>> walks;
    for (std::size_t i = 0; i < list.size(); ++i) {
        if (list[i] == "rest") {
            ++rest;
            continue;
        }
        if ((list[i] != "values" && list[i] != "pairs") || i + 2u >= list.size()) return expect(false, "a part is rest, values K N or pairs K N");
        auto& [of, seen] = walks[list[i]];
        const unsigned at = number(list[i + 1u]), count = number(list[i + 2u]);
        expect(of == 0u || of == count, std::string(list[i]) + " is split one way");
        of = count;
        seen.insert(at);
        i += 2u;
    }
    expect(rest == 1u, "the rest is run once");
    for (const std::string_view walk : {std::string_view("values"), std::string_view("pairs")}) {
        const auto& [of, seen] = walks[walk];
        bool each = of != 0u && seen.size() == of;
        for (unsigned at = 1u; at <= of; ++at) each = each && seen.count(at) == 1u;
        expect(each, std::string(walk) + ": every part of it is run once");
    }
    return s_failures == 0;
}

int main(int count, char** arguments) {
    if (count == 3 && std::string_view(arguments[1]) == "--table") {
        std::ofstream(arguments[2], std::ios::binary) << table_text();
        return s_failures == 0 ? 0 : 1;
    }
    const std::vector<std::string_view> args(arguments + 1, arguments + count);
    if (!args.empty() && args.front() == "parts") return the_parts({args.begin() + 1, args.end()}) ? 0 : 1;
    const bool all = args.empty();
    const bool rest = all || (args.size() == 1u && args.front() == "rest");
    Share share;
    const bool values = args.size() == 3u && args[0] == "values";
    const bool pairs = args.size() == 3u && args[0] == "pairs";
    if (values || pairs) {
        const unsigned at = number(args[1]);
        share.of = number(args[2]);
        if (at == 0u || at > share.of) {
            std::fprintf(stderr, "settings transaction tests: no part %u of %u\n", at, share.of);
            return 2;
        }
        share.at = at - 1u;
    } else if (!rest) {
        std::fprintf(stderr, "settings transaction tests: rest, values K N, pairs K N or parts LIST\n");
        return 2;
    }
    const auto start = std::chrono::steady_clock::now();
    const auto took = [&start](const char* what) {
        std::printf("settings transaction: %-22s %6.2f s\n", what, std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
    };
    if (rest) {
        the_table();
        rules();
        took("rules");
        pages();
        took("pages");
    }
    {
        TestHost host(galaxy::test_temp_path("galaxy_settings_transaction"));
        if (all || values) {
            every_value(host, share);
            took("every value");
        }
        if (all || pairs) {
            every_pair(host, share);
            took("every pair");
        }
        if (rest) {
            write_failures(host);
            rebuild_failures(host);
            confirm(host);
            input_mode(host);
            display_given_up_while_written(host);
            from_outside(host);
            during_a_write(host);
            parts(host);
            long_play(host);
            took("one Apply");
            host.reset();
            the_menu(host.folder());
            took("the menu");
        }
    }
    if (s_failures != 0) {
        std::fprintf(stderr, "settings transaction tests FAILED (%d)\n", s_failures);
        return 1;
    }
    std::puts("settings transaction tests passed");
    return 0;
}
