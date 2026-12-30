// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#include "galaxy/ui/settings_transaction.h"

#include <algorithm>
#include <cassert>
#include <type_traits>
#include <utility>

namespace galaxy::ui {
namespace {

using namespace galaxy::settings;

constexpr const char* kMotionShakeNames[] = {"off", "remote", "nunchuk"};
constexpr const char* kMouseShakeNames[] = {"off", "low", "medium", "high"};

#define SETTING_OF(Owner, store_, id_, member_, key_, codec_, page_, row_, scope_, seen_, label_, offered_)                   \
    Descriptor{#id_, Store::store_, #member_, key_, Page::page_, #row_, Scope::scope_, seen_, label_, offered_,               \
               (codec_).kind(),                                                                                                \
               [](void* o, std::string_view text) { return (codec_).read(text, static_cast<Owner*>(o)->member_); },            \
               [](const void* o) { return (codec_).write(static_cast<const Owner*>(o)->member_); },                            \
               [](void* o) { (codec_).clamp(static_cast<Owner*>(o)->member_); },                                               \
               [](const void* a, const void* b) {                                                                              \
                   return static_cast<const Owner*>(a)->member_ == static_cast<const Owner*>(b)->member_;                      \
               },                                                                                                              \
               [](void* to, const void* from) {                                                                                \
                   static_cast<Owner*>(to)->member_ = static_cast<const Owner*>(from)->member_;                                \
               },                                                                                                              \
               [] { return (codec_).values(); }, [] { return (codec_).domain(); }},

constexpr Descriptor kTune[] = {
#define SETTING_TUNE(id_, member_, key_, codec_, page_, row_, scope_, seen_, label_, offered_) \
    SETTING_OF(input::SchemeTuning, Controls, id_, member_, key_, codec_, page_, row_, scope_, seen_, label_, offered_)
#include "galaxy/ui/settings_keys.inc"
};
constexpr Descriptor kTouch[] = {
#define SETTING_TOUCH(id_, member_, key_, codec_, page_, row_, scope_, seen_, label_, offered_) \
    SETTING_OF(TouchChoices, Touch, id_, member_, key_, codec_, page_, row_, scope_, seen_, label_, offered_)
#include "galaxy/ui/settings_keys.inc"
};
constexpr Descriptor kUpdate[] = {
#define SETTING_UPDATE(id_, member_, key_, codec_, page_, row_, scope_, seen_, label_, offered_) \
    SETTING_OF(UpdateChoices, Update, id_, member_, key_, codec_, page_, row_, scope_, seen_, label_, offered_)
#include "galaxy/ui/settings_keys.inc"
};
#undef SETTING_OF

constexpr auto kTuneMembers = std::to_array<std::string_view>({
#define SETTING_TUNE(id_, member_, ...) #member_,
#include "galaxy/ui/settings_keys.inc"
});
constexpr auto kTouchMembers = std::to_array<std::string_view>({
#define SETTING_TOUCH(id_, member_, ...) #member_,
#include "galaxy/ui/settings_keys.inc"
});
constexpr auto kUpdateMembers = std::to_array<std::string_view>({
#define SETTING_UPDATE(id_, member_, ...) #member_,
#include "galaxy/ui/settings_keys.inc"
});
static_assert(named_members(kTuneMembers, "") == member_count<input::SchemeTuning>(),
              "input::SchemeTuning has a member with no SETTING_TUNE");
static_assert(named_members(kTouchMembers, "") == member_count<TouchChoices>(),
              "TouchChoices has a member with no SETTING_TOUCH");
static_assert(named_members(kUpdateMembers, "") == member_count<UpdateChoices>(),
              "UpdateChoices has a member with no SETTING_UPDATE");

// One store's part of the values, and its descriptors. `V` is SettingsValues, const or not.
template <class V, class Visit>
void each_owner(V& values, Visit&& visit) {
    visit(render::config_descriptors(), &values.config);
    visit(runtime_descriptors(), &values.runtime);
    for (input::SchemeTuning const& tuning : values.controls.tuning) {
        visit(tune_descriptors(), const_cast<std::conditional_t<std::is_const_v<V>, const input::SchemeTuning*,
                                                                input::SchemeTuning*>>(&tuning));
    }
    visit(touch_descriptors(), &values.touch);
    visit(update_descriptors(), &values.update);
}

struct Owner {
    std::span<const Descriptor> settings;
    const void* values;
};

std::vector<Owner> owners(const SettingsValues& values) {
    std::vector<Owner> out;
    each_owner(values, [&out](std::span<const Descriptor> settings, const auto* owner) { out.push_back({settings, owner}); });
    return out;
}

// The menu row a setting belongs to. One that is on no page is a row of its own.
std::string row_of(const Descriptor& setting) {
    if (setting.page == Page::None) return std::string(kStoreNames[static_cast<std::size_t>(setting.store)]) + "/" + setting.key;
    return std::string(kPageNames[static_cast<std::size_t>(setting.page)]) + "/" + setting.row;
}

// What the game writes of itself, no choice of the player's.
bool state_key(const Descriptor& setting) { return std::string_view(setting.id) == "OutputLines"; }

std::string bind_row(std::size_t scheme, std::size_t target) {
    return std::string("bind.") + input::control_scheme_id(static_cast<input::ControlScheme>(scheme)) + "." +
           input::game_input_id(static_cast<input::GameInput>(target));
}

std::string mod_bind_row(std::size_t scheme, const std::string& action) {
    return std::string("modbind.") + input::control_scheme_id(static_cast<input::ControlScheme>(scheme)) + "." + action;
}

bool contains(const std::vector<std::string>& rows, const std::string& row) {
    return std::find(rows.begin(), rows.end(), row) != rows.end();
}

// An action the draft holds and the base does not (or the other way round) follows its default there.
const input::TargetBindings& binding_of(const std::map<std::string, input::TargetBindings>& binds, const std::string& action) {
    static const input::TargetBindings none{};
    const auto it = binds.find(action);
    return it != binds.end() ? it->second : none;
}

// The rows of scope `scope` (any when empty) from `from` over `into`, those `wanted` names.
template <class Wanted>
void take_rows(SettingsValues& into, const SettingsValues& from, Wanted&& wanted) {
    const std::vector<Owner> source = owners(from);
    std::size_t at = 0u;
    each_owner(into, [&](std::span<const Descriptor> settings, auto* owner) {
        for (const Descriptor& setting : settings) {
            if (wanted(setting)) setting.copy(owner, source[at].values);
        }
        ++at;
    });
}

// Whether a setting of `scope` differs.
bool scope_differs(const SettingsValues& a, const SettingsValues& b, Scope scope) {
    const std::vector<Owner> of_a = owners(a);
    const std::vector<Owner> of_b = owners(b);
    for (std::size_t i = 0; i < of_a.size(); ++i) {
        for (const Descriptor& setting : of_a[i].settings) {
            if (setting.scope == scope && !setting.same(of_a[i].values, of_b[i].values)) return true;
        }
    }
    return false;
}

}  // namespace

std::span<const Descriptor> tune_descriptors() { return kTune; }
std::span<const Descriptor> touch_descriptors() { return kTouch; }
std::span<const Descriptor> update_descriptors() { return kUpdate; }

bool setting_differs(const SettingsValues& a, const SettingsValues& b, std::string_view id) {
    const std::vector<Owner> of_a = owners(a);
    const std::vector<Owner> of_b = owners(b);
    for (std::size_t i = 0; i < of_a.size(); ++i) {
        for (const Descriptor& setting : of_a[i].settings) {
            if (setting.id == id) return !setting.same(of_a[i].values, of_b[i].values);
        }
    }
    assert(false && "no such setting");
    return true;
}

std::vector<std::string> changed_rows(const SettingsValues& a, const SettingsValues& b) {
    std::vector<std::string> rows;
    const auto add = [&rows](std::string row) {
        if (!contains(rows, row)) rows.push_back(std::move(row));
    };
    const std::vector<Owner> of_a = owners(a);
    const std::vector<Owner> of_b = owners(b);
    for (std::size_t i = 0; i < of_a.size(); ++i) {
        for (const Descriptor& setting : of_a[i].settings) {
            if (!state_key(setting) && !setting.same(of_a[i].values, of_b[i].values)) add(row_of(setting));
        }
    }
    for (std::size_t s = 0; s < input::kControlSchemeCount; ++s) {
        for (std::size_t t = 0; t < input::kGameInputCount; ++t) {
            if (a.controls.tables[s].targets[t] != b.controls.tables[s].targets[t]) add(bind_row(s, t));
        }
        for (const ModBinds* binds : {&a.mod_binds, &b.mod_binds}) {
            for (const auto& [action, sources] : (*binds)[s]) {
                if (binding_of(a.mod_binds[s], action) != binding_of(b.mod_binds[s], action)) add(mod_bind_row(s, action));
            }
        }
    }
    if (a.gpu_timing != b.gpu_timing) add("System/GpuTiming");
    if (a.reset_touch_places != b.reset_touch_places) add("Controls/TouchPlaces");
    return rows;
}

void take_changed_rows(SettingsValues& into, const SettingsValues& draft, const SettingsValues& base) {
    const std::vector<std::string> rows = changed_rows(draft, base);
    take_rows(into, draft, [&rows](const Descriptor& setting) { return !state_key(setting) && contains(rows, row_of(setting)); });
    for (std::size_t s = 0; s < input::kControlSchemeCount; ++s) {
        for (std::size_t t = 0; t < input::kGameInputCount; ++t) {
            if (contains(rows, bind_row(s, t))) into.controls.tables[s].targets[t] = draft.controls.tables[s].targets[t];
        }
        for (const ModBinds* binds : {&draft.mod_binds, &base.mod_binds}) {
            for (const auto& [action, sources] : (*binds)[s]) {
                if (contains(rows, mod_bind_row(s, action))) into.mod_binds[s][action] = binding_of(draft.mod_binds[s], action);
            }
        }
    }
    if (draft.gpu_timing != base.gpu_timing) into.gpu_timing = draft.gpu_timing;
    if (draft.reset_touch_places != base.reset_touch_places) into.reset_touch_places = draft.reset_touch_places;
    render::derive_engine_fields(into.config.render, render::auto_upscaler());
}

void SettingsTransaction::begin(const SettingsHost& host) {
    if (step() != Step::Idle) return revert();  // what is being written is what runs next
    base_ = host.live();
    draft_ = base_;
}

unsigned SettingsTransaction::changes() const {
    unsigned changes = static_cast<unsigned>(changed_rows(draft_, base_).size());
    for (const SettingsPart* part : parts_) changes += part->changes();
    return changes;
}

void SettingsTransaction::revert() {
    if (step() != Step::Idle) {
        // What is being written goes on: the draft goes back to that.
        dropped_ = true;
        mark_ = next_;
        mark_.reset_touch_places = false;
        base_ = mark_;
    }
    draft_ = base_;
    for (SettingsPart* part : parts_) part->revert();
}

void SettingsTransaction::rebase(const SettingsHost& host) {
    SettingsValues live = host.live();
    SettingsValues draft = live;
    take_changed_rows(draft, draft_, base_);
    if (step() != Step::Idle) take_changed_rows(mark_, live, base_);  // no change of the player's
    base_ = std::move(live);
    draft_ = std::move(draft);
}

void SettingsTransaction::from_outside(SettingsHost& host, const std::function<void(SettingsValues&)>& change) {
    SettingsValues next = host.live();
    SettingsValues changed = next;
    change(changed);
    const auto confirm = [](const Descriptor& setting) { return setting.scope == Scope::Confirm; };
    take_rows(next, changed, confirm);
    const CommitToken token;
    host.publish(next, token);
    rebase(host);
}

std::vector<StagedFile> SettingsTransaction::staged(const SettingsHost& host, const SettingsValues& next) const {
    SettingsValues kept = next;
    if (before_confirm_) {
        take_rows(kept, *before_confirm_, [](const Descriptor& setting) { return setting.scope == Scope::Confirm; });
    }
    return host.files(kept);
}

bool SettingsTransaction::prepare(SettingsHost& host) {
    if (step() != Step::Idle) return false;
    why_.clear();
    rebuilt_ = false;
    host.settle(draft_);
    if (changes() == 0u) {
        outcome_ = Outcome::Nothing;
        return false;
    }
    // Over what runs now: a setting this menu has not changed keeps the value it got elsewhere meanwhile.
    rebase(host);
    next_ = base_;
    take_changed_rows(next_, draft_, base_);
    host.hold_back(next_, base_);
    unsigned parts_changed = 0u;
    for (const SettingsPart* part : parts_) parts_changed += part->changes();
    if (parts_changed == 0u && changed_rows(next_, base_).empty()) {
        outcome_ = Outcome::Nothing;
        return false;
    }
    if (scope_differs(next_, base_, Scope::Rebuild)) {
        if (!host.rebuild(next_, why_)) {
            outcome_ = Outcome::RebuildFailed;
            return false;
        }
        rebuilt_ = true;
    }
    const bool confirm = scope_differs(next_, base_, Scope::Confirm) && host.asks(next_, base_);
    asked_ = confirm;
    const bool already = before_confirm_.has_value();
    if (confirm && !already) before_confirm_ = base_;
    prepared_over_ = base_;
    files_ = staged(host, next_);
    if (confirm && !already) before_confirm_.reset();  // set again by finish, once it runs
    parts_staged_ = true;
    staged_parts_.clear();
    for (SettingsPart* part : parts_) {
        if (part->changes() == 0u) continue;
        staged_parts_.push_back(part);
        parts_staged_ = part->stage(files_) && parts_staged_;
    }
    dropped_ = false;
    mark_ = next_;
    mark_.reset_touch_places = draft_.reset_touch_places;
    folder_ = host.journal_folder();
    committed_ = Committed::No;
    step_.store(Step::Prepared, std::memory_order_release);
    return true;
}

bool SettingsTransaction::write() {
    if (step() != Step::Prepared) return false;
    const Committed committed = parts_staged_ ? commit_files(folder_, files_, write_hook_) : Committed::No;
    committed_ = committed;
    step_.store(Step::Written, std::memory_order_release);
    return committed != Committed::No;
}

SettingsTransaction::Outcome SettingsTransaction::finish(SettingsHost& host) {
    if (step() != Step::Written) return outcome_;
    files_.clear();
    const bool given_up = std::exchange(given_up_, false);
    const std::vector<SettingsPart*> parts = std::exchange(staged_parts_, {});
    if (committed_ == Committed::No) {
        // The device back to what the files still say. Were that to fail too, the host runs what it has and says so.
        std::string ignored;
        if (rebuilt_) (void)host.rebuild(prepared_over_, ignored);
        for (SettingsPart* part : parts) part->not_written();
        if (std::exchange(dropped_, false)) {
            // Undone meanwhile: only what was changed after that is a change.
            SettingsValues live = host.live();
            SettingsValues draft = live;
            take_changed_rows(draft, draft_, mark_);
            base_ = std::move(live);
            draft_ = std::move(draft);
        }
        step_.store(Step::Idle, std::memory_order_release);
        if (given_up) go_back(host);
        return outcome_ = Outcome::WriteFailed;
    }
    // Over what runs now: a window sized while the files were written keeps its size.
    SettingsValues published = host.live();
    take_changed_rows(published, next_, prepared_over_);
    if (given_up) {
        // The display goes back before it was ever shown; the files hold the old one already (staged).
        take_rows(published, host.live(), [](const Descriptor& setting) { return setting.scope == Scope::Confirm; });
    } else if (!before_confirm_ && asked_ && scope_differs(next_, prepared_over_, Scope::Confirm)) {
        before_confirm_ = prepared_over_;
        host.unconfirmed(&*before_confirm_);
    }
    const CommitToken token;
    host.publish(published, token);
    for (SettingsPart* part : parts) part->publish(token);
    // Rows changed while the files were written stay changes, and so does one the host held back.
    SettingsValues after = host.live();
    SettingsValues draft = after;
    take_changed_rows(draft, draft_, mark_);
    base_ = std::move(after);
    draft_ = std::move(draft);
    dropped_ = false;
    step_.store(Step::Idle, std::memory_order_release);
    if (given_up) go_back(host);  // an earlier Apply's display, still unanswered
    return outcome_ = Outcome::Applied;
}

SettingsTransaction::Outcome SettingsTransaction::apply(SettingsHost& host) {
    if (!prepare(host)) return outcome_;
    (void)write();
    return finish(host);
}

bool SettingsTransaction::apply_alone(SettingsPart& part, const std::filesystem::path& journal_folder) {
    if (part.changes() == 0u) return true;
    std::vector<StagedFile> files;
    if (!part.stage(files) || commit_files(journal_folder, files) == Committed::No) return false;
    part.publish(CommitToken{});
    return true;
}

void SettingsTransaction::keep(SettingsHost& host) {
    if (!before_confirm_ || step() != Step::Idle) return;
    before_confirm_.reset();
    host.unconfirmed(nullptr);
}

void SettingsTransaction::go_back(SettingsHost& host) {
    if (step() != Step::Idle) {
        given_up_ = true;  // finish does it once the files are written
        return;
    }
    if (!before_confirm_) return;
    const SettingsValues before = *std::exchange(before_confirm_, std::nullopt);
    SettingsValues next = host.live();
    take_rows(next, before, [](const Descriptor& setting) { return setting.scope == Scope::Confirm; });
    const CommitToken token;
    host.publish(next, token);
    host.unconfirmed(nullptr);
    rebase(host);
}

}  // namespace galaxy::ui
