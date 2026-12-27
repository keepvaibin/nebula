// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The presence service (docs/modding/reference/services/presence.md). One mod holds it: its status stands over the
// game's (galaxy::discord::set_override) and its function hears the join events, which Discord's worker thread posts
// for the game thread. The player's DISCORD STATUS setting is the worker's to keep: off, nothing leaves the game.

#include "galaxy/luma_presence_service.h"

#include "galaxy/discord_presence.h"

#include <luma_presence.h>

#include <algorithm>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace galaxy::luma_presence {
namespace {

namespace discord = galaxy::discord;

const LumaServiceKernel* g_kernel = nullptr;  // set before the first mod and the worker's first event

// Who holds presence (the game thread writes; the worker reads under g_mutex).
struct Holder {
    const LumaMod* mod = nullptr;
    LumaEventFn fn = nullptr;
    void* user = nullptr;
    bool shows = false;                 // a status of its own is set
    std::vector<std::string> asking;    // user ids whose join request it has had and not answered
};
std::mutex g_mutex;
Holder g_holder;

struct Posted {
    LumaEventNode node{};  // first
    discord::Event event;
};

void report(const LumaMod* mod, const char* where, std::uint32_t code, const char* a = nullptr) noexcept {
    const char* args[1] = {a};
    g_kernel->report(mod, where, code, args, a == nullptr ? 0u : 1u);
}

std::int32_t argument(const LumaMod* mod, const char* where, const char* name) noexcept {
    report(mod, where, 101u, name);  // Service.Argument
    return LUMA_E_ARGUMENT;
}

std::int32_t enter(const LumaMod* mod, const char* where) noexcept {
    if (g_kernel == nullptr) {
        return LUMA_E_CANCELLED;
    }
    if (mod == nullptr || g_kernel->mod_id(mod) == nullptr) {
        g_kernel->unknown_mod(where);
        return LUMA_E_ARGUMENT;
    }
    if (g_kernel->mod_live(mod) == 0) {
        return LUMA_E_CANCELLED;
    }
    if (g_kernel->game_thread() == 0) {
        report(mod, where, 100u);  // Service.Thread
        return LUMA_E_THREAD;
    }
    return LUMA_OK;
}

// The holder is free or is this mod.
bool free_for(const LumaMod* mod) noexcept { return g_holder.mod == nullptr || g_holder.mod == mod; }

// Lets go of presence once the mod neither shows nor watches.
void settle() noexcept {
    const std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_holder.shows && g_holder.fn == nullptr) {
        g_holder = Holder{};
    }
}

void deliver(LumaEventNode* node) {
    const std::unique_ptr<Posted> posted(reinterpret_cast<Posted*>(node));
    LumaEventFn fn = nullptr;
    void* user = nullptr;
    {
        const std::lock_guard<std::mutex> lock(g_mutex);
        if (g_holder.mod != node->mod) {
            return;
        }
        fn = g_holder.fn;
        user = g_holder.user;
    }
    if (fn == nullptr) {
        return;
    }
    LumaEvent event{};
    event.size = sizeof(event);
    LumaPresenceJoin given{};
    given.size = sizeof(given);
    const auto copy = [](char* out, std::size_t size, const std::string& text) {
        std::memcpy(out, text.data(), std::min(text.size(), size - 1u));
    };
    copy(given.secret, sizeof(given.secret), posted->event.secret);
    copy(given.id, sizeof(given.id), posted->event.user_id);
    copy(given.name, sizeof(given.name), posted->event.user_name);
    event.data = &given;
    event.data_size = sizeof(given);
    if (posted->event.kind == discord::Event::Join) {
        event.kind = LUMA_PRESENCE_EVENT_JOIN;
    } else {
        event.kind = LUMA_PRESENCE_EVENT_JOIN_REQUEST;
        if (std::find(g_holder.asking.begin(), g_holder.asking.end(), posted->event.user_id) == g_holder.asking.end()) {
            if (g_holder.asking.size() >= 16u) {
                g_holder.asking.erase(g_holder.asking.begin());
            }
            g_holder.asking.push_back(posted->event.user_id);
        }
    }
    g_kernel->call(node->mod, LUMA_PRESENCE_NAME, fn, user, &event);
}

void drop(LumaEventNode* node) { delete reinterpret_cast<Posted*>(node); }

// Discord's worker thread.
void heard(void*, const discord::Event& event) {
    try {
        auto posted = std::make_unique<Posted>();
        posted->node.deliver = deliver;
        posted->node.drop = drop;
        posted->event = event;
        const std::lock_guard<std::mutex> lock(g_mutex);
        if (g_holder.mod == nullptr || g_holder.fn == nullptr) {
            return;
        }
        posted->node.mod = g_holder.mod;
        if (g_kernel->post(&posted->node) == LUMA_OK) {
            (void)posted.release();
        }
    } catch (...) {
    }
}

// Well-formed UTF-8 without control characters.
bool plain_utf8(std::string_view s) noexcept {
    for (std::size_t i = 0; i < s.size();) {
        const auto c = static_cast<unsigned char>(s[i]);
        if (c < 0x80u) {
            if (c < 0x20u || c == 0x7Fu) return false;
            ++i;
            continue;
        }
        const std::size_t more = c >= 0xC2u && c <= 0xDFu ? 1u : c >= 0xE0u && c <= 0xEFu ? 2u
                                 : c >= 0xF0u && c <= 0xF4u ? 3u : 0u;
        if (more == 0u || i + more >= s.size()) return false;
        const auto next = static_cast<unsigned char>(s[i + 1u]);
        const unsigned low = c == 0xE0u ? 0xA0u : c == 0xF0u ? 0x90u : 0x80u;
        const unsigned high = c == 0xEDu ? 0x9Fu : c == 0xF4u ? 0x8Fu : 0xBFu;
        if (next < low || next > high) return false;
        for (std::size_t k = 2; k <= more; ++k) {
            if ((static_cast<unsigned char>(s[i + k]) & 0xC0u) != 0x80u) return false;
        }
        i += more + 1u;
    }
    return true;
}

// A text of an activity: null or "" leaves it out.
bool text_in(const LumaMod* mod, const char* given, std::size_t most, std::string* out) {
    out->clear();
    if (given == nullptr) {
        return true;
    }
    char keep[LUMA_PRESENCE_IMAGE_MOST + 2u];
    std::uint64_t length = 0;
    if (g_kernel->copy_text(mod, given, keep, most + 1u, &length) != LUMA_OK || length == 1u) {
        return false;
    }
    out->assign(keep, static_cast<std::size_t>(length));
    return plain_utf8(*out);
}

std::int32_t presence_set(const LumaMod* mod, const LumaPresenceActivity* given) noexcept {
    static constexpr const char* where = "presence.set";
    if (const std::int32_t status = enter(mod, where); status != LUMA_OK) {
        return status;
    }
    std::uint32_t size = 0;
    LumaPresenceActivity in{};
    if (luma_struct_size(g_kernel, mod, given, &size) != LUMA_OK || size < sizeof(LumaPresenceActivity) ||
        luma_struct_in(g_kernel, mod, given, size, &in) != LUMA_OK) {
        return argument(mod, where, "activity");
    }
    try {
        discord::Activity out;
        const struct {
            const char* name;
            const char* given;
            std::size_t most;
            std::string* out;
        } texts[] = {
            {"details", in.details, LUMA_PRESENCE_TEXT_MOST, &out.details},
            {"state", in.state, LUMA_PRESENCE_TEXT_MOST, &out.state},
            {"party_id", in.party_id, LUMA_PRESENCE_TEXT_MOST, &out.party_id},
            {"join_secret", in.join_secret, LUMA_PRESENCE_TEXT_MOST, &out.join_secret},
            {"large_text", in.large_text, LUMA_PRESENCE_TEXT_MOST, &out.large_text},
            {"small_image", in.small_image, LUMA_PRESENCE_IMAGE_MOST, &out.small_image},
            {"small_text", in.small_text, LUMA_PRESENCE_TEXT_MOST, &out.small_text},
        };
        for (const auto& text : texts) {
            if (!text_in(mod, text.given, text.most, text.out)) {
                return argument(mod, where, text.name);
            }
        }
        if (in.party_max == 0u ? in.party_size != 0u : in.party_size == 0u || in.party_size > in.party_max) {
            return argument(mod, where, "party_size");
        }
        if (in.party_max > 0x7FFFFFFFu || (in.party_max != 0u && out.party_id.empty())) {
            return argument(mod, where, "party_id");
        }
        if (!out.join_secret.empty() &&
            (out.party_id.empty() || in.party_max == 0u || out.join_secret == out.party_id)) {
            return argument(mod, where, "join_secret");
        }
        if (in.start_seconds < 0 || in.end_seconds < 0) {
            return argument(mod, where, "start_seconds");
        }
        out.party_size = in.party_size;
        out.party_max = in.party_max;
        out.start = in.start_seconds;
        out.end = in.end_seconds;
        if (!discord::supported()) {
            return LUMA_E_ABSENT;
        }
        {
            const std::lock_guard<std::mutex> lock(g_mutex);
            if (!free_for(mod)) {
                return LUMA_E_BUSY;
            }
            g_holder.mod = mod;
            g_holder.shows = true;
        }
        discord::set_override(&out);
        return LUMA_OK;
    } catch (...) {
        return LUMA_E_MEMORY;
    }
}

std::int32_t presence_clear(const LumaMod* mod) noexcept {
    if (const std::int32_t status = enter(mod, "presence.clear"); status != LUMA_OK) {
        return status;
    }
    {
        const std::lock_guard<std::mutex> lock(g_mutex);
        if (!free_for(mod)) {
            return LUMA_E_BUSY;
        }
        if (g_holder.mod == nullptr) {
            return LUMA_OK;
        }
        g_holder.shows = false;
    }
    discord::set_override(nullptr);
    settle();
    return LUMA_OK;
}

std::int32_t presence_watch(const LumaMod* mod, LumaEventFn fn, void* user) noexcept {
    static constexpr const char* where = "presence.watch";
    if (const std::int32_t status = enter(mod, where); status != LUMA_OK) {
        return status;
    }
    if (fn != nullptr && g_kernel->mod_code(mod, reinterpret_cast<const void*>(fn)) == 0) {
        return argument(mod, where, "fn");
    }
    if (!discord::supported()) {
        return LUMA_E_ABSENT;
    }
    {
        const std::lock_guard<std::mutex> lock(g_mutex);
        if (!free_for(mod)) {
            return LUMA_E_BUSY;
        }
        if (fn == nullptr && g_holder.mod == nullptr) {
            return LUMA_OK;
        }
        g_holder.mod = mod;
        g_holder.fn = fn;
        g_holder.user = user;
    }
    // Outside g_mutex: listen waits for a call of `heard`, which takes it.
    discord::listen(fn != nullptr ? heard : nullptr, nullptr);
    settle();
    return LUMA_OK;
}

std::int32_t presence_reply(const LumaMod* mod, const char* user_id, std::uint32_t accept) noexcept {
    static constexpr const char* where = "presence.reply";
    if (const std::int32_t status = enter(mod, where); status != LUMA_OK) {
        return status;
    }
    char id[32];
    if (user_id == nullptr || g_kernel->copy_text(mod, user_id, id, sizeof(id), nullptr) != LUMA_OK) {
        return argument(mod, where, "user_id");
    }
    if (accept > 1u) {
        return argument(mod, where, "accept");
    }
    if (!free_for(mod)) {
        return LUMA_E_BUSY;
    }
    const auto found = std::find(g_holder.asking.begin(), g_holder.asking.end(), id);
    if (g_holder.mod == nullptr || found == g_holder.asking.end()) {
        return LUMA_E_ABSENT;  // only a person who asked this mod is invited
    }
    if (discord::state() != discord::State::Connected) {
        return LUMA_E_STATE;
    }
    try {
        discord::reply(*found, accept != 0u);
    } catch (...) {
        return LUMA_E_MEMORY;
    }
    g_holder.asking.erase(found);
    return LUMA_OK;
}

std::int32_t presence_status(const LumaMod* mod, std::uint32_t* out) noexcept {
    static constexpr const char* where = "presence.status";
    if (const std::int32_t status = enter(mod, where); status != LUMA_OK) {
        return status;
    }
    if (luma_value_out(g_kernel, mod, out, static_cast<std::uint32_t>(discord::state())) != LUMA_OK) {
        return argument(mod, where, "out");
    }
    return LUMA_OK;
}

// The holder stops: the game's status again, no more events.
void mod_gone(void*, const LumaMod* mod) {
    {
        const std::lock_guard<std::mutex> lock(g_mutex);
        if (g_holder.mod != mod) {
            return;
        }
    }
    discord::listen(nullptr, nullptr);
    discord::set_override(nullptr);
    const std::lock_guard<std::mutex> lock(g_mutex);
    g_holder = Holder{};
}

void registered(void*, const LumaServiceKernel* kernel) { g_kernel = kernel; }

const LumaPresenceService kTable = {
    {sizeof(LumaPresenceService), LUMA_PRESENCE_MAJOR, LUMA_PRESENCE_MINOR},
    presence_set,
    presence_clear,
    presence_watch,
    presence_reply,
    presence_status,
};
const LumaServiceProvider kProvider = {
    sizeof(LumaServiceProvider), LUMA_PRESENCE_NAME, &kTable.base, nullptr, nullptr, 0u, nullptr,
    nullptr, mod_gone, nullptr, registered, nullptr,
};
const LumaServiceProvider* const kProviders[] = {&kProvider};

}  // namespace

std::span<const LumaServiceProvider* const> providers() noexcept { return kProviders; }

}  // namespace galaxy::luma_presence
