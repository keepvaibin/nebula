// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The proof harness's host half (harness.h; docs/modding/how-tos/testing-a-mod.md).
//
// The plan (written by tools/lumacore/luma_test.py, one item a line, UTF-8):
//   harness 1
//   out <folder>                   where facts.jsonl and pictures/ go (the rest of the line)
//   bare 0|1                       1: no game half
//   clock title                    a test with no stage: frame 0 is not before the title screen ("boot: title screen")
//   device pad                     the controls are a controller's (NEBULA_EXT_CONTROLS_PAD); its motor is the fact
//                                  input.motor (0 to 255) at each change
//   time real|steps                the host's own clocks, or fixed steps (the default)
//   memory <seconds> [census <s>]  the fact process.memory {"seconds", "bytes", "video", "heap", "heaps_other",
//                                  "heap_allocated"} at frame 0 and each <seconds> (1 to 3600) of wall time after it: the
//                                  process's own memory (process_memory.h), what a soak run (tools/gate/soak.py) watches
//                                  for growth, with its video memory and its heaps' (null where the system does not
//                                  say); with census, also process.heap_census (process_heap_census) at frame 0 and each
//                                  <s> (60 to 3600) after it, the default heap walked (P-343: whose blocks it holds);
//                                  with callers too, its live blocks by the stacks that made them (heap_callers.h)
//   setup <item ...>               given to the game half in order ("setup save.spin 1", ..., "setup done")
//   step <at|after> <action ...>   a step; `at` a frame of the test clock, or `after` with the cond lines below it
//   cond fact <key> <op> <within|-> <JSON>   the step above waits for this fact (its newest value) to hold
//   cond log <regular expression>            ... or for a log line that matches (the rest of the line)
//   timeout <frames>                         an `after` step's wait, from the frame the steps before it have all run
//   step menu <ms> do <hex>        a step in the settings menu (runtime/include/galaxy/ui/menu_steps.h; hex of its UTF-8),
//                                  asked once a game frame until it is done, after every step before it, for at most <ms>
//                                  (1 to 10000) of wall time. It needs no frame 0: a menu that holds the game's start is
//                                  answered by these (but the step that opens the menu, which the start would close).
//                                  A timed step written after one waits until it is done
//   step menu <ms> fact            the same wait for the cond fact lines below it
// Actions: hold <BUTTON+BUTTON> <frames> | stick <x> <y> <frames> | shake <frames> | pointer <x> <y> <frames> |
// controller <number> plug <xbox|nintendo|playstation> | controller <number> unplug | controller <number> play
// <BUTTON+BUTTON or -> <left x> <left y> <right x> <right y> <left trigger> <right trigger> <frames> | mouse plug |
// mouse unplug | mouse play <x> <y> <LEFT+RIGHT or -> <frames> | key <name> | picture <name> | wait | end | game <line for the game half: call, read, stage>.
//
// A plan with a `controller` or `mouse` step plays its own controllers (1 to 4) and mouse in place of the machine's
// (NebulaHostExtension.devices), none of them attached before its plug; player 2's motor is the fact input.motor2
// {"controller", "strength"} at each change. A mouse stays where it last was.
//
// Facts go to <out>/facts.jsonl: {"frame": <test clock, -1 before frame 0>, "key": ..., "value": <JSON>}. Besides the
// game half's and the mods' (a log line "[mod <id>] fact <key> <JSON>" is the fact "mod.<id>.<key>", the key
// [a-z0-9_]+ and not `loaded`; another is harness.bad_fact): mod.<id>.loaded from
// the host's mods lines; picture.<name> when a picture is kept; harness.clock {"game_frame"} when frame 0 is fixed;
// menu.step {"step", "did", "ms"} as each menu step is done; harness.end {"frame"} at the end step; harness.stop {"verdict", "reason"} when setup or a step failed. The runner
// decides every verdict from these files.
#include "harness.h"
#include "heap_callers.h"
#include "process_memory.h"

#include "Game/Render/RenderPath.hpp"

#include <luma_harness.h>
#include <nebula_game_api.h>

#include <cctype>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <optional>
#include <regex>
#include <sstream>
#include <string>
#include <string_view>
#include <span>
#include <system_error>
#include <thread>
#include <vector>

namespace harness {
namespace {

// --- A small JSON reader: what facts and conditions hold ----------------------------------------------------------

struct JsonMember;
struct Json {
    enum Kind { Null, Bool, Number, String, Array, Object } kind = Null;
    bool boolean = false;
    double number = 0.0;
    std::string text;                 // a string's value, UTF-8 (escapes decoded)
    std::vector<Json> items;          // an array's
    std::vector<JsonMember> members;  // an object's, as written
};
// A member by name. Not std::pair<std::string, Json>: a pair needs Json whole where Json declares its members, which
// libstdc++ refuses (Linux); a vector of a type declared here only is allowed (C++17).
struct JsonMember {
    std::string first;
    Json second;
};

class JsonReader {
public:
    explicit JsonReader(std::string_view text) : text_(text) {}

    std::optional<Json> read() {
        std::optional<Json> value = any();
        space();
        if (!value || at_ != text_.size()) {
            return std::nullopt;
        }
        return value;
    }

private:
    void space() {
        while (at_ < text_.size() && (text_[at_] == ' ' || text_[at_] == '\t' || text_[at_] == '\r' || text_[at_] == '\n')) {
            ++at_;
        }
    }
    bool word(std::string_view w) {
        if (text_.substr(at_, w.size()) == w) {
            at_ += w.size();
            return true;
        }
        return false;
    }
    std::optional<std::uint32_t> hex4() {
        if (at_ + 4u > text_.size()) {
            return std::nullopt;
        }
        std::uint32_t value = 0u;
        for (int i = 0; i < 4; ++i) {
            const char h = text_[at_ + i];
            if (std::isxdigit(static_cast<unsigned char>(h)) == 0) {
                return std::nullopt;
            }
            value = value * 16u + static_cast<std::uint32_t>(h <= '9' ? h - '0' : (h | 0x20) - 'a' + 10);
        }
        at_ += 4u;
        return value;
    }
    std::optional<std::string> string() {
        if (at_ >= text_.size() || text_[at_] != '"') {
            return std::nullopt;
        }
        ++at_;
        std::string out;
        while (at_ < text_.size() && text_[at_] != '"') {
            char c = text_[at_++];
            if (static_cast<unsigned char>(c) < 0x20u) {
                return std::nullopt;
            }
            if (c == '\\') {
                if (at_ >= text_.size()) {
                    return std::nullopt;
                }
                const char e = text_[at_++];
                switch (e) {
                case '"': case '\\': case '/': out += e; break;
                case 'b': out += '\b'; break;
                case 'f': out += '\f'; break;
                case 'n': out += '\n'; break;
                case 'r': out += '\r'; break;
                case 't': out += '\t'; break;
                case 'u': {
                    // Decoded to UTF-8, a surrogate pair to its one character, so "\u30de" and the mod's own UTF-8
                    // are one string. A lone surrogate is not text.
                    std::optional<std::uint32_t> unit = hex4();
                    if (!unit) {
                        return std::nullopt;
                    }
                    std::uint32_t code = *unit;
                    if (code >= 0xd800u && code <= 0xdbffu) {
                        if (!word("\\u")) {
                            return std::nullopt;
                        }
                        const std::optional<std::uint32_t> low = hex4();
                        if (!low || *low < 0xdc00u || *low > 0xdfffu) {
                            return std::nullopt;
                        }
                        code = 0x10000u + ((code - 0xd800u) << 10u) + (*low - 0xdc00u);
                    } else if (code >= 0xdc00u && code <= 0xdfffu) {
                        return std::nullopt;
                    }
                    if (code < 0x80u) {
                        out += static_cast<char>(code);
                    } else if (code < 0x800u) {
                        out += static_cast<char>(0xc0u | (code >> 6u));
                        out += static_cast<char>(0x80u | (code & 0x3fu));
                    } else if (code < 0x10000u) {
                        out += static_cast<char>(0xe0u | (code >> 12u));
                        out += static_cast<char>(0x80u | ((code >> 6u) & 0x3fu));
                        out += static_cast<char>(0x80u | (code & 0x3fu));
                    } else {
                        out += static_cast<char>(0xf0u | (code >> 18u));
                        out += static_cast<char>(0x80u | ((code >> 12u) & 0x3fu));
                        out += static_cast<char>(0x80u | ((code >> 6u) & 0x3fu));
                        out += static_cast<char>(0x80u | (code & 0x3fu));
                    }
                    break;
                }
                default: return std::nullopt;
                }
                continue;
            }
            out += c;
        }
        if (at_ >= text_.size()) {
            return std::nullopt;
        }
        ++at_;
        return out;
    }
    std::optional<Json> any() {
        if (++depth_ > 64) {
            return std::nullopt;
        }
        space();
        Json v;
        if (at_ >= text_.size()) {
            return std::nullopt;
        }
        const char c = text_[at_];
        if (word("null")) {
            v.kind = Json::Null;
        } else if (word("true")) {
            v.kind = Json::Bool;
            v.boolean = true;
        } else if (word("false")) {
            v.kind = Json::Bool;
        } else if (c == '"') {
            std::optional<std::string> s = string();
            if (!s) {
                return std::nullopt;
            }
            v.kind = Json::String;
            v.text = std::move(*s);
        } else if (c == '[') {
            ++at_;
            v.kind = Json::Array;
            space();
            if (at_ < text_.size() && text_[at_] == ']') {
                ++at_;
            } else {
                for (;;) {
                    std::optional<Json> item = any();
                    if (!item) {
                        return std::nullopt;
                    }
                    v.items.push_back(std::move(*item));
                    space();
                    if (at_ < text_.size() && text_[at_] == ',') {
                        ++at_;
                        continue;
                    }
                    if (at_ < text_.size() && text_[at_] == ']') {
                        ++at_;
                        break;
                    }
                    return std::nullopt;
                }
            }
        } else if (c == '{') {
            ++at_;
            v.kind = Json::Object;
            space();
            if (at_ < text_.size() && text_[at_] == '}') {
                ++at_;
            } else {
                for (;;) {
                    space();
                    std::optional<std::string> name = string();
                    if (!name) {
                        return std::nullopt;
                    }
                    space();
                    if (at_ >= text_.size() || text_[at_++] != ':') {
                        return std::nullopt;
                    }
                    std::optional<Json> member = any();
                    if (!member) {
                        return std::nullopt;
                    }
                    v.members.push_back(JsonMember{std::move(*name), std::move(*member)});
                    space();
                    if (at_ < text_.size() && text_[at_] == ',') {
                        ++at_;
                        continue;
                    }
                    if (at_ < text_.size() && text_[at_] == '}') {
                        ++at_;
                        break;
                    }
                    return std::nullopt;
                }
            }
        } else {
            const std::size_t from = at_;
            if (at_ < text_.size() && text_[at_] == '-') {
                ++at_;
            }
            const std::size_t digits = at_;
            while (at_ < text_.size() && (std::isdigit(static_cast<unsigned char>(text_[at_])) != 0 || text_[at_] == '.' ||
                                          text_[at_] == 'e' || text_[at_] == 'E' || text_[at_] == '+' || text_[at_] == '-')) {
                ++at_;
            }
            if (at_ == digits) {
                return std::nullopt;
            }
            const std::string number(text_.substr(from, at_ - from));
            char* end = nullptr;
            v.number = std::strtod(number.c_str(), &end);
            if (end != number.c_str() + number.size() || !std::isfinite(v.number)) {
                return std::nullopt;
            }
            v.kind = Json::Number;
        }
        --depth_;
        return v;
    }

    std::string_view text_;
    std::size_t at_ = 0u;
    int depth_ = 0;
};

std::optional<Json> parse(std::string_view text) {
    return JsonReader(text).read();
}

bool equal(const Json& a, const Json& b) {
    if (a.kind != b.kind) {
        return false;
    }
    switch (a.kind) {
    case Json::Null: return true;
    case Json::Bool: return a.boolean == b.boolean;
    case Json::Number: return a.number == b.number;
    case Json::String: return a.text == b.text;
    case Json::Object:
        // Member by member, in any order: {"a":1,"b":2} is {"b": 2, "a": 1}. A name given twice holds its last value,
        // as JSON readers take it.
        {
            const auto last = [](const Json& o, const std::string& name) -> const Json* {
                const Json* found = nullptr;
                for (const auto& [n, value] : o.members) {
                    if (n == name) found = &value;
                }
                return found;
            };
            const auto covered = [&](const Json& x, const Json& y) {
                for (const auto& [n, value] : x.members) {
                    const Json* const other = last(y, n);
                    if (other == nullptr || !equal(*last(x, n), *other)) return false;
                }
                return true;
            };
            return covered(a, b) && covered(b, a);
        }
    case Json::Array:
        if (a.items.size() != b.items.size()) {
            return false;
        }
        for (std::size_t i = 0; i < a.items.size(); ++i) {
            if (!equal(a.items[i], b.items[i])) {
                return false;
            }
        }
        return true;
    }
    return false;
}

std::string json_string(std::string_view text) {
    std::string out = "\"";
    for (const char c : text) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (static_cast<unsigned char>(c) < 0x20u) {
                char escaped[8];
                std::snprintf(escaped, sizeof(escaped), "\\u%04x", static_cast<unsigned>(static_cast<unsigned char>(c)));
                out += escaped;
            } else {
                out += c;
            }
        }
    }
    return out + "\"";
}

// --- The plan ------------------------------------------------------------------------------------------------------

enum class Action { Controller, Mouse, Hold, Stick, Shake, Pointer, Look, Key, Text, Settings, SettingsRow, Picture, Between, Wait, End, Game, TakeOut,
                    Reload, Forget, Window, LoseDevice, DisplayEvent, Menu, MenuFact };

struct Cond {
    bool log = false;
    std::string key, op;      // a fact's
    std::optional<double> within;
    Json value;
    std::regex pattern;       // a log line's
    std::string source;       // as written, for the reason
    bool next = false;        // revision 8: the fact's check holds on a write made after the wait began
    std::uint64_t writes_at_arm = 0u;
};

struct Step {
    std::size_t number = 0u;  // 1-based, as written
    std::optional<std::int64_t> at;  // none: after
    Action action = Action::Wait;
    std::string text;         // the rest of the line
    std::uint32_t buttons = 0u;
    float x = 0.0f, y = 0.0f;
    std::uint32_t key = 0u;
    std::uint32_t width = 0u, height = 0u;  // window's
    enum class Device { Plug, Unplug, Play } device = Device::Play;  // controller's and mouse's
    NebulaExtensionPad pad{};                // controller's: its number and, with plug, its kind; with play, what is held
    std::int64_t frames = 0;
    std::vector<Cond> conds;
    std::int64_t timeout = 600;
    std::string mod;          // take_out's or forget's mod id
    bool wait_fact = false;   // take_out waits for takeout.<id> (reload.md G-RL4)
    // While running.
    bool done = false;
    bool waiting = false;     // a game line given, its answer not yet back; or take_out's fact not yet written
    std::uint64_t writes_before = 0u;  // take_out: takeout.<id>'s writes when the step ran
    std::int64_t wait_from = 0;        // take_out: the frame the step ran
    std::optional<std::int64_t> armed;  // an after step: the frame its wait began
    NebulaOutputEvent event{};  // display_event
    // A menu step: its longest wait, and when the steps before it were done.
    std::chrono::milliseconds limit{0};
    std::optional<std::chrono::steady_clock::time_point> menu_from;
    [[nodiscard]] bool in_menu() const { return action == Action::Menu || action == Action::MenuFact; }
};

struct Input {
    std::int64_t start, frames;
    std::uint32_t buttons;
    bool shake, stick, pointer, look;
    float x, y;
};

// What a controller or the mouse (number 0) holds for its frames.
struct Played {
    std::int64_t start, frames;
    NebulaExtensionPad pad;
    float x, y;
    std::uint32_t mouse_buttons;
};

struct Picture {
    std::uint64_t game_frame;
    std::string name;
    bool between = false;  // a picture drawn between two of the game's, not the game's own
    std::uint32_t display = 0u;  // 1 to 3: a picture of svc.display's output 0 to 2
};

struct State {
    const NebulaHostForExtension* host = nullptr;
    void (*log)(const std::string&) = nullptr;
    void (*quit)() = nullptr;
    bool on = false;
    bool bare = false;
    bool clock_title = false;     // frame 0 waits for the title screen
    bool as_pad = false;          // `device pad`
    bool real_time = false;       // `time real`: the host's own clocks, not fixed steps
    double memory_every = 0.0;    // `memory <seconds>`; 0: no process.memory facts
    double census_every = 0.0;    // `memory <seconds> census <s>`; 0: no process.heap_census facts
    double census_next = 0.0;     // the seconds after frame 0 of the next census
    std::optional<std::chrono::steady_clock::time_point> memory_start;  // frame 0's wall time
    double memory_next = 0.0;     // the seconds after frame 0 of the next process.memory fact
    std::uint32_t paths = NEBULA_EXT_PATHS_DEFAULT;  // `paths old|new [group ...]` (FRAME-MODEL 2.7.3, 2.7.4)
    std::uint32_t paths_new = 0u;                     // the groups it puts on the new path (RenderPath::Group bits)
    bool title_seen = false;
    bool setup_finished = false;  // "setup done" answered
    // Since when the menu has been up before frame 0 with no step left to answer it.
    std::optional<std::chrono::steady_clock::time_point> held_from;
    std::string out;
    std::ofstream facts;
    std::vector<std::string> setup;
    std::size_t next_setup = 0u;
    bool setup_given = false;     // a setup line given, its answer not yet back
    std::vector<Step> steps;
    std::optional<std::uint64_t> base;  // the game frame that is frame 0
    std::uint64_t game_frame = 0u;
    std::int64_t frame_sent = -1;       // the test frame the game half was last told
    std::deque<std::size_t> game_queue;  // steps whose line the game half is to get
    std::string given;                   // the text next() returned
    std::size_t given_step = 0u;         // its step, 0 for setup or a frame line
    bool given_frame_line = false;
    std::vector<Input> inputs;
    // The plan's own controllers (in the order they were plugged in) and mouse, and what they hold.
    bool plays_devices = false;
    std::vector<NebulaExtensionPad> pads;
    bool mouse = false;
    float mouse_x = 0.0f, mouse_y = 0.0f;
    std::vector<Played> played;
    std::deque<Picture> pictures;
    std::string picture_file;
    std::map<std::string, std::string> latest;  // each fact's newest value, as JSON text
    std::map<std::string, std::uint64_t> writes;  // how often each fact was written
    std::string last_log;                         // the game's last log line, for a step that waits in vain
    // The log lines since a step last ran (cleared there, kept to 4096): an after step armed later matches its log
    // conditions against them, so a line its step before wrote (a take-out's mod saying it went) is not missed.
    std::deque<std::string> since_step;
    std::size_t log_lines = 0u;  // every line since_step was given
    std::vector<std::regex*> log_watch;
    bool finished = false;
    // The end step's frame while a picture it follows is still to be taken by a present (picture_path ends the run).
    std::optional<std::int64_t> end_at;
    // The last picture was taken: the run ends at the next present, once that picture's present is done (the window
    // closing never cuts off the present that takes it).
    bool end_after_present = false;
} g;

std::recursive_mutex g_lock;
LumaHarness g_service{};

// The host asked for something by a thread that holds g_lock (frame), which gives it up for the call and has it back
// after. The host may wait there for another of its threads (a key, a window's size: 2 s at most) or take a lock of its
// own (the settings menu's), while that other thread, or the one that holds that lock, writes a log line, which waits for
// g_lock (log_line): each waited for the other, for 2 s or for good (consent/6402b-escape, 12-20).
template <class Call>
auto ask_host(Call&& call) {
    struct GivenUp {
        GivenUp() { g_lock.unlock(); }
        ~GivenUp() { g_lock.lock(); }
    } given_up;
    return call();
}

std::int64_t test_frame() {
    return g.base ? static_cast<std::int64_t>(g.game_frame) - static_cast<std::int64_t>(*g.base) : -1;
}

void write_fact(const std::string& key, const std::string& json, std::optional<std::int64_t> frame = std::nullopt) {
    std::lock_guard<std::recursive_mutex> hold(g_lock);
    if (!g.facts.is_open()) {
        return;
    }
    const std::string at = std::to_string(frame.value_or(test_frame()));
    if (!parse(json)) {
        const std::string bad = "{\"key\":" + json_string(key) + ",\"value\":" + json_string(json) + "}";
        g.facts << "{\"frame\":" << at << ",\"key\":\"harness.bad_fact\",\"value\":" << bad << "}\n" << std::flush;
        return;
    }
    g.facts << "{\"frame\":" << at << ",\"key\":" << json_string(key) << ",\"value\":" << json << "}\n" << std::flush;
    g.latest[key] = json;
    ++g.writes[key];
}

// Frame 0 of the test clock is this game frame.
void set_base(std::uint64_t game_frame) {
    g.base = game_frame;
    write_fact("harness.clock", "{\"game_frame\":" + std::to_string(game_frame) + "}", 0);
    // In the log too, among the game's own lines: what the log says after it is the test's (tools/gate/pace.py).
    if (g.log != nullptr) {
        g.log("harness: frame 0 is game frame " + std::to_string(game_frame));
    }
}

// Ends the run: the end step, or a failure the runner names.
void finish(const std::string& verdict, const std::string& reason) {
    std::lock_guard<std::recursive_mutex> hold(g_lock);
    if (g.finished) {
        return;
    }
    g.finished = true;
    if (verdict.empty()) {
        write_fact("harness.end", "{\"frame\":" + std::to_string(g.end_at.value_or(test_frame())) + "}");
    } else {
        write_fact("harness.stop", "{\"verdict\":" + json_string(verdict) + ",\"reason\":" + json_string(reason) + "}");
    }
    if (g.facts.is_open()) {
        g.facts.close();
    }
    if (g.quit != nullptr) {
        g.quit();
    }
}

std::vector<std::string> words(const std::string& line) {
    std::vector<std::string> out;
    std::istringstream in(line);
    std::string w;
    while (in >> w) {
        out.push_back(w);
    }
    return out;
}

// The text after the first `count` words.
std::string rest_after(const std::string& line, std::size_t count) {
    std::size_t at = 0u;
    for (std::size_t i = 0; i < count; ++i) {
        while (at < line.size() && line[at] == ' ') {
            ++at;
        }
        while (at < line.size() && line[at] != ' ') {
            ++at;
        }
    }
    while (at < line.size() && line[at] == ' ') {
        ++at;
    }
    return line.substr(at);
}

bool number(const std::string& text, double& value) {
    char* end = nullptr;
    value = std::strtod(text.c_str(), &end);
    return !text.empty() && end == text.c_str() + text.size() && std::isfinite(value);
}

std::uint32_t button(const std::string& name) {
    static constexpr std::pair<std::string_view, std::uint32_t> kButtons[] = {
        {"A", NEBULA_EXT_BUTTON_A},       {"B", NEBULA_EXT_BUTTON_B},       {"Z", NEBULA_EXT_BUTTON_Z},
        {"C", NEBULA_EXT_BUTTON_C},       {"PLUS", NEBULA_EXT_BUTTON_PLUS}, {"MINUS", NEBULA_EXT_BUTTON_MINUS},
        {"ONE", NEBULA_EXT_BUTTON_ONE},   {"TWO", NEBULA_EXT_BUTTON_TWO},   {"HOME", NEBULA_EXT_BUTTON_HOME},
        {"UP", NEBULA_EXT_BUTTON_UP},     {"DOWN", NEBULA_EXT_BUTTON_DOWN}, {"LEFT", NEBULA_EXT_BUTTON_LEFT},
        {"RIGHT", NEBULA_EXT_BUTTON_RIGHT}};
    for (const auto& [n, bit] : kButtons) {
        if (n == name) {
            return bit;
        }
    }
    return 0u;
}

// A controller's buttons by place, "A+B" style; a mouse's by side. `-`: none. False: a name that is none of them.
bool held_buttons(const std::string& names, bool mouse, std::uint32_t& buttons) {
    static constexpr std::pair<std::string_view, std::uint32_t> kPad[] = {
        {"UP", NEBULA_EXT_PAD_UP},       {"DOWN", NEBULA_EXT_PAD_DOWN},   {"LEFT", NEBULA_EXT_PAD_LEFT},
        {"RIGHT", NEBULA_EXT_PAD_RIGHT}, {"START", NEBULA_EXT_PAD_START}, {"BACK", NEBULA_EXT_PAD_BACK},
        {"LS", NEBULA_EXT_PAD_LEFT_STICK}, {"RS", NEBULA_EXT_PAD_RIGHT_STICK},
        {"LB", NEBULA_EXT_PAD_LEFT_SHOULDER}, {"RB", NEBULA_EXT_PAD_RIGHT_SHOULDER}, {"HOME", NEBULA_EXT_PAD_HOME},
        {"SOUTH", NEBULA_EXT_PAD_SOUTH}, {"EAST", NEBULA_EXT_PAD_EAST},   {"WEST", NEBULA_EXT_PAD_WEST},
        {"NORTH", NEBULA_EXT_PAD_NORTH}};
    static constexpr std::pair<std::string_view, std::uint32_t> kMouse[] = {{"LEFT", 1u}, {"RIGHT", 2u}, {"MIDDLE", 4u}};
    buttons = 0u;
    if (names == "-") {
        return true;
    }
    std::stringstream in(names);
    std::string name;
    while (std::getline(in, name, '+')) {
        const std::span<const std::pair<std::string_view, std::uint32_t>> known =
            mouse ? std::span<const std::pair<std::string_view, std::uint32_t>>(kMouse) : kPad;
        const auto found = std::find_if(known.begin(), known.end(), [&](const auto& entry) { return entry.first == name; });
        if (found == known.end()) {
            return false;
        }
        buttons |= found->second;
    }
    return buttons != 0u;
}

std::uint32_t menu_key(const std::string& name) {
    static constexpr std::pair<std::string_view, std::uint32_t> kKeys[] = {
        {"up", NEBULA_EXT_KEY_UP},       {"down", NEBULA_EXT_KEY_DOWN},   {"left", NEBULA_EXT_KEY_LEFT},
        {"right", NEBULA_EXT_KEY_RIGHT}, {"enter", NEBULA_EXT_KEY_ENTER}, {"esc", NEBULA_EXT_KEY_ESCAPE},
        {"tab", NEBULA_EXT_KEY_TAB},     {"space", NEBULA_EXT_KEY_SPACE}, {"backspace", NEBULA_EXT_KEY_BACKSPACE},
        {"home", NEBULA_EXT_KEY_HOME},     {"f2", NEBULA_EXT_KEY_F2}};
    for (const auto& [n, key] : kKeys) {
        if (n == name) {
            return key;
        }
    }
    return 0u;
}

// A step in the settings menu: the longest a plan may let one wait, and how long an open menu may hold the game's start
// with no step to answer it.
constexpr std::int64_t kMenuLimitMs = 10000;

// The hex of non-empty UTF-8 without a NUL, as the runner writes text (a line splits at spaces).
bool from_hex(const std::string& hex, std::string& text) {
    const auto nibble = [](char c) -> int {
        return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
    };
    text.clear();
    bool good = !hex.empty() && hex.size() % 2u == 0u;
    for (std::size_t i = 0; good && i < hex.size(); i += 2u) {
        const int hi = nibble(hex[i]), lo = nibble(hex[i + 1u]);
        good = hi >= 0 && lo >= 0 && (hi != 0 || lo != 0);
        text.push_back(static_cast<char>(hi * 16 + lo));
    }
    return good;
}

// One line of the plan into the state; false and why when it is not a line this host half reads.
bool read_line(const std::string& line, std::string& why) {
    const std::vector<std::string> w = words(line);
    if (w.empty()) {
        return true;
    }
    double value = 0.0;
    if (w[0] == "harness") {
        if (w.size() != 2u || w[1] != "1") {
            why = "a plan for harness " + (w.size() > 1u ? w[1] : std::string("?")) + "; this host half reads 1";
            return false;
        }
        return true;
    }
    if (w[0] == "out") {
        g.out = rest_after(line, 1u);
        if (g.out.empty()) {
            why = "out names no folder";
            return false;
        }
        return true;
    }
    if (w[0] == "clock") {
        if (w.size() != 2u || w[1] != "title") {
            why = "a clock line is `clock title`";
            return false;
        }
        g.clock_title = true;
        return true;
    }
    if (w[0] == "device") {
        if (w.size() != 2u || w[1] != "pad") {
            why = "a device line is `device pad`";
            return false;
        }
        g.as_pad = true;
        return true;
    }
    if (w[0] == "time") {
        if (w.size() != 2u || (w[1] != "real" && w[1] != "steps")) {
            why = "a time line is `time real` or `time steps`";
            return false;
        }
        g.real_time = w[1] == "real";
        return true;
    }
    if (w[0] == "memory") {
        double census = 0.0;
        if ((w.size() != 2u && w.size() != 4u && w.size() != 5u) || !number(w[1], value) || !(value >= 1.0 && value <= 3600.0) ||
            (w.size() >= 4u && (w[2] != "census" || !number(w[3], census) || !(census >= 60.0 && census <= 3600.0))) ||
            (w.size() == 5u && w[4] != "callers")) {
            why = "a memory line is `memory <seconds>`, 1 to 3600, then optionally `census <seconds>`, 60 to 3600, and `callers`";
            return false;
        }
        g.memory_every = value;
        g.census_every = census;
        if (w.size() == 5u && !track_heap_callers()) {
            why = "`callers`: the heap's calls cannot be tallied here (Windows only)";
            return false;
        }
        return true;
    }
    if (w[0] == "paths") {
        // Which path the switched steps' groups draw by: `old`, or `new` then the groups on the new path; none named:
        // every group. A comparison (FRAME-MODEL 2.7.4) is a second run of the same plan with this line.
        if (w.size() < 2u || (w[1] != "old" && w[1] != "new") || (w[1] == "old" && w.size() > 2u)) {
            why = "a paths line is `paths old`, or `paths new [group ...]`";
            return false;
        }
        g.paths = w[1] == "old" ? NEBULA_EXT_PATHS_OLD : NEBULA_EXT_PATHS_NEW;
        g.paths_new = 0u;
        for (std::size_t i = 2; i < w.size(); ++i) {
            const RenderPath::Group group = RenderPath::groupNamed(w[i].c_str());
            if (group == RenderPath::Group_Count) {
                why = "paths: no group is named " + w[i];
                return false;
            }
            g.paths_new |= RenderPath::groupBit(group);
        }
        if (g.paths != NEBULA_EXT_PATHS_OLD && w.size() == 2u) {
            g.paths_new |= RenderPath::everyGroup();
        }
        return true;
    }
    if (w[0] == "bare") {
        g.bare = w.size() == 2u && w[1] == "1";
        return true;
    }
    if (w[0] == "setup") {
        g.setup.push_back(line);
        return true;
    }
    if (w[0] == "step" && w.size() >= 4u && w[1] == "menu") {
        Step s;
        s.number = g.steps.size() + 1u;
        if (!number(w[2], value) || value < 1.0 || value > static_cast<double>(kMenuLimitMs) || value != std::floor(value)) {
            why = "step " + std::to_string(s.number) + ": a menu step waits 1 to " + std::to_string(kMenuLimitMs) + " ms";
            return false;
        }
        s.limit = std::chrono::milliseconds(static_cast<std::int64_t>(value));
        if (w[3] == "do" && w.size() == 5u && from_hex(w[4], s.text)) {
            s.action = Action::Menu;
        } else if (w[3] == "fact" && w.size() == 4u) {
            s.action = Action::MenuFact;
        } else {
            why = "step " + std::to_string(s.number) + ": a menu step is `menu <ms> do <hex>` or `menu <ms> fact`";
            return false;
        }
        g.steps.push_back(std::move(s));
        return true;
    }
    if (w[0] == "step" && w.size() >= 3u) {
        Step s;
        s.number = g.steps.size() + 1u;
        if (w[1] != "after") {
            if (!number(w[1], value) || value < 0.0 || value != std::floor(value)) {
                why = "step " + std::to_string(s.number) + ": at is a frame number";
                return false;
            }
            s.at = static_cast<std::int64_t>(value);
        }
        const std::string& a = w[2];
        s.text = rest_after(line, 3u);
        const std::vector<std::string> args = words(s.text);
        const auto frames_at = [&](std::size_t i) {
            return i < args.size() && number(args[i], value) && value >= 1.0 && value == std::floor(value)
                       ? static_cast<std::int64_t>(value) : std::int64_t{0};
        };
        if (a == "hold" && args.size() == 2u) {
            s.action = Action::Hold;
            std::stringstream names(args[0]);
            std::string n;
            while (std::getline(names, n, '+')) {
                const std::uint32_t bit = button(n);
                if (bit == 0u) {
                    why = "step " + std::to_string(s.number) + ": no button " + n;
                    return false;
                }
                s.buttons |= bit;
            }
            s.frames = frames_at(1u);
        } else if ((a == "stick" || a == "pointer" || a == "look") && args.size() == 3u) {
            s.action = a == "stick" ? Action::Stick : a == "pointer" ? Action::Pointer : Action::Look;
            double x = 0.0, y = 0.0;
            if (!number(args[0], x) || !number(args[1], y)) {
                why = "step " + std::to_string(s.number) + ": " + a + " takes two numbers";
                return false;
            }
            s.x = static_cast<float>(x);
            s.y = static_cast<float>(y);
            s.frames = frames_at(2u);
        } else if (a == "controller" && args.size() >= 2u && number(args[0], value) && value >= 1.0 && value <= 4.0 &&
                   value == std::floor(value)) {
            s.action = Action::Controller;
            s.pad.number = static_cast<std::uint32_t>(value);
            float* const axes[] = {&s.pad.left_x, &s.pad.left_y, &s.pad.right_x, &s.pad.right_y, &s.pad.left_trigger,
                                   &s.pad.right_trigger};
            bool good = false;
            if (args[1] == "plug" && args.size() == 3u) {
                s.device = Step::Device::Plug;
                good = args[2] == "xbox" || args[2] == "nintendo" || args[2] == "playstation";
                s.pad.kind = args[2] == "nintendo" ? NEBULA_EXT_PAD_NINTENDO
                             : args[2] == "playstation" ? NEBULA_EXT_PAD_PLAYSTATION : NEBULA_EXT_PAD_XBOX;
            } else if (args[1] == "unplug" && args.size() == 2u) {
                s.device = Step::Device::Unplug;
                good = true;
            } else if (args[1] == "play" && args.size() == 10u) {
                good = held_buttons(args[2], false, s.pad.buttons);
                for (std::size_t i = 0; i < 6u && good; ++i) {
                    good = number(args[3u + i], value) && value >= (i < 4u ? -1.0 : 0.0) && value <= 1.0;
                    *axes[i] = static_cast<float>(value);
                }
                s.frames = frames_at(9u);
                good = good && s.frames != 0;
            }
            if (!good) {
                why = "step " + std::to_string(s.number) + ": not a controller step: " + s.text;
                return false;
            }
            g.plays_devices = true;
        } else if (a == "mouse" && !args.empty()) {
            s.action = Action::Mouse;
            bool good = args.size() == 1u && (args[0] == "plug" || args[0] == "unplug");
            s.device = args[0] == "plug" ? Step::Device::Plug : args[0] == "unplug" ? Step::Device::Unplug : Step::Device::Play;
            double y = 0.0;
            if (args.size() == 5u && args[0] == "play") {
                good = number(args[1], value) && number(args[2], y) && held_buttons(args[3], true, s.key);
                s.x = static_cast<float>(value);
                s.y = static_cast<float>(y);
                s.frames = frames_at(4u);
                good = good && s.frames != 0;
            }
            if (!good) {
                why = "step " + std::to_string(s.number) + ": not a mouse step: " + s.text;
                return false;
            }
            g.plays_devices = true;
        } else if (a == "shake" && args.size() == 1u) {
            s.action = Action::Shake;
            s.frames = frames_at(0u);
        } else if (a == "key" && args.size() == 1u) {
            s.action = Action::Key;
            s.key = menu_key(args[0]);
            if (s.key == 0u) {
                why = "step " + std::to_string(s.number) + ": no key " + args[0];
                return false;
            }
        } else if ((a == "text" || a == "settings_row") && args.size() == 1u) {
            // The runner writes the text (a settings row's label) as hex of its UTF-8 (a line splits at spaces).
            s.action = a == "text" ? Action::Text : Action::SettingsRow;
            const bool good = from_hex(args[0], s.text);
            if (!good) {
                why = "step " + std::to_string(s.number) + ": " + a + " takes the hex of non-empty UTF-8";
                return false;
            }
        } else if (a == "settings" && args.size() == 1u) {
            // Revision 6: the host's own Settings opened on that page (the runner gives its number).
            s.action = Action::Settings;
            if (!number(args[0], value) || value < 0.0 || value > 255.0 || value != std::floor(value)) {
                why = "step " + std::to_string(s.number) + ": settings takes a page number";
                return false;
            }
            s.key = static_cast<std::uint32_t>(value);
        } else if (a == "picture" && args.size() == 1u) {
            s.action = Action::Picture;
        } else if (a == "display_picture" && args.size() == 2u) {
            // The next picture of a mod's second screen or window: its name, and which one (0 to 2).
            s.action = Action::Picture;
            if (!number(args[1], value) || value < 0.0 || value > 2.0 || value != std::floor(value)) {
                why = "step " + std::to_string(s.number) + ": display_picture takes a name and a display, 0 to 2";
                return false;
            }
            s.key = static_cast<std::uint32_t>(value) + 1u;
            s.text = args[0];
        } else if (a == "display_event" && args.size() == 11u) {
            // A pointer of a mod's second screen or window: the output, the event's kind, x, y, value, finger,
            // pressure, flags, the wheel's two and the buttons (the runner writes NebulaOutputEvent's own numbers).
            s.action = Action::DisplayEvent;
            double v[11] = {};
            bool good = true;
            for (std::size_t i = 0; i < 11u && good; ++i) {
                good = number(args[i], v[i]);
            }
            if (!good || v[0] < 0.0 || v[0] > 2.0) {
                why = "step " + std::to_string(s.number) + ": not a display_event step";
                return false;
            }
            s.event.output = static_cast<std::uint32_t>(v[0]);
            s.event.kind = static_cast<std::uint32_t>(v[1]);
            s.event.x = static_cast<float>(v[2]);
            s.event.y = static_cast<float>(v[3]);
            s.event.value = static_cast<std::uint64_t>(v[4]);
            s.event.finger = static_cast<std::uint32_t>(v[5]);
            s.event.pressure = static_cast<float>(v[6]);
            s.event.flags = static_cast<std::uint32_t>(v[7]);
            s.event.wheel_x = static_cast<float>(v[8]);
            s.event.wheel_y = static_cast<float>(v[9]);
            s.event.buttons = static_cast<std::uint32_t>(v[10]);
        } else if (a == "between" && args.size() == 1u) {
            s.action = Action::Between;
        } else if (a == "wait" && args.empty()) {
            s.action = Action::Wait;
        } else if (a == "end" && args.empty()) {
            s.action = Action::End;
        } else if (a == "game" && !args.empty()) {
            s.action = Action::Game;
        } else if (a == "take_out" && args.size() == 2u && (args[1] == "1" || args[1] == "0")) {
            // Revision 7 (reload.md 2, G-RL4): a running mod taken out; 1: the next step waits for takeout.<id>.
            s.action = Action::TakeOut;
            s.mod = args[0];
            s.wait_fact = args[1] == "1";
        } else if (a == "reload" && args.size() == 2u && (args[1] == "1" || args[1] == "0")) {
            // A running mod's code reloaded from its installed folder (reload.md 4); 1: the next step waits for
            // reload.<id>.
            s.action = Action::Reload;
            s.mod = args[0];
            s.wait_fact = args[1] == "1";
        } else if (a == "forget" && args.size() == 1u) {
            // The Mods page's FORGET of a removed mod (services/mods.md 8), as the player chooses it.
            s.action = Action::Forget;
            s.mod = args[0];
        } else if (a == "window" && args.size() == 2u) {
            // The window's inside resized to width x height pixels, as the player drags it.
            double height = 0.0;
            if (!number(args[0], value) || !number(args[1], height) || value < 1.0 || height < 1.0 || value > 65535.0 ||
                height > 65535.0 || value != std::floor(value) || height != std::floor(height)) {
                why = "step " + std::to_string(s.number) + ": window takes a width and a height in pixels, 1 to 65535";
                return false;
            }
            s.action = Action::Window;
            s.width = static_cast<std::uint32_t>(value);
            s.height = static_cast<std::uint32_t>(height);
        } else if (a == "lose_device" && args.empty()) {
            // The graphics device lost at the renderer's next frame, as a driver reset loses it.
            s.action = Action::LoseDevice;
        } else {
            why = "step " + std::to_string(s.number) + ": not an action this host half knows: " + a;
            return false;
        }
        if ((s.action == Action::Hold || s.action == Action::Stick || s.action == Action::Shake || s.action == Action::Pointer ||
             s.action == Action::Look) &&
            s.frames == 0) {
            why = "step " + std::to_string(s.number) + ": frames is a whole number from 1";
            return false;
        }
        g.steps.push_back(std::move(s));
        return true;
    }
    if ((w[0] == "cond" || w[0] == "timeout") && !g.steps.empty() && !g.steps.back().at && g.steps.back().action != Action::Menu) {
        Step& s = g.steps.back();
        if (s.action == Action::MenuFact && (w[0] == "timeout" || w.size() < 2u || w[1] != "fact")) {
            why = "step " + std::to_string(s.number) + ": a menu step waits for facts, for its own time";
            return false;
        }
        if (w[0] == "timeout") {
            if (w.size() != 2u || !number(w[1], value) || value < 1.0 || value != std::floor(value)) {
                why = "step " + std::to_string(s.number) + ": timeout is a whole number of frames";
                return false;
            }
            s.timeout = static_cast<std::int64_t>(value);
            return true;
        }
        Cond c;
        c.source = rest_after(line, 1u);
        if (w.size() >= 3u && w[1] == "log") {
            c.log = true;
            try {
                c.pattern = std::regex(rest_after(line, 2u), std::regex::ECMAScript);
            } catch (const std::regex_error&) {
                why = "step " + std::to_string(s.number) + ": the log pattern is not a regular expression";
                return false;
            }
        } else if (w.size() >= 5u && (w[1] == "fact" || w[1] == "next")) {
            c.next = w[1] == "next";
            c.key = w[2];
            c.op = w[3];
            // Every check an after step can make (the runner's FACT_OPS but count, a check of the whole run): any other
            // would never hold, so it is refused here by name.
            static const char* const ops[] = {"is", "is_not", "less", "at_most", "more", "at_least", "near", "exists", "absent", "has"};
            if (std::none_of(std::begin(ops), std::end(ops), [&](const char* op) { return c.op == op; })) {
                why = "step " + std::to_string(s.number) + ": the half has no check \"" + c.op + "\"";
                return false;
            }
            if (w[4] != "-") {
                double within = 0.0;
                if (!number(w[4], within)) {
                    why = "step " + std::to_string(s.number) + ": within is a number";
                    return false;
                }
                c.within = within;
            }
            const std::optional<Json> v = parse(rest_after(line, 5u));
            if (!v) {
                why = "step " + std::to_string(s.number) + ": the condition's value is not JSON";
                return false;
            }
            c.value = *v;
        } else {
            why = "step " + std::to_string(s.number) + ": a cond is `fact <key> <op> <within|-> <JSON>` or `log <pattern>`";
            return false;
        }
        s.conds.push_back(std::move(c));
        return true;
    }
    why = "not a plan line: " + line;
    return false;
}

// `has`: every member of `want` is in `actual` (an object) with the same value; a member that is an object is itself
// had, member by member (the runner's has_value). A name given twice counts its last value, as equal() does.
bool has(const Json& actual, const Json& want) {
    if (actual.kind != Json::Object || want.kind != Json::Object) {
        return false;
    }
    const auto last = [](const Json& o, const std::string& name) -> const Json* {
        const Json* found = nullptr;
        for (const auto& [n, value] : o.members) {
            if (n == name) found = &value;
        }
        return found;
    };
    for (const auto& [name, value] : want.members) {
        const Json* const wanted = last(want, name);
        const Json* const other = last(actual, name);
        if (other == nullptr) {
            return false;
        }
        if (wanted->kind == Json::Object ? !has(*other, *wanted) : !equal(*other, *wanted)) {
            return false;
        }
    }
    return true;
}

// Whether a fact condition holds on the newest value: a value written before the wait began counts as one written
// during it (`exists`, `has` and the rest hold at once); only `next` asks for a write after the wait began.
bool holds(const Cond& c) {
    const auto found = g.latest.find(c.key);
    if (c.op == "absent") {
        return found == g.latest.end();
    }
    if (found == g.latest.end()) {
        return false;
    }
    if (c.op == "exists") {
        return true;
    }
    const std::optional<Json> v = parse(found->second);
    if (!v) {
        return false;
    }
    if (c.op == "is") {
        return equal(*v, c.value);
    }
    if (c.op == "is_not") {
        return !equal(*v, c.value);
    }
    if (c.op == "has") {
        return has(*v, c.value);
    }
    if (c.op == "near") {
        const double within = c.within.value_or(0.0);
        if (v->kind == Json::Number && c.value.kind == Json::Number) {
            return std::fabs(v->number - c.value.number) <= within;
        }
        if (v->kind == Json::Array && c.value.kind == Json::Array && v->items.size() == c.value.items.size()) {
            double sum = 0.0;
            for (std::size_t i = 0; i < v->items.size(); ++i) {
                if (v->items[i].kind != Json::Number || c.value.items[i].kind != Json::Number) {
                    return false;
                }
                const double d = v->items[i].number - c.value.items[i].number;
                sum += d * d;
            }
            return std::sqrt(sum) <= within;
        }
        return false;
    }
    if (v->kind != Json::Number || c.value.kind != Json::Number) {
        return false;
    }
    if (c.op == "less") {
        return v->number < c.value.number;
    }
    if (c.op == "at_most") {
        return v->number <= c.value.number;
    }
    if (c.op == "more") {
        return v->number > c.value.number;
    }
    if (c.op == "at_least") {
        return v->number >= c.value.number;
    }
    return false;
}

void run_step(Step& s, std::int64_t now) {
    g.since_step.clear();
    switch (s.action) {
    case Action::Hold: g.inputs.push_back({now, s.frames, s.buttons, false, false, false, false, 0.0f, 0.0f}); break;
    case Action::Controller: {
        // Plugged in by number, the newest last; a number already in is plugged in again, as its newest.
        const auto there = std::find_if(g.pads.begin(), g.pads.end(), [&](const NebulaExtensionPad& p) { return p.number == s.pad.number; });
        if (s.device == Step::Device::Play) {
            if (there == g.pads.end()) {
                finish("harness-error", "step " + std::to_string(s.number) + ": controller " + std::to_string(s.pad.number) + " is not plugged in");
                return;
            }
            g.played.push_back({now, s.frames, s.pad, 0.0f, 0.0f, 0u});
            break;
        }
        if (there != g.pads.end()) {
            g.pads.erase(there);
        }
        std::erase_if(g.played, [&](const Played& p) { return p.pad.number == s.pad.number; });
        if (s.device == Step::Device::Plug) {
            g.pads.push_back(s.pad);
        }
        break;
    }
    case Action::Mouse:
        if (s.device == Step::Device::Play) {
            if (!g.mouse) {
                finish("harness-error", "step " + std::to_string(s.number) + ": no mouse is plugged in");
                return;
            }
            g.played.push_back({now, s.frames, {}, s.x * 2.0f - 1.0f, s.y * 2.0f - 1.0f, s.key});
            break;
        }
        g.mouse = s.device == Step::Device::Plug;
        std::erase_if(g.played, [](const Played& p) { return p.pad.number == 0u; });
        break;
    case Action::Shake: g.inputs.push_back({now, s.frames, 0u, true, false, false, false, 0.0f, 0.0f}); break;
    case Action::Stick: g.inputs.push_back({now, s.frames, 0u, false, true, false, false, s.x, s.y}); break;
    // The plan's pointer is in 0..1 of the screen; the host's in -1..1.
    case Action::Pointer: g.inputs.push_back({now, s.frames, 0u, false, false, true, false, s.x * 2.0f - 1.0f, s.y * 2.0f - 1.0f}); break;
    // Degrees a game frame, x right and y up, as the host takes them.
    case Action::Look: g.inputs.push_back({now, s.frames, 0u, false, false, false, true, s.x, s.y}); break;
    case Action::Key:
        if (g.host == nullptr || g.host->menu_key == nullptr) {
            finish("harness-error", "step " + std::to_string(s.number) + ": this host takes no menu keys");
            return;
        }
        ask_host([&] { g.host->menu_key(g.host->host, s.key); });
        break;
    case Action::Window:
        if (g.host == nullptr || g.host->resize_window == nullptr) {
            finish("harness-error", "step " + std::to_string(s.number) + ": this host cannot size its window");
            return;
        }
        ask_host([&] { g.host->resize_window(g.host->host, s.width, s.height); });
        break;
    case Action::DisplayEvent:
        if (g.host == nullptr || g.host->size < offsetof(NebulaHostForExtension, display_event) + sizeof(g.host->display_event) ||
            g.host->display_event == nullptr) {
            finish("harness-error", "step " + std::to_string(s.number) + ": this host has no displays");
            return;
        }
        ask_host([&] { g.host->display_event(g.host->host, &s.event); });
        break;
    case Action::LoseDevice:
        if (g.host == nullptr || g.host->lose_gpu_device == nullptr) {
            finish("harness-error", "step " + std::to_string(s.number) + ": this host cannot lose its graphics device");
            return;
        }
        ask_host([&] { g.host->lose_gpu_device(g.host->host); });
        break;
    case Action::Text:
        if (g.host == nullptr || g.host->size < offsetof(NebulaHostForExtension, type_text) + sizeof(g.host->type_text) ||
            g.host->type_text == nullptr) {
            finish("harness-error", "step " + std::to_string(s.number) + ": this host has no text entry");
            return;
        }
        ask_host([&] { g.host->type_text(g.host->host, s.text.c_str()); });
        break;
    case Action::Settings:
        if (g.host == nullptr || g.host->size < offsetof(NebulaHostForExtension, open_settings) + sizeof(g.host->open_settings) ||
            g.host->open_settings == nullptr) {
            finish("harness-error", "step " + std::to_string(s.number) + ": this host cannot open its Settings");
            return;
        }
        ask_host([&] { g.host->open_settings(g.host->host, s.key); });
        break;
    case Action::SettingsRow:
        if (g.host == nullptr ||
            g.host->size < offsetof(NebulaHostForExtension, choose_settings_row) + sizeof(g.host->choose_settings_row) ||
            g.host->choose_settings_row == nullptr) {
            finish("harness-error", "step " + std::to_string(s.number) + ": this host cannot choose a Settings row");
            return;
        }
        if (ask_host([&] { return g.host->choose_settings_row(g.host->host, s.text.c_str()); }) == 0u) {
            finish("fail", "step " + std::to_string(s.number) + ": the open Settings page has no row " + s.text);
            return;
        }
        break;
    case Action::Picture: g.pictures.push_back({g.game_frame, s.text, false, s.key}); break;
    case Action::Between: g.pictures.push_back({g.game_frame, s.text, true}); break;
    case Action::Menu:
    case Action::MenuFact: return;  // run_menu_step's
    case Action::Wait: break;
    case Action::End:
        // A picture asked before the end and not yet taken (the render thread draws behind the game) is the run's
        // too: the run ends when a present takes the last one (picture_path), its end the end step's frame.
        if (!g.pictures.empty()) {
            g.end_at = now;
            break;
        }
        finish({}, {});
        return;
    case Action::Game:
        s.waiting = true;
        g.game_queue.push_back(s.number);
        return;  // done when the game half answers
    case Action::TakeOut: {
        if (g.host == nullptr || g.host->size < offsetof(NebulaHostForExtension, take_out_mod) + sizeof(g.host->take_out_mod) ||
            g.host->take_out_mod == nullptr) {
            finish("harness-error", "step " + std::to_string(s.number) + ": this host cannot take a mod out");
            return;
        }
        const auto seen = g.writes.find("takeout." + s.mod);
        s.writes_before = seen != g.writes.end() ? seen->second : 0u;
        ask_host([&] { g.host->take_out_mod(g.host->host, s.mod.c_str()); });
        if (s.wait_fact) {
            s.waiting = true;
            s.wait_from = now;
            return;  // done when takeout.<id> is written again
        }
        break;
    }
    case Action::Reload: {
        if (g.host == nullptr || g.host->size < offsetof(NebulaHostForExtension, reload_mod) + sizeof(g.host->reload_mod) ||
            g.host->reload_mod == nullptr) {
            finish("harness-error", "step " + std::to_string(s.number) + ": this host cannot reload a mod");
            return;
        }
        const auto seen = g.writes.find("reload." + s.mod);
        s.writes_before = seen != g.writes.end() ? seen->second : 0u;
        ask_host([&] { g.host->reload_mod(g.host->host, s.mod.c_str()); });
        if (s.wait_fact) {
            s.waiting = true;
            s.wait_from = now;
            return;  // done when reload.<id> is written again
        }
        break;
    }
    case Action::Forget:
        if (g.host == nullptr || g.host->size < offsetof(NebulaHostForExtension, forget_mod) + sizeof(g.host->forget_mod) ||
            g.host->forget_mod == nullptr) {
            finish("harness-error", "step " + std::to_string(s.number) + ": this host cannot forget a mod");
            return;
        }
        ask_host([&] { g.host->forget_mod(g.host->host, s.mod.c_str()); });
        break;
    }
    s.done = true;
}

// --- The service the game half asks ------------------------------------------------------------------------------

// Revision 1.2: the threads thread_start made, joined when the process ends (join_threads).
std::mutex g_threads_lock;
std::vector<std::thread> g_threads;

// Revision 1.2: fn(user) on a thread of its own; the game goes on.
std::int32_t service_thread_start(void (*fn)(void*), void* user) {
    if (fn == nullptr) {
        return 0;
    }
    try {
        std::lock_guard<std::mutex> hold(g_threads_lock);
        g_threads.emplace_back(fn, user);
        return 1;
    } catch (const std::system_error&) {
        if (g.log != nullptr) {
            g.log("harness: thread_start: no thread could be made");
        }
        return 0;
    }
}

// Revision 1.1: fn(user) on a thread of its own; the game thread waits until it ends.
std::int32_t service_other_thread(void (*fn)(void*), void* user) {
    if (fn == nullptr) {
        return 0;
    }
    try {
        std::thread worker(fn, user);
        worker.join();
        return 1;
    } catch (const std::system_error&) {
        if (g.log != nullptr) {
            g.log("harness: other_thread: no thread could be made");
        }
        return 0;
    }
}

const char* service_next() {
    std::lock_guard<std::recursive_mutex> hold(g_lock);
    g.given.clear();
    g.given_step = 0u;
    g.given_frame_line = false;
    if (g.finished) {
        return nullptr;
    }
    if (!g.base) {
        // No setup before the title screen: during the game's system setup the save's current file
        // (SaveDataHandleSequence::initAfterResourceLoaded) and the scenario list
        // (GameSystemSceneController::initAfterSystemArchiveLoaded) do not exist yet.
        if (!g.title_seen || g.setup_given || g.next_setup >= g.setup.size()) {
            return nullptr;
        }
        g.setup_given = true;
        g.given = g.setup[g.next_setup];
        return g.given.c_str();
    }
    const std::int64_t now = test_frame();
    if (now != g.frame_sent) {
        g.frame_sent = now;
        g.given = "frame " + std::to_string(now);
        g.given_frame_line = true;
        return g.given.c_str();
    }
    if (g.game_queue.empty()) {
        return nullptr;
    }
    g.given_step = g.game_queue.front();
    g.given = g.steps[g.given_step - 1u].text;
    return g.given.c_str();
}

void service_done(std::int32_t ok, const char* why) {
    std::lock_guard<std::recursive_mutex> hold(g_lock);
    if (g.finished) {
        return;
    }
    const std::string reason = why != nullptr ? why : "";
    if (g.given_frame_line) {
        g.given_frame_line = false;
        if (ok <= 0) {
            finish("harness-error", "the game half did not take the frame line: " + reason);
        }
        return;
    }
    if (!g.base) {
        if (!g.setup_given) {
            return;
        }
        const std::string item = g.setup[g.next_setup];
        g.setup_given = false;
        ++g.next_setup;
        if (ok <= 0) {
            finish("setup-failed", item.substr(6) + ": " + reason);
            return;
        }
        if (item == "setup done") {
            g.setup_finished = true;
            if (!g.clock_title || g.title_seen) {
                set_base(g.game_frame + 1u);  // the game half answers after the game's update: frame 0 is the next one
            }
        }
        return;
    }
    if (g.given_step == 0u || g.game_queue.empty() || g.game_queue.front() != g.given_step) {
        return;
    }
    g.game_queue.pop_front();
    Step& s = g.steps[g.given_step - 1u];
    s.waiting = false;
    s.done = true;
    if (ok == 0) {
        finish("fail", "step " + std::to_string(s.number) + " (" + s.text + "): " + reason);
    } else if (ok < 0) {
        // Revision 7: the player or a live object the step names is not there.
        finish("setup-failed", "step " + std::to_string(s.number) + " (" + s.text + "): " + reason);
    }
}

void service_fact(const char* key, const char* json) {
    if (key == nullptr || json == nullptr) {
        return;
    }
    const std::string k = key;
    write_fact(k, json, k == "setup.done" ? std::optional<std::int64_t>(0) : std::nullopt);
}

}  // namespace

bool start(const NebulaHostForExtension* host, const std::string& plan, void (*log)(const std::string&), void (*quit)()) {
    if (plan.empty()) {
        return false;
    }
    g.host = host;
    g.log = log;
    g.quit = quit;
    g.on = true;
    std::ifstream in(plan, std::ios::binary);
    if (!in) {
        log("harness: the plan cannot be read: " + plan);
        finish("harness-error", "the plan cannot be read");
        return false;
    }
    std::string line, why;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (!read_line(line, why)) {
            break;
        }
    }
    // A line that does not read is the reason given, not what its missing rest makes of the plan after it.
    const std::string unread = why;
    if (g.out.empty() && why.empty()) {
        why = "the plan has no out line";
    }
    if (!g.out.empty()) {
        g.facts.open(g.out + "/facts.jsonl", std::ios::binary | std::ios::trunc);
        if (!g.facts.is_open()) {
            why = "facts.jsonl cannot be written in " + g.out;
        }
    }
    if (g.bare && !g.setup.empty()) {
        why = "a bare plan has setup lines";
    }
    std::size_t ends = 0u;
    for (const Step& s : g.steps) {
        ends += s.action == Action::End ? 1u : 0u;
        if (g.bare && s.action == Action::Game) {
            why = "a bare plan has a game step";
        }
        if (!s.at && s.conds.empty() && s.action != Action::Menu) {
            why = "step " + std::to_string(s.number) + (s.in_menu() ? " waits for no fact" : " is an after step with no cond");
        }
    }
    if (why.empty() && ends != 1u) {
        why = "the plan has " + std::to_string(ends) + " end steps; it needs exactly one";
    }
    if (!unread.empty()) {
        why = unread;
    }
    if (!why.empty()) {
        log("harness: " + why);
        finish("harness-error", why);
        return false;
    }
    g_service.size = sizeof(LumaHarness);
    g_service.next = service_next;
    g_service.done = service_done;
    g_service.fact = service_fact;
    g_service.other_thread = service_other_thread;
    g_service.thread_start = service_thread_start;
    log("harness: plan read: " + std::to_string(g.setup.size()) + " setup lines, " + std::to_string(g.steps.size()) + " steps");
    return true;
}

bool on() {
    return g.on;
}

void join_threads() {
    std::vector<std::thread> threads;
    {
        std::lock_guard<std::mutex> hold(g_threads_lock);
        threads.swap(g_threads);
    }
    for (std::thread& t : threads) {
        if (t.joinable()) {
            t.join();
        }
    }
}

// `memory <seconds>`: the process's own memory at frame 0 and each given seconds of wall time after it (a run that
// falls behind writes one fact, not the ones it missed). bytes is null where the system does not say.
static void sample_memory() {
    if (g.memory_every <= 0.0) {
        return;
    }
    const std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now();
    if (!g.memory_start) {
        g.memory_start = now;
    }
    const double seconds = std::chrono::duration<double>(now - *g.memory_start).count();
    if (seconds < g.memory_next) {
        return;
    }
    while (g.memory_next <= seconds) {
        g.memory_next += g.memory_every;
    }
    const std::optional<std::uint64_t> bytes = process_private_bytes();
    const std::optional<std::uint64_t> video = process_video_bytes();  // what private bytes do not see (P-376)
    const std::optional<HeapBytes> heaps = process_heap_bytes();      // whose private bytes they are (P-343)
    char at[32];
    std::snprintf(at, sizeof(at), "%.3f", seconds);
    write_fact("process.memory", std::string("{\"seconds\":") + at + ",\"bytes\":" +
                                     (bytes ? std::to_string(*bytes) : std::string("null")) + ",\"video\":" +
                                     (video ? std::to_string(*video) : std::string("null")) + ",\"heap\":" +
                                     (heaps ? std::to_string(heaps->own) : std::string("null")) + ",\"heaps_other\":" +
                                     (heaps ? std::to_string(heaps->other) : std::string("null")) + ",\"heap_allocated\":" +
                                     (heaps ? std::to_string(heaps->own_allocated) : std::string("null")) + "}");
    if (g.census_every > 0.0 && seconds >= g.census_next) {
        while (g.census_next <= seconds) {
            g.census_next += g.census_every;
        }
        if (const std::optional<std::string> census = process_heap_census()) {
            const std::optional<std::string> vm = process_vm_census();
            const std::optional<std::string> callers = heap_callers_census();
            write_fact("process.heap_census", "{\"seconds\":" + std::string(at) + ",\"heap\":" + *census +
                                                  (vm ? ",\"vm\":" + *vm : std::string()) +
                                                  (callers ? ",\"callers\":" + *callers : std::string()) + "}");
        }
    }
}

// What the menu shows, for a reason; asks the host for nothing else.
static std::string menu_shown(const char* step = "shown", std::uint32_t* result = nullptr) {
    if (g.host == nullptr || g.host->size < offsetof(NebulaHostForExtension, menu_step) + sizeof(g.host->menu_step) ||
        g.host->menu_step == nullptr) {
        if (result != nullptr) *result = 2u;
        return "this host takes no steps in its settings menu";
    }
    std::vector<char> shown(8192u, '\0');
    const std::uint32_t done =
        ask_host([&] { return g.host->menu_step(g.host->host, step, shown.data(), static_cast<std::uint32_t>(shown.size())); });
    if (result != nullptr) *result = done;
    return shown.data();
}

// A menu step asked for this frame: done, or its time is up and the run ends there with what the menu shows.
static void run_menu_step(Step& s) {
    const std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now();
    if (!s.menu_from) s.menu_from = now;
    const auto waited = std::chrono::duration_cast<std::chrono::milliseconds>(now - *s.menu_from);
    std::string did, shown;
    bool done = false;
    const std::size_t lines_before = g.log_lines;
    if (s.action == Action::Menu) {
        did = s.text;
        std::replace(did.begin(), did.end(), '\t', ' ');
        std::uint32_t result = 0u;
        shown = menu_shown(s.text.c_str(), &result);
        if (result == 2u) {
            finish("harness-error", "step " + std::to_string(s.number) + ": " + shown);
            return;
        }
        done = result == 1u;
    } else {
        for (const Cond& c : s.conds) did += (did.empty() ? "" : "; ") + c.source;
        done = std::all_of(s.conds.begin(), s.conds.end(), [](const Cond& c) { return holds(c); });
        if (!done) shown = menu_shown();
    }
    if (g.finished) {
        return;  // ended by another thread while the host was asked
    }
    if (done) {
        s.done = true;
        // The lines written while the host did it are the next step's to wait for.
        const std::size_t newer = std::min(g.log_lines - lines_before, g.since_step.size());
        g.since_step.erase(g.since_step.begin(), g.since_step.end() - static_cast<std::ptrdiff_t>(newer));
        write_fact("menu.step", "{\"step\":" + std::to_string(s.number) + ",\"did\":" + json_string(did) + ",\"ms\":" +
                                    std::to_string(waited.count()) + "}");
    } else if (waited >= s.limit) {
        finish("fail", "step " + std::to_string(s.number) + " (" + did + ") was not done in " + std::to_string(s.limit.count()) +
                           " ms: " + shown);
    }
}

// Frame 0 waits for the title screen, and the start waits under an open menu for the player's answer. With no step left
// to give it, the run would stand there until its limit: it ends after 10 s and says what the menu shows.
static void watch_held_start() {
    const bool open = g.host != nullptr && g.host->menu_open != nullptr &&
                      ask_host([&] { return g.host->menu_open(g.host->host); }) != NEBULA_EXT_MENU_NONE;
    if (!open || g.title_seen) {
        g.held_from.reset();
        return;
    }
    const std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now();
    if (!g.held_from) g.held_from = now;
    if (now - *g.held_from >= std::chrono::milliseconds(kMenuLimitMs)) {
        finish("fail", "the settings menu has held the game's start for 10 s and no menu step answers it: " + menu_shown());
    }
}

void frame(std::uint64_t game_frames) {
    std::lock_guard<std::recursive_mutex> hold(g_lock);
    if (!g.on || g.finished) {
        return;
    }
    g.game_frame = game_frames;
    if (!g.base && (g.bare || g.setup_finished) && (!g.clock_title || g.title_seen)) {
        set_base(game_frames);
    }
    if (!g.base) {
        // Only the menu's steps run here, those the plan begins with. One that opens the menu waits for frame 0: the game
        // closes a menu asked for while it starts.
        const auto next = std::find_if(g.steps.begin(), g.steps.end(), [](const Step& s) { return !s.done; });
        if (next != g.steps.end() && next->in_menu() && next->text.rfind("menu\t", 0u) != 0u) {
            g.held_from.reset();
            run_menu_step(*next);
        } else {
            watch_held_start();
        }
        return;
    }
    const std::int64_t now = test_frame();
    sample_memory();
    bool before_done = true;      // every step written before this one has run
    bool game_waiting = false;    // a game step written before this one is not answered yet
    bool menu_waiting = false;    // a menu step written before this one is not done yet
    for (Step& s : g.steps) {
        if (g.finished) {
            return;
        }
        if (s.in_menu()) {
            // One a frame: the game draws what a step changed before the next one looks at it.
            if (!s.done) {
                if (before_done) run_menu_step(s);
                menu_waiting = true;
            }
            before_done = before_done && s.done && !menu_waiting;
            continue;
        }
        if (s.waiting && (s.action == Action::TakeOut || s.action == Action::Reload)) {
            // G-RL4: the next step runs once the mod's library is closed (takeout.<id> written), or its reload ended
            // (reload.<id>), within 600 frames.
            const bool taking = s.action == Action::TakeOut;
            const std::string key = (taking ? "takeout." : "reload.") + s.mod;
            const auto seen = g.writes.find(key);
            if (seen != g.writes.end() && seen->second > s.writes_before) {
                s.waiting = false;
                s.done = true;
            } else if (now - s.wait_from > 600) {
                finish("setup-failed", "step " + std::to_string(s.number) + " (" + (taking ? "take_out " : "reload ") + s.mod + "): " + key +
                                           " was not written within 600 frames; the log's last line: " + g.last_log);
                return;
            }
        }
        if (!s.done && !s.waiting) {
            if (s.at) {
                // A take-out waits for the game steps written before it: the mod does what they ask before it goes,
                // and is out before the next frame's events (reload.md 2; 2114, 2234 at one frame).
                if (*s.at <= now && !menu_waiting && ((s.action != Action::TakeOut && s.action != Action::Reload) || !game_waiting)) {
                    run_step(s, now);
                }
            } else if (before_done) {
                if (!s.armed) {
                    s.armed = now;
                    for (Cond& c : s.conds) {
                        const auto written = g.writes.find(c.key);
                        c.writes_at_arm = written != g.writes.end() ? written->second : 0u;
                    }
                    // A log line written since the step before ran meets a log condition as one written from now.
                    for (auto it = s.conds.begin(); it != s.conds.end();) {
                        const bool met = it->log && std::any_of(g.since_step.begin(), g.since_step.end(), [&](const std::string& line) {
                                             return std::regex_search(line, it->pattern);
                                         });
                        it = met ? s.conds.erase(it) : it + 1;
                    }
                }
                bool all = true;
                for (const Cond& c : s.conds) {
                    const auto written = g.writes.find(c.key);
                    const bool fresh = !c.next || (written != g.writes.end() && written->second > c.writes_at_arm);
                    all = all && (c.log ? false : fresh && holds(c));
                }
                // A log condition is met by log_line (it clears the cond); none left means met.
                for (const Cond& c : s.conds) {
                    if (c.log) {
                        all = false;
                    }
                }
                if (all) {
                    run_step(s, now);
                } else if (now - *s.armed > s.timeout) {
                    std::string conds;
                    for (const Cond& c : s.conds) {
                        conds += (conds.empty() ? "" : "; ") + c.source;
                    }
                    finish("fail", "step " + std::to_string(s.number) + ": its after (" + conds + ") did not hold within " +
                                       std::to_string(s.timeout) + " frames");
                    return;
                }
            }
        }
        before_done = before_done && s.done;
        game_waiting = game_waiting || (s.waiting && s.action == Action::Game);
    }
}

void controls(std::uint64_t game_frames, NebulaExtensionControls* out) {
    std::lock_guard<std::recursive_mutex> hold(g_lock);
    if (!g.on || !g.base || out == nullptr) {
        return;
    }
    const std::int64_t now = static_cast<std::int64_t>(game_frames) - static_cast<std::int64_t>(*g.base);
    for (const Input& i : g.inputs) {
        if (now < i.start || now - i.start >= i.frames) {
            continue;
        }
        out->buttons |= i.buttons;
        if (i.shake) {
            out->shake = 1u;
        }
        if (i.stick) {
            out->has_stick = 1u;
            out->stick_x = i.x;
            out->stick_y = i.y;
        }
        if (i.pointer) {
            out->has_pointer = 1u;
            out->pointer_x = i.x;
            out->pointer_y = i.y;
        }
        if (i.look) {
            out->has_look = 1u;
            out->look_x = i.x;
            out->look_y = i.y;
        }
    }
}

std::uint32_t devices(std::uint64_t game_frames, NebulaExtensionDevices* out) {
    std::lock_guard<std::recursive_mutex> hold(g_lock);
    if (!g.on || !g.plays_devices || out == nullptr) {
        return 0u;
    }
    *out = {};
    out->has_mouse = g.mouse ? 1u : 0u;
    for (const NebulaExtensionPad& pad : g.pads) {
        if (out->pad_count < 4u) {
            out->pads[out->pad_count++] = pad;
        }
    }
    const std::int64_t now = g.base ? static_cast<std::int64_t>(game_frames) - static_cast<std::int64_t>(*g.base) : -1;
    const auto further = [](float a, float b) { return std::fabs(b) > std::fabs(a) ? b : a; };
    for (const Played& p : g.played) {
        if (now < p.start || now - p.start >= p.frames) {
            continue;
        }
        if (p.pad.number == 0u) {
            g.mouse_x = p.x;
            g.mouse_y = p.y;
            out->mouse_buttons |= p.mouse_buttons;
            continue;
        }
        for (std::uint32_t i = 0; i < out->pad_count; ++i) {
            NebulaExtensionPad& pad = out->pads[i];
            if (pad.number != p.pad.number) {
                continue;
            }
            pad.buttons |= p.pad.buttons;
            pad.left_x = further(pad.left_x, p.pad.left_x);
            pad.left_y = further(pad.left_y, p.pad.left_y);
            pad.right_x = further(pad.right_x, p.pad.right_x);
            pad.right_y = further(pad.right_y, p.pad.right_y);
            pad.left_trigger = further(pad.left_trigger, p.pad.left_trigger);
            pad.right_trigger = further(pad.right_trigger, p.pad.right_trigger);
        }
    }
    out->mouse_x = g.mouse_x;
    out->mouse_y = g.mouse_y;
    return 1u;
}

void pad_motor(std::uint32_t controller, std::uint8_t strength) {
    std::lock_guard<std::recursive_mutex> hold(g_lock);
    if (g.on && !g.finished) {
        write_fact("input.motor2", "{\"controller\":" + std::to_string(controller) + ",\"strength\":" + std::to_string(strength) + "}");
    }
}

std::uint32_t render_paths(std::uint64_t, std::uint32_t* new_groups) {
    std::lock_guard<std::recursive_mutex> hold(g_lock);
    *new_groups = g.on ? g.paths_new : 0u;
    return g.on ? g.paths : NEBULA_EXT_PATHS_DEFAULT;
}

const char* picture_path(std::uint64_t game_frame, std::uint32_t kind) {
    std::lock_guard<std::recursive_mutex> hold(g_lock);
    if (g.end_after_present) {
        // The render thread presents in order: the last picture's present has ended.
        g.end_after_present = false;
        finish({}, {});
        return nullptr;
    }
    const std::uint32_t display = kind >= NEBULA_EXT_PICTURE_DISPLAY ? kind - NEBULA_EXT_PICTURE_DISPLAY + 1u : 0u;
    if (!g.on || g.pictures.empty() || (kind == NEBULA_EXT_PICTURE_GENERATED) != g.pictures.front().between ||
        display != g.pictures.front().display ||
        game_frame < g.pictures.front().game_frame) {
        return nullptr;
    }
    const Picture p = g.pictures.front();
    g.pictures.pop_front();
    g.picture_file = g.out + "/pictures/" + p.name + ".ppm";
    write_fact("picture." + p.name, "{\"game_frame\":" + std::to_string(game_frame) + ",\"asked_at\":" +
                                        std::to_string(static_cast<long long>(p.game_frame) - static_cast<long long>(g.base.value_or(0u))) + "}");
    if (g.end_at && g.pictures.empty()) {
        g.end_after_present = true;
    }
    return g.picture_file.c_str();
}

void log_line(const char* tag, const char* line) {
    if (tag == nullptr || line == nullptr) {
        return;
    }
    std::lock_guard<std::recursive_mutex> hold(g_lock);
    if (!g.on || g.finished) {
        return;
    }
    const std::string text = std::string(tag) + " " + line;
    g.last_log = text;
    g.since_step.push_back(text);
    ++g.log_lines;
    if (g.since_step.size() > 4096u) {
        g.since_step.pop_front();
    }
    if (text.compare(0, 18u, "boot: title screen") == 0) {
        g.title_seen = true;
    }
    // A mod's fact: "game: [mod <id>] fact <key> <JSON>".
    static const std::string kMod = "game: [mod ";
    if (text.compare(0, kMod.size(), kMod) == 0) {
        const std::size_t close = text.find("] ", kMod.size());
        if (close != std::string::npos && text.compare(close + 2u, 5u, "fact ") == 0) {
            const std::string id = text.substr(kMod.size(), close - kMod.size());
            const std::string rest = text.substr(close + 7u);
            const std::size_t space = rest.find(' ');
            const std::string key = space == std::string::npos ? rest : rest.substr(0, space);
            const std::string json = space == std::string::npos ? std::string() : rest.substr(space + 1u);
            // Revision 6: a mod's key is [a-z0-9_]+ and not `loaded` (the host's); it is the fact
            // mod.<id>.<key>, which the runner splits at its last dot (an id may hold dots, a key never).
            bool key_ok = !key.empty() && key != "loaded";
            for (const char c : key) {
                key_ok = key_ok && ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_');
            }
            if (key_ok && parse(json)) {
                write_fact("mod." + id + "." + key, json);
            } else {
                write_fact("harness.bad_fact", json_string(text));
            }
        }
    }
    // A mod's start or refusal: "mods: <id> (<file>) started" or "... not started: <why>".
    static const std::string kMods = "mods: ";
    if (text.compare(0, kMods.size(), kMods) == 0) {
        const std::size_t open = text.find(" (", kMods.size());
        const std::size_t close = open == std::string::npos ? open : text.find(") ", open);
        if (close != std::string::npos) {
            const std::string id = text.substr(kMods.size(), open - kMods.size());
            const std::string tail = text.substr(close + 2u);
            if (tail == "started") {
                write_fact("mod." + id + ".loaded", "true");
            } else if (tail.compare(0, 13u, "not started: ") == 0) {
                write_fact("mod." + id + ".loaded", json_string(tail.substr(13u)));
            }
        } else {
            // "mods: <id>: <why>": a mod refused before its code was started (the Mods page's reason, in capitals) or
            // whose code the player has not allowed.
            const std::size_t colon = text.find(": ", kMods.size());
            const std::string id = colon == std::string::npos ? std::string() : text.substr(kMods.size(), colon - kMods.size());
            const std::string why = colon == std::string::npos ? std::string() : text.substr(colon + 2u);
            bool capitals = !why.empty();
            for (const char c : why) {
                capitals = capitals && !(c >= 'a' && c <= 'z');
            }
            if (!id.empty() && id.find(' ') == std::string::npos && (capitals || why.compare(0, 18u, "its code isn't run") == 0)) {
                write_fact("mod." + id + ".loaded", json_string(why));
            }
        }
    }
    // An after step waiting on a log line: met when the line is written, run at the next frame.
    for (Step& s : g.steps) {
        if (s.done || s.at || !s.armed) {
            continue;
        }
        for (auto it = s.conds.begin(); it != s.conds.end();) {
            if (it->log && std::regex_search(text, it->pattern)) {
                it = s.conds.erase(it);
            } else {
                ++it;
            }
        }
    }
}

const void* service(const char* name, std::uint32_t major, std::uint32_t minor) {
    if (!g.on || name == nullptr || std::strcmp(name, LUMA_HARNESS_NAME) != 0 || major != LUMA_HARNESS_MAJOR ||
        minor > LUMA_HARNESS_MINOR) {
        return nullptr;
    }
    return &g_service;
}

bool as_pad() {
    return g.on && g.as_pad;
}

bool real_time() {
    return g.on && g.real_time;
}

bool takes_between() {
    return std::any_of(g.steps.begin(), g.steps.end(), [](const Step& s) { return s.action == Action::Between; });
}

bool takes_pictures() {
    return std::any_of(g.steps.begin(), g.steps.end(), [](const Step& s) { return s.action == Action::Picture || s.action == Action::Between; });
}

void motor(std::uint8_t strength) {
    if (!g.on) {
        return;
    }
    write_fact("input.motor", std::to_string(strength));
}

bool holds_menus() {
    std::lock_guard<std::recursive_mutex> hold(g_lock);
    return g.on && !g.finished && !g.base;
}

}  // namespace harness
