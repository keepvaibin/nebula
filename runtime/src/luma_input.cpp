// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// LumaCore's input services (docs/modding/reference/services/input.md, luma_input.h): `input` (a mod's own actions, its luma.json
// `key` options, read each game frame as the controls sampled them (input/mod_actions.h); the game's controller state;
// the device kind; text entry; rumble), `input.inject` (a mod supplies a player's controller) and `input.dev` (raw
// HID).
//
// The host feeds it (luma_input_service.h): game_read at each of the game's controller reads, the window's text keys,
// and whether a motor is driven. With no mod nothing here runs but one atomic load per read.

#include "galaxy/luma_input_service.h"
#include "galaxy/luma_mod_memory.h"

#include "galaxy/input/mod_actions.h"
#include "galaxy/input/mouse_look_hold.h"
#include "galaxy/guarded_steps.h"
#include "galaxy/input/mod_raw_reports.h"
#include "galaxy/input/key_codes.h"
#include "galaxy/input_bindings.h"
#include "galaxy/pointer_control.h"
#include "galaxy/mod_log.h"
#include "galaxy/mods.h"

#include <luma_input.h>
#include <nebula_game_api.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#if defined(_WIN32)
#include "galaxy/windows_api.h"
#include <hidsdi.h>
#include <hidpi.h>
#include <SetupAPI.h>
#include <thread>
// input.dev's HID calls, in every host this file is in (the headless one links neither library itself).
#pragma comment(lib, "hid")
#pragma comment(lib, "setupapi")
#endif

namespace galaxy::luma_input {
namespace {

constexpr std::size_t kActionIdMost = 64u;  // an action's id: a key option's key (the manifest's key rule)
constexpr std::size_t kInitialBytesMost = LUMA_INPUT_TEXT_MOST * 4u + 4u;  // a text request's initial text's bytes read
constexpr std::size_t kDevicePathMost = 4096u;  // a device's path (dev.list's paths are far shorter)
constexpr std::uint32_t kStateLeast = static_cast<std::uint32_t>(sizeof(LumaInputState));  // 1.0's whole struct
static_assert(sizeof(LumaInputState) == 24u, "LumaInputState 1.0 is 24 bytes (luma_input.h)");
constexpr std::uint32_t kGameLeast = 28u;  // 1.1's whole struct; 1.6 grew it
static_assert(offsetof(LumaInputGame, motion) == kGameLeast && sizeof(LumaInputGame) == 68u,
              "LumaInputGame 1.1 is its first 28 bytes, 1.6 is 68 (luma_input.h)");
constexpr std::uint32_t kLookLeast = static_cast<std::uint32_t>(sizeof(LumaInputLook));
static_assert(sizeof(LumaInputLook) == 20u, "LumaInputLook 1.4 is 20 bytes (luma_input.h)");
constexpr std::uint32_t kMouseLeast = static_cast<std::uint32_t>(sizeof(LumaInputMouse));
static_assert(sizeof(LumaInputMouse) == 28u, "LumaInputMouse 1.5 is 28 bytes (luma_input.h)");
constexpr std::uint32_t kTextRequestLeast = static_cast<std::uint32_t>(sizeof(LumaInputTextRequest));
static_assert(sizeof(LumaInputTextRequest) == 24u, "LumaInputTextRequest 1.1 is 24 bytes (luma_input.h)");
constexpr std::uint32_t kDeviceInfoLeast = static_cast<std::uint32_t>(sizeof(LumaInputDeviceInfo));
static_assert(sizeof(LumaInputDeviceInfo) == 400u, "LumaInputDeviceInfo 1.0 is 400 bytes (luma_input.h)");
constexpr std::uint32_t bit(std::uint32_t value) noexcept {
    return value;
}
static_assert(bit(LUMA_INPUT_BUTTON_A) == bit(NEBULA_BUTTON_A) && bit(LUMA_INPUT_BUTTON_Z) == bit(NEBULA_BUTTON_Z) &&
                  bit(LUMA_INPUT_BUTTON_HOME) == bit(NEBULA_BUTTON_HOME) && bit(LUMA_INPUT_BUTTON_C) == bit(NEBULA_BUTTON_C),
              "the input service's buttons are the game's (nebula_game_api.h)");

constexpr float kRumbleMostSeconds = 10.0f;
std::atomic<std::uint64_t> g_frames{0u};  // game frames begun (frame_begun): the rumbles' clock

std::atomic<const LumaServiceKernel*> g_kernel{nullptr};

// The kernel a call reads and writes the mod's memory through (M-029). Set while a call runs: enter checks it.
const LumaServiceKernel* mod_kernel() noexcept {
    return g_kernel.load(std::memory_order_acquire);
}
void (*g_log)(const char*) = nullptr;  // set by providers() before the first mod
bool g_declared = false;              // game thread: the session's actions are declared (at the mods' start)
// Game thread, from declare: (mod, the id of a mod it needs, as its luma.json says it) for each started mod, so a library reads the actions of the mods that
// need it (a kit's move started by its user's action).
std::vector<std::pair<std::string, std::string>> g_needs;

// Anything a mod asked for that game_read must look at (an injection, a rumble, a watch, an open text request): with
// none, game_read only records and returns.
std::atomic<bool> g_active{false};
// A mod with code began this session: before it, game_read is one load and a return.
std::atomic<bool> g_mods{false};

// ---- Calling rules (services/registry.md 4)
// ---------------------------------------------------------------------------

const LumaServiceKernel* kernel() noexcept {
    return g_kernel.load(std::memory_order_acquire);
}

void report(const LumaMod* mod, const char* where, std::uint32_t code, const char* a = nullptr, const char* b = nullptr,
            const char* c = nullptr) noexcept {
    const char* args[3] = {a, b, c};
    std::uint32_t count = 0;
    while (count < 3u && args[count] != nullptr) {
        count++;
    }
    if (const LumaServiceKernel* k = kernel()) {
        k->report(mod, where, code, args, count);
    }
}

// The mod known and live, on the game thread. LUMA_OK or the status to return.
std::int32_t enter(const LumaMod* mod, const char* where) noexcept {
    const LumaServiceKernel* k = kernel();
    if (k == nullptr) {
        return LUMA_E_CANCELLED;
    }
    if (mod == nullptr || k->mod_id(mod) == nullptr) {
        k->unknown_mod(where);
        return LUMA_E_ARGUMENT;
    }
    if (k->mod_live(mod) == 0) {
        return LUMA_E_CANCELLED;
    }
    if (k->game_thread() == 0) {
        report(mod, where, 100u);  // Service.Thread
        return LUMA_E_THREAD;
    }
    return LUMA_OK;
}

std::int32_t argument(const LumaMod* mod, const char* where, const char* name) noexcept {
    report(mod, where, 101u, name);  // Service.Argument
    return LUMA_E_ARGUMENT;
}

std::int32_t bad_handle(const LumaMod* mod, const char* where) noexcept {
    report(mod, where, 102u);  // Service.Handle
    return LUMA_E_HANDLE;
}

std::int32_t struct_size(const LumaMod* mod, const char* where, const char* name, std::uint32_t found, std::uint32_t least) noexcept {
    char found_text[16];
    char least_text[16];
    std::snprintf(found_text, sizeof(found_text), "%u", found);
    std::snprintf(least_text, sizeof(least_text), "%u", least);
    report(mod, where, 103u, name, found_text, least_text);  // Service.StructSize
    return LUMA_E_ARGUMENT;
}

// Handles never given twice in a session (luma_services.h): one counter for every kind here.
std::atomic<LumaHandle> g_next_handle{1u};
LumaHandle new_handle() noexcept {
    return g_next_handle.fetch_add(1u, std::memory_order_relaxed);
}

// ---- UTF-8 ----------------------------------------------------------------------------------------------------------

// The code points of `text`, or nothing when it is not UTF-8 (overlong forms, surrogates and past U+10FFFF refused).
std::optional<std::u32string> decode_utf8(std::string_view text) {
    std::u32string out;
    for (std::size_t i = 0; i < text.size();) {
        const auto byte = static_cast<unsigned char>(text[i]);
        std::size_t extra = 0;
        char32_t point = 0;
        if (byte < 0x80u) {
            point = byte;
        } else if ((byte & 0xE0u) == 0xC0u) {
            extra = 1;
            point = byte & 0x1Fu;
        } else if ((byte & 0xF0u) == 0xE0u) {
            extra = 2;
            point = byte & 0x0Fu;
        } else if ((byte & 0xF8u) == 0xF0u) {
            extra = 3;
            point = byte & 0x07u;
        } else {
            return std::nullopt;
        }
        for (std::size_t k = 1; k <= extra; ++k) {
            if (i + k >= text.size()) {
                return std::nullopt;
            }
            const auto next = static_cast<unsigned char>(text[i + k]);
            if ((next & 0xC0u) != 0x80u) {
                return std::nullopt;
            }
            point = (point << 6) | (next & 0x3Fu);
        }
        static constexpr char32_t kLeast[] = {0, 0x80, 0x800, 0x10000};
        if (point < kLeast[extra] || point > 0x10FFFFu || (point >= 0xD800u && point <= 0xDFFFu)) {
            return std::nullopt;
        }
        out.push_back(point);
        i += extra + 1;
    }
    return out;
}

void append_utf8(std::string& out, char32_t point) {
    if (point < 0x80u) {
        out.push_back(static_cast<char>(point));
    } else if (point < 0x800u) {
        out.push_back(static_cast<char>(0xC0u | (point >> 6)));
        out.push_back(static_cast<char>(0x80u | (point & 0x3Fu)));
    } else if (point < 0x10000u) {
        out.push_back(static_cast<char>(0xE0u | (point >> 12)));
        out.push_back(static_cast<char>(0x80u | ((point >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (point & 0x3Fu)));
    } else {
        out.push_back(static_cast<char>(0xF0u | (point >> 18)));
        out.push_back(static_cast<char>(0x80u | ((point >> 12) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((point >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (point & 0x3Fu)));
    }
}

std::string encode_utf8(std::u32string_view points) {
    std::string out;
    out.reserve(points.size());
    for (const char32_t point : points) {
        append_utf8(out, point);
    }
    return out;
}

// ---- The game's reads (input 1.1 game, game_raw, device; input.inject) -------------------------------------------

struct PlayerRead {
    bool read = false;          // the game has read this player at least once
    LumaInputGame game{};       // what the game got
    LumaInputGame raw{};        // what the player gave
    std::uint32_t device = LUMA_INPUT_DEVICE_NONE;
    bool motor = false;         // the host drives a motor for that device
    std::uint64_t reads = 0;    // reads of this player, the clock of rumble
    Hardware hardware{};        // input 1.6: the controller the host published
};
PlayerRead g_players[LUMA_INPUT_PLAYERS];  // game thread

struct Injection {
    const LumaMod* mod = nullptr;  // null: none
    LumaHandle handle = 0;
    bool set = false;              // set since the last read
    LumaInputGame state{};
};
Injection g_injections[LUMA_INPUT_PLAYERS];  // game thread

LumaInputGame game_of(const NebulaInputSample& sample, std::uint32_t device, bool injected) {
    LumaInputGame game{};
    game.size = sizeof(LumaInputGame);
    game.motion = LUMA_INPUT_MOTION_TILT;
    for (int i = 0; i < 3; ++i) {
        game.tilt[i] = sample.lean[i];
        game.sub_tilt[i] = sample.sub_lean[i];
    }
    if ((sample.pointer_measures & NEBULA_POINTER_ROLL) != 0u) {
        game.motion |= LUMA_INPUT_MOTION_ROLL;
        game.roll[0] = sample.roll[0];
        game.roll[1] = sample.roll[1];
    }
    if ((sample.pointer_measures & NEBULA_POINTER_DISTANCE) != 0u) {
        game.motion |= LUMA_INPUT_MOTION_DISTANCE;
        game.distance = sample.distance;
    }
    game.buttons = sample.buttons & LUMA_INPUT_BUTTONS_ALL;
    game.stick_x = sample.stick[0];
    game.stick_y = sample.stick[1];
    game.pointer_on = sample.pointer_on != 0u ? 1u : 0u;
    game.pointer_x = sample.pointer[0];
    game.pointer_y = sample.pointer[1];
    game.shake = sample.spin_presses != 0u || sample.sub_spin_presses != 0u ? 1u : 0u;
    game.device = static_cast<std::uint8_t>(device);
    game.injected = injected ? 1u : 0u;
    return game;
}

// A controller at rest: no button, stick centred, not pointing, held at the neutral.
void rest(NebulaInputSample& sample) {
    sample = NebulaInputSample{};
    sample.lean[2] = 1.0f;
    sample.sub_lean[2] = 1.0f;
}

// ---- Mods' records ---------------------------------------------------------------------------------------------------

struct ModRecord {
    LumaEventNode node{};  // the device watch's deliveries
    const LumaMod* mod = nullptr;
    LumaEventFn watch = nullptr;
    void* watch_user = nullptr;
    std::uint32_t changed = 0;  // players whose device changed since the last delivery (bits)
    float rumble[LUMA_INPUT_PLAYERS] = {};
    std::uint64_t rumble_until[LUMA_INPUT_PLAYERS] = {};  // the game frame it stops at (g_frames)
    // input 1.6
    SplitRumble split[LUMA_INPUT_PLAYERS] = {};
    std::uint64_t split_until[LUMA_INPUT_PLAYERS] = {};
    LightChoice light[LUMA_INPUT_PLAYERS] = {};
    std::uint64_t light_at[LUMA_INPUT_PLAYERS] = {};  // which call: the newest holds
    std::uint32_t seats = 0;                          // 0: none asked
    std::uint64_t seats_at = 0;
    bool orphan = false;  // ended while its node was queued: freed by drop
};
std::vector<ModRecord*> g_records;  // game thread

void deliver_device(LumaEventNode* node);
void drop_device(LumaEventNode* node);

ModRecord* record_of(const LumaMod* mod, bool make) {
    for (ModRecord* record : g_records) {
        if (record->mod == mod) {
            return record;
        }
    }
    if (!make) {
        return nullptr;
    }
    auto* record = new ModRecord();
    record->mod = mod;
    record->node.mod = mod;
    record->node.deliver = deliver_device;
    record->node.drop = drop_device;
    g_records.push_back(record);
    return record;
}

void deliver_device(LumaEventNode* node) {
    auto* record = reinterpret_cast<ModRecord*>(node);
    const std::uint32_t changed = record->changed;
    record->changed = 0;
    if (record->watch == nullptr || record->orphan) {
        return;
    }
    for (std::uint32_t player = 0; player < LUMA_INPUT_PLAYERS; ++player) {
        if ((changed & (1u << player)) == 0u) {
            continue;
        }
        if (record->watch == nullptr) {
            return;  // the event before this one ended the watch
        }
        LumaEvent event{};
        event.size = sizeof(LumaEvent);
        event.kind = LUMA_INPUT_EVENT_DEVICE;
        event.status = LUMA_OK;
        event.flags = player;
        event.value = g_players[player].device;
        if (kernel()->call(record->mod, LUMA_INPUT_NAME, record->watch, record->watch_user, &event) != LUMA_OK) {
            return;  // the mod is gone
        }
    }
}

void drop_device(LumaEventNode* node) {
    auto* record = reinterpret_cast<ModRecord*>(node);
    record->changed = 0;
    if (record->orphan) {
        delete record;
    }
}

bool any_asked() {
    for (const Injection& injection : g_injections) {
        if (injection.mod != nullptr) {
            return true;
        }
    }
    for (const ModRecord* record : g_records) {
        if (record->watch != nullptr) {
            return true;
        }
        for (std::uint32_t player = 0; player < LUMA_INPUT_PLAYERS; ++player) {
            if (record->rumble[player] > 0.0f || record->split[player].low != 0u || record->split[player].high != 0u) {
                return true;
            }
        }
    }
    return false;
}

// ---- Text entry (input 1.1 text_request) ----------------------------------------------------------------------------

struct TextRequest {
    LumaEventNode node{};  // its one delivery
    const LumaMod* mod = nullptr;
    LumaHandle handle = 0;
    LumaEventFn fn = nullptr;
    void* user = nullptr;
    std::uint32_t kind = LUMA_INPUT_TEXT_ANY;
    std::uint32_t most = 0;
    std::u32string text;
    std::size_t caret = 0;
    std::int32_t result = LUMA_PENDING;  // LUMA_OK or LUMA_E_CANCELLED once ended
    std::string answer;                  // the UTF-8 text, made when it ended LUMA_OK
};

std::mutex g_text_mutex;                     // the open request and the list (window thread and game thread)
TextRequest* g_text_open = nullptr;          // under g_text_mutex
std::vector<TextRequest*> g_text_requests;   // ended or open, until delivered or dropped; under g_text_mutex
std::atomic<bool> g_text_available{false};   // the host has text entry (set_text_entry_available)
std::atomic<bool> g_text_is_open{false};

void free_text(TextRequest* request) {
    const std::lock_guard<std::mutex> lock(g_text_mutex);
    g_text_requests.erase(std::remove(g_text_requests.begin(), g_text_requests.end(), request), g_text_requests.end());
    delete request;
}

void deliver_text(LumaEventNode* node) {
    auto* request = reinterpret_cast<TextRequest*>(node);
    LumaEvent event{};
    event.size = sizeof(LumaEvent);
    event.kind = LUMA_INPUT_EVENT_TEXT;
    event.status = request->result;
    event.handle = request->handle;
    if (request->result == LUMA_OK) {
        event.data = request->answer.data();
        event.data_size = request->answer.size();
        event.value = request->text.size();
    }
    (void)kernel()->call(request->mod, LUMA_INPUT_NAME, request->fn, request->user, &event);
    free_text(request);
}

void drop_text(LumaEventNode* node) {
    free_text(reinterpret_cast<TextRequest*>(node));
}

// Under g_text_mutex: the open request ends with `result` and its event is queued. Any thread.
void end_open_text_locked(std::int32_t result) {
    TextRequest* request = g_text_open;
    if (request == nullptr) {
        return;
    }
    g_text_open = nullptr;
    g_text_is_open.store(false, std::memory_order_release);
    request->result = result;
    if (result == LUMA_OK) {
        request->answer = encode_utf8(request->text);
    }
    const LumaServiceKernel* k = kernel();
    if (k == nullptr || k->post(&request->node) != LUMA_OK) {
        // The mod is gone: nothing to tell.
        g_text_requests.erase(std::remove(g_text_requests.begin(), g_text_requests.end(), request), g_text_requests.end());
        delete request;
    }
}

// Whether `point` may go into a request of `kind` at the caret, as the text stands.
bool text_takes(const TextRequest& request, char32_t point) {
    if (point < 0x20u || point == 0x7Fu || (point >= 0x80u && point < 0xA0u)) {
        return false;  // control characters: Enter, Escape and Backspace are keys, not text
    }
    if (request.kind == LUMA_INPUT_TEXT_NUMBER) {
        if (request.caret == 0u && !request.text.empty() && request.text.front() == U'-') {
            return false;  // nothing before the minus: one leading minus is the contract
        }
        if (point >= U'0' && point <= U'9') {
            return true;
        }
        if (point == U'-') {
            return request.caret == 0u && request.text.find(U'-') == std::u32string::npos;
        }
        if (point == U'.') {
            return request.text.find(U'.') == std::u32string::npos;
        }
        return false;
    }
    if (request.kind == LUMA_INPUT_TEXT_NAME) {
        return point != 0x2028u && point != 0x2029u;
    }
    return true;
}

// ---- input.dev (raw HID) ----------------------------------------------------------------------------------------------

// One device a mod opened: its reports and its end are RawReports' (galaxy/input/mod_raw_reports.h).
struct OpenDevice : galaxy::input::RawReports {
#if defined(_WIN32)
    HANDLE file = INVALID_HANDLE_VALUE;
    HANDLE stop = nullptr;
    std::thread reader;
#endif
};
std::vector<OpenDevice*> g_devices;  // game thread

void stop_device(OpenDevice* device) {
#if defined(_WIN32)
    if (device->stop != nullptr) {
        SetEvent(device->stop);
    }
    if (device->file != INVALID_HANDLE_VALUE) {
        CancelIoEx(device->file, nullptr);
    }
    if (device->reader.joinable()) {
        device->reader.join();
    }
    if (device->file != INVALID_HANDLE_VALUE) {
        CloseHandle(device->file);
        device->file = INVALID_HANDLE_VALUE;
    }
    if (device->stop != nullptr) {
        CloseHandle(device->stop);
        device->stop = nullptr;
    }
#else
    (void)device;
#endif
}

OpenDevice* device_of_node(LumaEventNode* node) {
    return static_cast<OpenDevice*>(reinterpret_cast<galaxy::input::RawReports*>(node));
}

// Game thread: closed by the mod, also from inside its own event, or with it.
void close_device(OpenDevice* device) {
    stop_device(device);
    g_devices.erase(std::remove(g_devices.begin(), g_devices.end(), device), g_devices.end());
    if (device->close()) {
        delete device;
    }
}

void deliver_reports(LumaEventNode* node) {
    auto* device = device_of_node(node);
    if (device->deliver(kernel())) {
        delete device;
    }
}

void drop_reports(LumaEventNode* node) {
    auto* device = device_of_node(node);
    if (device->drop()) {
        delete device;
    }
}

#if defined(_WIN32)
std::string utf8_of(const wchar_t* wide, int length = -1) {
    const int bytes = WideCharToMultiByte(CP_UTF8, 0, wide, length, nullptr, 0, nullptr, nullptr);
    if (bytes <= 0) {
        return {};
    }
    std::string out(static_cast<std::size_t>(bytes), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide, length, out.data(), bytes, nullptr, nullptr);
    if (length < 0 && !out.empty() && out.back() == '\0') {
        out.pop_back();
    }
    return out;
}

std::wstring wide_of(std::string_view text) {
    const int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), nullptr, 0);
    if (count <= 0) {
        return {};
    }
    std::wstring out(static_cast<std::size_t>(count), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), out.data(), count);
    return out;
}

struct HidFacts {
    LumaInputDeviceInfo info{};
    bool keyboard_or_mouse = false;
};

// A HID interface's facts, opened without access (no read: nothing taken from another program).
std::optional<HidFacts> hid_facts(const std::wstring& path) {
    const HANDLE probe = CreateFileW(path.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (probe == INVALID_HANDLE_VALUE) {
        return std::nullopt;
    }
    HidFacts facts{};
    HIDD_ATTRIBUTES attributes{};
    attributes.Size = sizeof(attributes);
    if (!HidD_GetAttributes(probe, &attributes)) {
        CloseHandle(probe);
        return std::nullopt;
    }
    facts.info.vendor = attributes.VendorID;
    facts.info.product = attributes.ProductID;
    facts.info.version = attributes.VersionNumber;
    PHIDP_PREPARSED_DATA preparsed = nullptr;
    if (HidD_GetPreparsedData(probe, &preparsed)) {
        HIDP_CAPS caps{};
        if (HidP_GetCaps(preparsed, &caps) == HIDP_STATUS_SUCCESS) {
            facts.info.usage_page = caps.UsagePage;
            facts.info.usage = caps.Usage;
            facts.info.input_bytes = caps.InputReportByteLength;
            facts.keyboard_or_mouse = caps.UsagePage == 0x01u && (caps.Usage == 0x02u || caps.Usage == 0x06u);
        }
        HidD_FreePreparsedData(preparsed);
    }
    wchar_t name[127] = {};
    if (HidD_GetProductString(probe, name, sizeof(name) - sizeof(wchar_t))) {
        const std::string text = utf8_of(name);
        std::size_t take = std::min(text.size(), sizeof(facts.info.name) - 1u);
        while (take > 0 && take < text.size() && (static_cast<unsigned char>(text[take]) & 0xC0u) == 0x80u) {
            take--;  // never half a code point
        }
        std::memcpy(facts.info.name, text.data(), take);
    }
    CloseHandle(probe);
    const std::string path_text = utf8_of(path.c_str());
    if (path_text.empty() || path_text.size() >= sizeof(facts.info.path)) {
        return std::nullopt;  // a path too long to hand over is not listed
    }
    std::memcpy(facts.info.path, path_text.data(), path_text.size());
    return facts;
}

// Every HID interface present, in the system's order: visit(path).
template <class Visit>
void each_hid(Visit visit) {
    GUID hid_guid{};
    HidD_GetHidGuid(&hid_guid);
    const HDEVINFO set = SetupDiGetClassDevsW(&hid_guid, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (set == INVALID_HANDLE_VALUE) {
        return;
    }
    SP_DEVICE_INTERFACE_DATA iface{};
    iface.cbSize = sizeof(iface);
    for (DWORD index = 0; SetupDiEnumDeviceInterfaces(set, nullptr, &hid_guid, index, &iface); ++index) {
        DWORD needed = 0;
        SetupDiGetDeviceInterfaceDetailW(set, &iface, nullptr, 0, &needed, nullptr);
        if (needed == 0) {
            continue;
        }
        std::vector<std::uint8_t> storage(needed);
        auto* detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(storage.data());
        detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        if (!SetupDiGetDeviceInterfaceDetailW(set, &iface, detail, needed, nullptr, nullptr)) {
            continue;
        }
        if (!visit(std::wstring(detail->DevicePath))) {
            break;
        }
    }
    SetupDiDestroyDeviceInfoList(set);
}

// The reader thread: each input report into the device's queue, the node posted when the queue was empty.
void read_reports(OpenDevice* device, std::size_t report_bytes) {
    std::vector<std::uint8_t> buffer(std::max<std::size_t>(report_bytes, 64u));
    OVERLAPPED overlapped{};
    overlapped.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (overlapped.hEvent == nullptr) {
        device->push_gone();
        (void)kernel()->post(&device->node);
        return;
    }
    for (;;) {
        ResetEvent(overlapped.hEvent);
        DWORD got = 0;
        BOOL done = ReadFile(device->file, buffer.data(), static_cast<DWORD>(buffer.size()), &got, &overlapped);
        if (!done && GetLastError() == ERROR_IO_PENDING) {
            const HANDLE waits[2] = {overlapped.hEvent, device->stop};
            const DWORD which = WaitForMultipleObjects(2, waits, FALSE, INFINITE);
            if (which != WAIT_OBJECT_0) {
                CancelIoEx(device->file, &overlapped);
                GetOverlappedResult(device->file, &overlapped, &got, TRUE);
                break;  // closing
            }
            done = GetOverlappedResult(device->file, &overlapped, &got, FALSE);
        }
        if (!done) {
            if (WaitForSingleObject(device->stop, 0) == WAIT_OBJECT_0) {
                break;
            }
            // Unplugged (ERROR_DEVICE_NOT_CONNECTED) or failed: one CLOSED event.
            device->push_gone();
            (void)kernel()->post(&device->node);
            break;
        }
        if (got == 0) {
            continue;
        }
        device->push(buffer.data(), got);
        (void)kernel()->post(&device->node);  // already queued: LUMA_OK, nothing more
    }
    CloseHandle(overlapped.hEvent);
}
#endif

// ---- The actions (input 1.0) ----------------------------------------------------------------------------------------

// Game thread, once: every action of the mods this session started with (their key options), in the Mods list's order,
// a mod with code or not. A mod that is off has none: its bindings stay in the settings, unread.
void declare() {
    if (g_declared) {
        return;
    }
    g_declared = true;
    std::vector<galaxy::input::mod_actions::Declared> actions;
    for (const galaxy::mods::ModInfo& mod : galaxy::mods::session_mods().started_with) {
        if (!mod.enabled) {
            continue;
        }
        if (mod.luma) {
            for (const galaxy::luma::Dependency& need : mod.luma->needs) {
                g_needs.emplace_back(mod.id, need.id);
            }
        }
        for (const galaxy::mods::ModInfo::Action& action : mod.actions) {
            galaxy::input::mod_actions::Declared declared{mod.id, action.id, action.name};
            declared.follows = galaxy::input::GameInput::A;
            const std::optional<galaxy::input::InputSource> key =
                action.keyboard.empty() ? std::nullopt : galaxy::input::mod_actions::parse_key_default(action.keyboard);
            if (key) declared.key = *key;
            if (!action.pad.empty()) declared.chord = galaxy::input::mod_actions::parse_chord(action.pad, &declared.follows, &declared.chord_order);
            if ((!action.keyboard.empty() && !key) || (!action.pad.empty() && declared.chord == 0u) ||
                (declared.key.empty() && declared.chord == 0u)) {
                // The validator refuses a key option whose default names no key, button or game control; a mod past
                // it is said here.
                if (g_log != nullptr) {
                    const std::string line = "input: " + mod.id + "'s action " + action.id + " is left out (its default " +
                                             action.follows + " names no key, mouse button or game control)";
                    g_log(line.c_str());
                }
                continue;
            }
            actions.push_back(std::move(declared));
        }
    }
    galaxy::input::mod_actions::declare(std::move(actions), g_log);
}

// The action `handle` names when `mod` may read it: one of its own, or of a mod that needs it (a library reads its
// users' actions); its index, or -1.
std::int32_t index_of(const LumaMod* mod, LumaInputAction handle) {
    if (handle == 0u || handle > 0x7FFFFFFFu) {
        return -1;
    }
    const std::int32_t index = static_cast<std::int32_t>(handle - 1u);
    const char* const id = kernel()->mod_id(mod);
    if (id == nullptr) {
        return -1;
    }
    const std::string_view owner = galaxy::input::mod_actions::owner(index);
    if (owner.empty()) {
        return -1;
    }
    if (owner == std::string_view(id)) {
        return index;
    }
    for (const std::pair<std::string, std::string>& need : g_needs) {
        if (need.first == owner && galaxy::mods::key_names_mod(id, need.second)) {
            return index;
        }
    }
    return -1;
}

std::int32_t input_action(const LumaMod* mod, const char* id_given, LumaInputAction* out) {
    const char* const where = "input.action";
    if (const std::int32_t status = enter(mod, where); status != LUMA_OK) {
        return status;
    }
    // The mod's id and out through the kernel (M-029): an id longer than any key option's is none.
    std::string id_text;
    const std::int32_t id_read = galaxy::mod_memory::text(mod_kernel(), mod, id_given, kActionIdMost, &id_text);
    if (id_read != LUMA_OK && id_read != LUMA_E_TOO_LARGE) {
        return argument(mod, where, "id");
    }
    if (luma_out_ready(mod_kernel(), mod, out) != LUMA_OK) {
        return argument(mod, where, "out");
    }
    (void)luma_value_out(mod_kernel(), mod, out, LumaInputAction{0});
    if (id_read == LUMA_E_TOO_LARGE) {
        return LUMA_E_NOT_FOUND;
    }
    const char* const id = id_text.c_str();
    const char* const mod_id = kernel()->mod_id(mod);
    const std::int32_t index = galaxy::input::mod_actions::find(mod_id, id);
    if (index < 0) {
        return LUMA_E_NOT_FOUND;  // an answer: the mod's luma.json has no key option `id`
    }
    (void)luma_value_out(mod_kernel(), mod, out, static_cast<LumaInputAction>(index) + 1u);
    return LUMA_OK;
}

// input 1.3: the action `id` of `of`, a running mod that is `mod` or needs it (a library starting its user's moves by
// the user's own keys).
std::int32_t input_user_action(const LumaMod* mod, std::uint64_t of, const char* id_given, LumaInputAction* out) {
    const char* const where = "input.user_action";
    if (const std::int32_t status = enter(mod, where); status != LUMA_OK) {
        return status;
    }
    // The mod's id and out through the kernel (M-029): an id longer than any key option's is none.
    std::string id_text;
    const std::int32_t id_read = galaxy::mod_memory::text(mod_kernel(), mod, id_given, kActionIdMost, &id_text);
    if (id_read != LUMA_OK && id_read != LUMA_E_TOO_LARGE) {
        return argument(mod, where, "id");
    }
    if (luma_out_ready(mod_kernel(), mod, out) != LUMA_OK) {
        return argument(mod, where, "out");
    }
    (void)luma_value_out(mod_kernel(), mod, out, LumaInputAction{0});
    if (id_read == LUMA_E_TOO_LARGE) {
        return LUMA_E_NOT_FOUND;
    }
    const char* const id = id_text.c_str();
    const LumaServiceKernel* const k = kernel();
    const auto* const other = reinterpret_cast<const LumaMod*>(static_cast<std::uintptr_t>(of));
    const char* const own_id = k->mod_id(mod);
    // mod_id only compares the pointer with the kernel's records: a number that is no mod is simply unknown.
    const char* const other_id = of != 0u ? k->mod_id(other) : nullptr;
    bool allowed = false;
    if (other_id != nullptr && k->mod_live(other) != 0) {
        allowed = other == mod;
        for (const std::pair<std::string, std::string>& need : g_needs) {
            if (!allowed && need.first == other_id && galaxy::mods::key_names_mod(own_id, need.second)) {
                allowed = true;
            }
        }
    }
    if (!allowed) {
        report(mod, where, 168u, other_id != nullptr ? other_id : "(no running mod)");  // Mods.KitNotNeeded
        return LUMA_E_DENIED;
    }
    const std::int32_t index = galaxy::input::mod_actions::find(other_id, id);
    if (index < 0) {
        return LUMA_E_NOT_FOUND;  // an answer: `of`'s luma.json has no key option `id`
    }
    (void)luma_value_out(mod_kernel(), mod, out, static_cast<LumaInputAction>(index) + 1u);
    return LUMA_OK;
}

std::int32_t input_read(const LumaMod* mod, LumaInputAction action, LumaInputState* out) {
    const char* const where = "input.read";
    if (const std::int32_t status = enter(mod, where); status != LUMA_OK) {
        return status;
    }
    std::uint32_t size = 0;
    if (luma_struct_size(mod_kernel(), mod, out, &size) != LUMA_OK) {
        return argument(mod, where, "out");
    }
    if (size < kStateLeast) {
        return struct_size(mod, where, "LumaInputState", size, kStateLeast);
    }
    const std::int32_t index = index_of(mod, action);
    if (index < 0) {
        return bad_handle(mod, where);
    }
    const galaxy::input::mod_actions::State state = galaxy::input::mod_actions::read(index);
    LumaInputState answer{};
    answer.down = state.down ? 1u : 0u;
    answer.pressed = state.pressed ? 1u : 0u;
    answer.released = state.released ? 1u : 0u;
    answer.bound = state.bound ? 1u : 0u;
    answer.value = state.value;
    answer.frames = state.frames;
    if (luma_struct_out(mod_kernel(), mod, out, size, answer) != LUMA_OK) {
        return argument(mod, where, "out");
    }
    return LUMA_OK;
}

// ---- input 1.1 --------------------------------------------------------------------------------------------------------

std::int32_t game_common(const LumaMod* mod, const char* where, std::uint32_t player, LumaInputGame* out, bool raw) {
    if (const std::int32_t status = enter(mod, where); status != LUMA_OK) {
        return status;
    }
    if (player >= LUMA_INPUT_PLAYERS) {
        return argument(mod, where, "player");
    }
    std::uint32_t size = 0;
    if (luma_struct_size(mod_kernel(), mod, out, &size) != LUMA_OK) {
        return argument(mod, where, "out");
    }
    if (size < kGameLeast) {
        return struct_size(mod, where, "LumaInputGame", size, kGameLeast);
    }
    const PlayerRead& read = g_players[player];
    const LumaInputGame answer = !read.read ? LumaInputGame{} : raw ? read.raw : read.game;
    if (luma_struct_out(mod_kernel(), mod, out, size, answer) != LUMA_OK) {
        return argument(mod, where, "out");
    }
    return read.read ? LUMA_OK : LUMA_E_ABSENT;
}

std::int32_t input_game(const LumaMod* mod, std::uint32_t player, LumaInputGame* out) {
    return game_common(mod, "input.game", player, out, false);
}

std::int32_t input_game_raw(const LumaMod* mod, std::uint32_t player, LumaInputGame* out) {
    return game_common(mod, "input.game_raw", player, out, true);
}

std::int32_t input_device(const LumaMod* mod, std::uint32_t player, std::uint32_t* out) {
    const char* const where = "input.device";
    if (const std::int32_t status = enter(mod, where); status != LUMA_OK) {
        return status;
    }
    if (player >= LUMA_INPUT_PLAYERS) {
        return argument(mod, where, "player");
    }
    if (luma_value_out(mod_kernel(), mod, out, g_players[player].device) != LUMA_OK) {
        return argument(mod, where, "out");
    }
    return LUMA_OK;
}

std::int32_t input_watch_device(const LumaMod* mod, LumaEventFn fn, void* user) {
    const char* const where = "input.watch_device";
    if (const std::int32_t status = enter(mod, where); status != LUMA_OK) {
        return status;
    }
    if (fn != nullptr && !galaxy::mod_memory::code(mod_kernel(), mod, reinterpret_cast<const void*>(fn))) {
        return argument(mod, where, "fn");
    }
    ModRecord* record = record_of(mod, fn != nullptr);
    if (record != nullptr) {
        record->watch = fn;
        record->watch_user = fn != nullptr ? user : nullptr;
        if (fn == nullptr) {
            record->changed = 0;
        }
    }
    g_active.store(any_asked() || g_text_is_open.load(std::memory_order_acquire), std::memory_order_release);
    return LUMA_OK;
}

std::int32_t input_text_request(const LumaMod* mod, const LumaInputTextRequest* request_given, LumaEventFn fn,
                                void* user, LumaHandle* out) {
    const char* const where = "input.text_request";
    if (const std::int32_t status = enter(mod, where); status != LUMA_OK) {
        return status;
    }
    // The mod's request, function and out through the kernel (M-029).
    LumaInputTextRequest request_copy{};
    const LumaInputTextRequest* const request = &request_copy;
    if (galaxy::mod_memory::sized(mod_kernel(), mod, request_given, &request_copy) != LUMA_OK) {
        return argument(mod, where, "request");
    }
    if (!galaxy::mod_memory::code(mod_kernel(), mod, reinterpret_cast<const void*>(fn))) {
        return argument(mod, where, "fn");
    }
    if (luma_out_ready(mod_kernel(), mod, out) != LUMA_OK) {
        return argument(mod, where, "out");
    }
    (void)luma_value_out(mod_kernel(), mod, out, LumaHandle{0});
    if (request->size < kTextRequestLeast) {
        return struct_size(mod, where, "LumaInputTextRequest", request->size, kTextRequestLeast);
    }
    if (request->kind > LUMA_INPUT_TEXT_NAME) {
        return argument(mod, where, "request.kind");
    }
    if (request->max_length == 0u || request->max_length > LUMA_INPUT_TEXT_MOST) {
        return argument(mod, where, "request.max_length");
    }
    std::u32string initial;
    if (request->initial != nullptr) {
        // The initial text through the kernel: its first bytes, more than the most it can hold, cut at a whole
        // character (only the first max_length characters are used).
        std::string initial_text;
        const std::int32_t read = galaxy::mod_memory::text(mod_kernel(), mod, request->initial, kInitialBytesMost, &initial_text);
        if (read != LUMA_OK && read != LUMA_E_TOO_LARGE) {
            return argument(mod, where, "request.initial");
        }
        if (read == LUMA_E_TOO_LARGE) {
            std::size_t keep = initial_text.size();
            while (keep > 0u && (static_cast<unsigned char>(initial_text[keep - 1u]) & 0xC0u) == 0x80u) {
                keep--;
            }
            initial_text.resize(keep > 0u ? keep - 1u : 0u);  // the cut character's lead byte goes too
        }
        std::optional<std::u32string> points = decode_utf8(initial_text);
        if (!points) {
            return argument(mod, where, "request.initial");
        }
        initial = std::move(*points);
    }
    if (!g_text_available.load(std::memory_order_acquire)) {
        return LUMA_E_ABSENT;  // an answer: this host has no text entry
    }
    auto* made = new TextRequest();
    made->node.mod = mod;
    made->node.deliver = deliver_text;
    made->node.drop = drop_text;
    made->mod = mod;
    made->handle = new_handle();
    made->fn = fn;
    made->user = user;
    made->kind = request->kind;
    made->most = request->max_length;
    // The initial text as the kind takes it, cut to the most.
    for (const char32_t point : initial) {
        if (made->text.size() == made->most) {
            break;
        }
        if (text_takes(*made, point)) {
            made->text.insert(made->text.begin() + static_cast<std::ptrdiff_t>(made->caret), point);
            made->caret++;
        }
    }
    {
        const std::lock_guard<std::mutex> lock(g_text_mutex);
        end_open_text_locked(LUMA_E_CANCELLED);  // a new request takes the keyboard from the open one
        g_text_requests.push_back(made);
        g_text_open = made;
        g_text_is_open.store(true, std::memory_order_release);
    }
    g_active.store(true, std::memory_order_release);
    (void)luma_value_out(mod_kernel(), mod, out, made->handle);
    return LUMA_PENDING;
}

std::int32_t input_text_peek(const LumaMod* mod, LumaHandle request, char* buffer, std::uint32_t size, std::uint32_t* length,
                             std::uint32_t* caret) {
    const char* const where = "input.text_peek";
    if (const std::int32_t status = enter(mod, where); status != LUMA_OK) {
        return status;
    }
    if (buffer == nullptr && size > 0u) {
        return argument(mod, where, "buffer");
    }
    if (length != nullptr && luma_out_ready(mod_kernel(), mod, length) != LUMA_OK) {
        return argument(mod, where, "length");
    }
    if (caret != nullptr && luma_out_ready(mod_kernel(), mod, caret) != LUMA_OK) {
        return argument(mod, where, "caret");
    }
    std::string text;
    std::size_t caret_at = 0;
    {
        const std::lock_guard<std::mutex> lock(g_text_mutex);
        if (g_text_open == nullptr || g_text_open->mod != mod || g_text_open->handle != request) {
            return bad_handle(mod, where);
        }
        text = encode_utf8(g_text_open->text);
        caret_at = g_text_open->caret;
    }
    const std::size_t text_size = text.size();
    if (size > 0u) {
        std::size_t take = std::min<std::size_t>(text.size(), size - 1u);
        while (take > 0 && take < text.size() && (static_cast<unsigned char>(text[take]) & 0xC0u) == 0x80u) {
            take--;
        }
        text.resize(take);
        if (mod_kernel()->copy_out(mod, buffer, text.c_str(), take + 1u) != LUMA_OK) {
            return argument(mod, where, "buffer");
        }
    }
    if (length != nullptr) {
        (void)luma_value_out(mod_kernel(), mod, length, static_cast<std::uint32_t>(text_size));
    }
    if (caret != nullptr) {
        (void)luma_value_out(mod_kernel(), mod, caret, static_cast<std::uint32_t>(caret_at));
    }
    return LUMA_OK;
}

std::int32_t input_text_cancel(const LumaMod* mod, LumaHandle request) {
    const char* const where = "input.text_cancel";
    if (const std::int32_t status = enter(mod, where); status != LUMA_OK) {
        return status;
    }
    const std::lock_guard<std::mutex> lock(g_text_mutex);
    if (g_text_open == nullptr || g_text_open->mod != mod || g_text_open->handle != request) {
        return bad_handle(mod, where);
    }
    end_open_text_locked(LUMA_E_CANCELLED);
    return LUMA_OK;
}

std::int32_t input_rumble(const LumaMod* mod, std::uint32_t player, float strength, float seconds) {
    const char* const where = "input.rumble";
    if (const std::int32_t status = enter(mod, where); status != LUMA_OK) {
        return status;
    }
    if (player >= LUMA_INPUT_PLAYERS) {
        return argument(mod, where, "player");
    }
    if (!(strength >= 0.0f && strength <= 1.0f)) {
        return argument(mod, where, "strength");
    }
    if (!(seconds >= 0.0f && seconds <= kRumbleMostSeconds)) {
        return argument(mod, where, "seconds");
    }
    if (!g_players[player].motor) {
        return LUMA_E_ABSENT;  // an answer: no motor on that device, or none the host drives
    }
    ModRecord* record = record_of(mod, true);
    record->rumble[player] = strength;
    record->rumble_until[player] = galaxy::input::rumble_end(g_frames.load(std::memory_order_relaxed), seconds);
    g_active.store(true, std::memory_order_release);
    return LUMA_OK;
}

// ---- input 1.2: what aims the pointer --------------------------------------------------------------------------------

// The mod's choice for the main player (game thread writes; the live controls read at each sample) and what the
// live controls saw could aim it.
std::atomic<std::uint32_t> g_pointer_source{0};
std::atomic<float> g_pointer_gyro_scale{1.0f};
std::atomic<std::uint32_t> g_pointer_sources{0};
const LumaMod* g_pointer_mod = nullptr;  // game thread: the mod whose choice holds

std::int32_t input_pointer_source(const LumaMod* mod, LumaInputPad pad, LumaInputPointerSource kind, float sensitivity) {
    const char* const where = "input.pointer_source";
    if (const std::int32_t status = enter(mod, where); status != LUMA_OK) {
        return status;
    }
    if (static_cast<std::uint32_t>(pad) >= LUMA_INPUT_PLAYERS) {
        return argument(mod, where, "pad");
    }
    using galaxy::input::PointerSource;
    PointerSource source = PointerSource::None;
    switch (kind) {
    case LUMA_INPUT_POINTER_SOURCE_PLAYER: source = PointerSource::None; break;
    case LUMA_INPUT_POINTER_SOURCE_INFRARED: source = PointerSource::None; break;  // the Wii Remote aims itself
    case LUMA_INPUT_POINTER_SOURCE_GYRO: source = PointerSource::Gyro; break;
    case LUMA_INPUT_POINTER_SOURCE_MOUSE: source = PointerSource::Mouse; break;
    case LUMA_INPUT_POINTER_SOURCE_STICK: source = PointerSource::Stick; break;
    default: return argument(mod, where, "kind");
    }
    if (kind == LUMA_INPUT_POINTER_SOURCE_GYRO && !(sensitivity > 0.0f && sensitivity <= 8.0f)) {
        return argument(mod, where, "sensitivity");
    }
    if (pad != LUMA_INPUT_PAD_MAIN && kind != LUMA_INPUT_POINTER_SOURCE_PLAYER) {
        return LUMA_E_ABSENT;  // an answer: the co-star's pointer follows its own controller
    }
    const std::uint32_t seen = g_pointer_sources.load(std::memory_order_acquire);
    const bool has = kind == LUMA_INPUT_POINTER_SOURCE_PLAYER ||
                     (kind == LUMA_INPUT_POINTER_SOURCE_INFRARED ? g_players[0].device == LUMA_INPUT_DEVICE_MOTION
                                                                : (seen & (1u << static_cast<unsigned>(source))) != 0u);
    if (!has) {
        return LUMA_E_ABSENT;  // an answer: the player has no such device now
    }
    g_pointer_gyro_scale.store(kind == LUMA_INPUT_POINTER_SOURCE_GYRO ? sensitivity : 1.0f, std::memory_order_relaxed);
    g_pointer_source.store(static_cast<std::uint32_t>(source), std::memory_order_release);
    g_pointer_mod = source == PointerSource::None ? nullptr : mod;
    return LUMA_OK;
}

// ---- input 1.4: a first-person look ---------------------------------------------------------------------------------

// Every mod's look that is on, oldest first (game thread; M-059): the newest holds, and its off or its mod's end gives
// the look to the one on before it, not to no one. Each mod reads the turn at its own scale. g_look_mod is the holder,
// g_look_on whether any is on (the live controls read it at each sample); the turn the live controls gathered since
// the game's last read of the main player, and the frame's (the game's read), are as the controls gave them.
struct LookClaim {
    const LumaMod* mod;
    float scale;
};
std::vector<LookClaim> g_look_claims;
const LumaMod* g_look_mod = nullptr;
std::atomic<bool> g_look_on{false};
std::mutex g_look_mutex;
float g_look_yaw = 0.0f;    // g_look_mutex
float g_look_pitch = 0.0f;  // g_look_mutex
std::uint32_t g_look_device = 0u;  // g_look_mutex
bool g_look_holding = false;       // g_look_mutex
galaxy::input::LookFrame g_look_frame;  // game thread: the turn of this game frame's reads
// An extension's turn (script_look): 1 + its game frame (0: none) and the turn.
std::uint64_t g_script_look = 0u;  // g_look_mutex
float g_script_yaw = 0.0f;         // g_look_mutex
float g_script_pitch = 0.0f;       // g_look_mutex

void look_off() {
    g_look_on.store(false, std::memory_order_release);
    g_look_mod = nullptr;
    const std::lock_guard<std::mutex> lock(g_look_mutex);
    g_look_yaw = g_look_pitch = 0.0f;
    g_look_holding = false;
    g_look_frame = galaxy::input::LookFrame{};
    g_script_look = 0u;
}

// In a harness run, who holds the look now: {"mod", "scale", "claims"} ("" and 0 for none).
void look_fact() {
    if (!modlog::facts_wanted()) {
        return;
    }
    std::string json = "{\"mod\": ";
    modlog::append_json_text(json, g_look_claims.empty() ? std::string() : std::string(kernel()->mod_id(g_look_claims.back().mod)));
    json += ", \"scale\": " + std::to_string(g_look_claims.empty() ? 0.0f : g_look_claims.back().scale);
    json += ", \"claims\": " + std::to_string(g_look_claims.size()) + "}";
    modlog::fact("input.look", json);
}

// The mod's look given up (its off, or its end): the one on before it holds, or the look ends with the last.
void look_give_up(const LumaMod* mod) {
    const auto it = std::find_if(g_look_claims.begin(), g_look_claims.end(), [mod](const LookClaim& c) { return c.mod == mod; });
    if (it == g_look_claims.end()) {
        return;
    }
    g_look_claims.erase(it);
    if (g_look_claims.empty()) {
        look_off();
    } else {
        g_look_mod = g_look_claims.back().mod;
    }
    look_fact();
}

// The asking mod's scale: its own look's, 1 when it has none on.
float look_scale_of(const LumaMod* mod) {
    for (const LookClaim& claim : g_look_claims) {
        if (claim.mod == mod) {
            return claim.scale;
        }
    }
    return 1.0f;
}

std::int32_t input_look_mode(const LumaMod* mod, LumaInputPad pad, std::int32_t on, float scale) {
    const char* const where = "input.look_mode";
    if (const std::int32_t status = enter(mod, where); status != LUMA_OK) {
        return status;
    }
    if (pad != LUMA_INPUT_PAD_MAIN) {
        return argument(mod, where, "pad");
    }
    if (on == 0) {
        look_give_up(mod);
        return LUMA_OK;
    }
    if (!(scale > 0.0f && scale <= 8.0f)) {
        return argument(mod, where, "scale");
    }
    if (!g_look_on.load(std::memory_order_acquire)) {
        const std::lock_guard<std::mutex> lock(g_look_mutex);
        g_look_yaw = g_look_pitch = 0.0f;  // a look starts from still
    }
    // On again: its scale now, and it is the newest. The room first, so a refusal changes nothing.
    try {
        g_look_claims.reserve(g_look_claims.size() + 1u);
    } catch (...) {
        return LUMA_E_MEMORY;
    }
    const auto it = std::find_if(g_look_claims.begin(), g_look_claims.end(), [mod](const LookClaim& c) { return c.mod == mod; });
    if (it != g_look_claims.end()) {
        g_look_claims.erase(it);
    }
    g_look_claims.push_back(LookClaim{mod, scale});
    g_look_mod = mod;
    g_look_on.store(true, std::memory_order_release);
    look_fact();
    return LUMA_OK;
}

std::int32_t input_look(const LumaMod* mod, LumaInputPad pad, LumaInputLook* out) {
    const char* const where = "input.look";
    if (const std::int32_t status = enter(mod, where); status != LUMA_OK) {
        return status;
    }
    if (pad != LUMA_INPUT_PAD_MAIN) {
        return argument(mod, where, "pad");
    }
    std::uint32_t size = 0;
    if (luma_struct_size(mod_kernel(), mod, out, &size) != LUMA_OK) {
        return argument(mod, where, "out");
    }
    if (size < kLookLeast) {
        return struct_size(mod, where, "LumaInputLook", size, kLookLeast);
    }
    LumaInputLook look{};
    const float scale = look_scale_of(mod);
    look.yaw = g_look_frame.yaw * scale;
    look.pitch = g_look_frame.pitch * scale;
    look.on = g_look_frame.on ? 1u : 0u;
    look.device = g_look_frame.device;
    if (luma_struct_out(mod_kernel(), mod, out, size, look) != LUMA_OK) {
        return argument(mod, where, "out");
    }
    return LUMA_OK;
}

// ---- input 1.5: the mouse, and the game's controls held at rest ------------------------------------------------------

// The mouse as the host gave it at this frame's start (mouse_frame; game thread).
struct MouseNow {
    bool present = false;    // the device has a mouse (one has been used this session)
    bool menu_open = false;  // Settings or the HOME menu is open
    bool seen = false;       // a position was given before (dx, dy are from it)
    float px = 0.0f;         // the cursor in the picture's pixels
    float py = 0.0f;
    float dx = 0.0f;
    float dy = 0.0f;
    float x = 0.0f;  // in layout units
    float y = 0.0f;
    std::uint32_t buttons = 0u;
    bool over = false;
    float wheel = 0.0f;
};
MouseNow g_mouse;

// Every mod's capture that is on, oldest first (game thread): the newest holds; its off or its end gives it to the one
// on before it. g_capture_on: whether any is on (game_read reads it at each of the game's reads).
std::vector<const LumaMod*> g_capture_claims;
std::atomic<bool> g_capture_on{false};

void capture_give_up(const LumaMod* mod) {
    const auto it = std::find(g_capture_claims.begin(), g_capture_claims.end(), mod);
    if (it == g_capture_claims.end()) {
        return;
    }
    g_capture_claims.erase(it);
    g_capture_on.store(!g_capture_claims.empty(), std::memory_order_release);
}

std::int32_t input_mouse_wheel(const LumaMod* mod, float* out) {
    const char* const where = "input.mouse_wheel";
    if (const std::int32_t status = enter(mod, where); status != LUMA_OK) {
        return status;
    }
    if (luma_out_ready(mod_kernel(), mod, out) != LUMA_OK) {
        return argument(mod, where, "out");
    }
    const float notches = g_mouse.present && !g_mouse.menu_open ? g_mouse.wheel : 0.0f;
    (void)luma_value_out(mod_kernel(), mod, out, notches);
    return LUMA_OK;
}

std::int32_t input_mouse_state(const LumaMod* mod, LumaInputMouse* out) {
    const char* const where = "input.mouse_state";
    if (const std::int32_t status = enter(mod, where); status != LUMA_OK) {
        return status;
    }
    std::uint32_t size = 0;
    if (luma_struct_size(mod_kernel(), mod, out, &size) != LUMA_OK) {
        return argument(mod, where, "out");
    }
    if (size < kMouseLeast) {
        return struct_size(mod, where, "LumaInputMouse", size, kMouseLeast);
    }
    if (!g_mouse.present) {
        return LUMA_E_ABSENT;  // an answer: no mouse on this device
    }
    LumaInputMouse mouse{};
    mouse.x = g_mouse.x;
    mouse.y = g_mouse.y;
    mouse.dx = g_mouse.dx;
    mouse.dy = g_mouse.dy;
    mouse.buttons = g_mouse.menu_open ? 0u : g_mouse.buttons;
    mouse.over_window = g_mouse.over ? 1u : 0u;
    if (luma_struct_out(mod_kernel(), mod, out, size, mouse) != LUMA_OK) {
        return argument(mod, where, "out");
    }
    return LUMA_OK;
}

std::int32_t input_capture_game_input(const LumaMod* mod, std::int32_t on) {
    const char* const where = "input.capture_game_input";
    if (const std::int32_t status = enter(mod, where); status != LUMA_OK) {
        return status;
    }
    if (on != 0 && on != 1) {
        return argument(mod, where, "on");
    }
    if (on == 0) {
        capture_give_up(mod);
        return LUMA_OK;
    }
    try {
        g_capture_claims.reserve(g_capture_claims.size() + 1u);
    } catch (...) {
        return LUMA_E_MEMORY;
    }
    capture_give_up(mod);
    g_capture_claims.push_back(mod);
    g_capture_on.store(true, std::memory_order_release);
    return LUMA_OK;
}

// ---- input 1.6: seats, lights, rumble apart, motion, touch, the controller, keys -------------------------------------

std::atomic<bool> g_hardware_wanted{false};
std::atomic<std::uint32_t> g_seats{1u};
std::uint64_t g_asked = 0;  // game thread: orders the mods' seats and lights
struct Keys {
    std::array<std::uint64_t, 4> now{}, before{};
    std::uint64_t frame = 0;  // the game frame `now` was first published in
    bool published = false;
};
Keys g_keys;  // game thread

bool key_in(const std::array<std::uint64_t, 4>& keys, std::uint8_t vk) noexcept {
    return ((keys[vk >> 6u] >> (vk & 63u)) & 1u) != 0u;
}

// The newest mod's number of seats, 1 with none.
void choose_seats() noexcept {
    std::uint32_t seats = 1u;
    std::uint64_t newest = 0;
    for (const ModRecord* record : g_records) {
        if (record->seats != 0u && record->seats_at >= newest) {
            newest = record->seats_at;
            seats = record->seats;
        }
    }
    g_seats.store(seats, std::memory_order_release);
}

// A player of a 1.6 call, after the thread's check.
std::int32_t player_call(const LumaMod* mod, const char* where, std::uint32_t player) {
    if (const std::int32_t status = enter(mod, where); status != LUMA_OK) {
        return status;
    }
    return player < LUMA_INPUT_PLAYERS ? LUMA_OK : argument(mod, where, "player");
}

// An out struct of a 1.6 call: its size checked against the whole of 1.6's.
template <typename T>
std::int32_t ready_out(const LumaMod* mod, const char* where, const char* name, T* out, std::uint32_t* size) {
    if (luma_struct_size(mod_kernel(), mod, out, size) != LUMA_OK) {
        return argument(mod, where, "out");
    }
    return *size >= sizeof(T) ? LUMA_OK : struct_size(mod, where, name, *size, sizeof(T));
}

std::int32_t input_seats(const LumaMod* mod, std::uint32_t players) {
    const char* const where = "input.seats";
    if (const std::int32_t status = enter(mod, where); status != LUMA_OK) {
        return status;
    }
    if (players < 1u || players > LUMA_INPUT_PLAYERS) {
        return argument(mod, where, "players");
    }
    ModRecord* record = record_of(mod, true);
    record->seats = players == 1u ? 0u : players;
    record->seats_at = ++g_asked;
    choose_seats();
    return LUMA_OK;
}

std::int32_t input_set_light(const LumaMod* mod, std::uint32_t player, std::uint32_t red, std::uint32_t green,
                             std::uint32_t blue) {
    const char* const where = "input.set_light";
    if (const std::int32_t status = player_call(mod, where, player); status != LUMA_OK) {
        return status;
    }
    if (red > 255u || green > 255u || blue > 255u) {
        return argument(mod, where, "color");
    }
    ModRecord* record = record_of(mod, true);
    record->light[player] = {true, static_cast<std::uint8_t>(red), static_cast<std::uint8_t>(green),
                             static_cast<std::uint8_t>(blue)};
    record->light_at[player] = ++g_asked;
    g_hardware_wanted.store(true, std::memory_order_release);
    const Hardware& hardware = g_players[player].hardware;
    return hardware.present && (hardware.capabilities & LUMA_INPUT_CAN_LIGHT) != 0u ? LUMA_OK : LUMA_E_ABSENT;
}

std::int32_t input_light_off(const LumaMod* mod, std::uint32_t player) {
    if (const std::int32_t status = player_call(mod, "input.light_off", player); status != LUMA_OK) {
        return status;
    }
    if (ModRecord* record = record_of(mod, false)) {
        record->light[player] = {};
    }
    return LUMA_OK;
}

std::int32_t input_rumble_ex(const LumaMod* mod, std::uint32_t player, const LumaInputRumble* given) {
    const char* const where = "input.rumble_ex";
    if (const std::int32_t status = player_call(mod, where, player); status != LUMA_OK) {
        return status;
    }
    LumaInputRumble rumble{};
    if (galaxy::mod_memory::sized(mod_kernel(), mod, given, &rumble) != LUMA_OK) {
        return argument(mod, where, "rumble");
    }
    if (rumble.size < sizeof(LumaInputRumble)) {
        return struct_size(mod, where, "LumaInputRumble", rumble.size, sizeof(LumaInputRumble));
    }
    if (!(rumble.low >= 0.0f && rumble.low <= 1.0f) || !(rumble.high >= 0.0f && rumble.high <= 1.0f)) {
        return argument(mod, where, "strength");
    }
    if (rumble.low_hz != 0.0f && !(rumble.low_hz >= 41.0f && rumble.low_hz <= 626.0f)) {
        return argument(mod, where, "low_hz");
    }
    if (rumble.high_hz != 0.0f && !(rumble.high_hz >= 82.0f && rumble.high_hz <= 1252.0f)) {
        return argument(mod, where, "high_hz");
    }
    if (!(rumble.seconds >= 0.0f && rumble.seconds <= kRumbleMostSeconds)) {
        return argument(mod, where, "seconds");
    }
    if (!g_players[player].motor) {
        return LUMA_E_ABSENT;
    }
    ModRecord* record = record_of(mod, true);
    record->split[player] = {static_cast<std::uint8_t>(std::lround(rumble.low * 255.0f)),
                             static_cast<std::uint8_t>(std::lround(rumble.high * 255.0f)), rumble.low_hz, rumble.high_hz};
    record->split_until[player] = galaxy::input::rumble_end(g_frames.load(std::memory_order_relaxed), rumble.seconds);
    g_active.store(true, std::memory_order_release);
    return LUMA_OK;
}

std::int32_t input_motion(const LumaMod* mod, std::uint32_t player, LumaInputMotion* out) {
    const char* const where = "input.motion";
    if (const std::int32_t status = player_call(mod, where, player); status != LUMA_OK) {
        return status;
    }
    std::uint32_t size = 0;
    if (const std::int32_t status = ready_out(mod, where, "LumaInputMotion", out, &size); status != LUMA_OK) {
        return status;
    }
    g_hardware_wanted.store(true, std::memory_order_release);
    const PlayerRead& read = g_players[player];
    LumaInputMotion answer{};
    bool measured = false;
    if (read.read) {
        answer.has = read.raw.motion;
        std::memcpy(answer.tilt, read.raw.tilt, sizeof(answer.tilt));
        std::memcpy(answer.sub_tilt, read.raw.sub_tilt, sizeof(answer.sub_tilt));
        std::memcpy(answer.roll, read.raw.roll, sizeof(answer.roll));
        answer.distance = read.raw.distance;
        measured = (answer.has & (LUMA_INPUT_MOTION_ROLL | LUMA_INPUT_MOTION_DISTANCE)) != 0u || answer.tilt[0] != 0.0f ||
                   answer.tilt[1] != 0.0f;
    }
    if (read.hardware.gyro_valid) {
        answer.has |= LUMA_INPUT_MOTION_GYRO;
        std::memcpy(answer.gyro, read.hardware.gyro, sizeof(answer.gyro));
        measured = true;
    }
    if (read.hardware.accel_valid) {
        answer.has |= LUMA_INPUT_MOTION_ACCEL;
        std::memcpy(answer.accel, read.hardware.accel, sizeof(answer.accel));
        measured = true;
    }
    if (luma_struct_out(mod_kernel(), mod, out, size, answer) != LUMA_OK) {
        return argument(mod, where, "out");
    }
    return measured ? LUMA_OK : LUMA_E_ABSENT;
}

std::int32_t input_touch(const LumaMod* mod, std::uint32_t player, LumaInputTouch* out) {
    const char* const where = "input.touch";
    if (const std::int32_t status = player_call(mod, where, player); status != LUMA_OK) {
        return status;
    }
    std::uint32_t size = 0;
    if (const std::int32_t status = ready_out(mod, where, "LumaInputTouch", out, &size); status != LUMA_OK) {
        return status;
    }
    g_hardware_wanted.store(true, std::memory_order_release);
    const Hardware& hardware = g_players[player].hardware;
    LumaInputTouch answer{};
    if (hardware.touch_surface && hardware.touch_down) {
        answer.down = 1u;
        answer.x = hardware.touch_x;
        answer.y = hardware.touch_y;
    }
    if (luma_struct_out(mod_kernel(), mod, out, size, answer) != LUMA_OK) {
        return argument(mod, where, "out");
    }
    return hardware.touch_surface ? LUMA_OK : LUMA_E_ABSENT;
}

std::int32_t input_controller_info(const LumaMod* mod, std::uint32_t player, LumaInputController* out) {
    const char* const where = "input.controller_info";
    if (const std::int32_t status = player_call(mod, where, player); status != LUMA_OK) {
        return status;
    }
    std::uint32_t size = 0;
    if (const std::int32_t status = ready_out(mod, where, "LumaInputController", out, &size); status != LUMA_OK) {
        return status;
    }
    g_hardware_wanted.store(true, std::memory_order_release);
    const Hardware& hardware = g_players[player].hardware;
    LumaInputController answer{};
    answer.battery = -1;
    if (hardware.present) {
        answer.icons = hardware.icons;
        answer.capabilities = hardware.capabilities;
        answer.battery = hardware.battery;
        answer.charging = hardware.charging ? 1u : 0u;
        answer.wireless = hardware.wireless ? 1u : 0u;
        std::memcpy(answer.model, hardware.model, sizeof(answer.model));
        answer.model[sizeof(answer.model) - 1u] = 0;
    }
    if (luma_struct_out(mod_kernel(), mod, out, size, answer) != LUMA_OK) {
        return argument(mod, where, "out");
    }
    return hardware.present ? LUMA_OK : LUMA_E_ABSENT;
}

std::int32_t input_key_state(const LumaMod* mod, const char* key_given, LumaInputKey* out) {
    const char* const where = "input.key_state";
    if (const std::int32_t status = enter(mod, where); status != LUMA_OK) {
        return status;
    }
    std::string name;
    const std::int32_t name_read = galaxy::mod_memory::text(mod_kernel(), mod, key_given, 32u, &name);
    if (name_read != LUMA_OK && name_read != LUMA_E_TOO_LARGE) {
        return argument(mod, where, "key");
    }
    std::uint32_t size = 0;
    if (const std::int32_t status = ready_out(mod, where, "LumaInputKey", out, &size); status != LUMA_OK) {
        return status;
    }
    const std::optional<std::uint8_t> vk =
        name_read == LUMA_OK ? galaxy::input::key_from_name(name) : std::nullopt;
    if (!vk) {
        return LUMA_E_NOT_FOUND;
    }
    g_hardware_wanted.store(true, std::memory_order_release);
    LumaInputKey answer{};
    // Text being typed is the player's alone, whatever was last published.
    const bool typing = g_text_is_open.load(std::memory_order_acquire);
    if (!typing) {
        const bool down = key_in(g_keys.now, *vk);
        const bool was = key_in(g_keys.before, *vk);
        answer.down = down ? 1u : 0u;
        answer.just_pressed = down && !was ? 1u : 0u;
        answer.released = !down && was ? 1u : 0u;
        const auto held = [](std::uint8_t a, std::uint8_t b, std::uint8_t c) {
            return key_in(g_keys.now, a) || key_in(g_keys.now, b) || key_in(g_keys.now, c);
        };
        namespace keys = galaxy::input::keys;
        answer.modifiers = (held(keys::SHIFT, keys::LSHIFT, keys::RSHIFT) ? LUMA_INPUT_MOD_SHIFT : 0u) |
                           (held(keys::CONTROL, keys::LCONTROL, keys::RCONTROL) ? LUMA_INPUT_MOD_CTRL : 0u) |
                           (held(keys::MENU, keys::LMENU, keys::RMENU) ? LUMA_INPUT_MOD_ALT : 0u);
    }
    if (luma_struct_out(mod_kernel(), mod, out, size, answer) != LUMA_OK) {
        return argument(mod, where, "out");
    }
    return g_keys.published ? LUMA_OK : LUMA_E_ABSENT;
}

// ---- input.inject 1.0 ------------------------------------------------------------------------------------------------

Injection* injection_of(const LumaMod* mod, LumaHandle handle) {
    for (Injection& injection : g_injections) {
        if (injection.mod == mod && injection.handle == handle && handle != 0u) {
            return &injection;
        }
    }
    return nullptr;
}

std::int32_t inject_begin(const LumaMod* mod, std::uint32_t player, LumaHandle* out) {
    const char* const where = "input.inject.begin";
    if (const std::int32_t status = enter(mod, where); status != LUMA_OK) {
        return status;
    }
    if (player >= LUMA_INPUT_PLAYERS) {
        return argument(mod, where, "player");
    }
    if (luma_out_ready(mod_kernel(), mod, out) != LUMA_OK) {
        return argument(mod, where, "out");
    }
    (void)luma_value_out(mod_kernel(), mod, out, LumaHandle{0});
    Injection& injection = g_injections[player];
    if (injection.mod != nullptr) {
        return LUMA_E_BUSY;  // an answer: a mod injects that player already
    }
    injection.mod = mod;
    injection.handle = new_handle();
    injection.set = false;
    injection.state = LumaInputGame{};
    (void)luma_value_out(mod_kernel(), mod, out, injection.handle);
    g_active.store(true, std::memory_order_release);
    return LUMA_OK;
}

// A stick or pointer value as the game takes it: a value not a number reads 0, one past 1 reads 1. False: it was changed.
bool held_in(float& value) {
    if (std::isnan(value)) {
        value = 0.0f;
        return false;
    }
    if (value > 1.0f || value < -1.0f) {
        value = value > 0.0f ? 1.0f : -1.0f;
        return false;
    }
    return true;
}

std::int32_t inject_set(const LumaMod* mod, LumaHandle handle, const LumaInputGame* state) {
    const char* const where = "input.inject.set";
    if (const std::int32_t status = enter(mod, where); status != LUMA_OK) {
        return status;
    }
    Injection* injection = injection_of(mod, handle);
    if (injection == nullptr) {
        return bad_handle(mod, where);
    }
    // The mod's state through the kernel (M-029).
    LumaInputGame taken{};
    if (galaxy::mod_memory::sized(mod_kernel(), mod, state, &taken) != LUMA_OK) {
        return argument(mod, where, "state");
    }
    if (taken.size < kGameLeast) {
        return struct_size(mod, where, "LumaInputGame", taken.size, kGameLeast);
    }
    // A mod built for 1.1 gave 28 bytes: the fields past them read 0, no motion.
    if (taken.size < sizeof(LumaInputGame)) {
        taken.motion = 0u;
    }
    taken.size = sizeof(LumaInputGame);
    taken.buttons &= LUMA_INPUT_BUTTONS_ALL;
    taken.pointer_on = taken.pointer_on != 0u ? 1u : 0u;
    taken.shake = taken.shake != 0u ? 1u : 0u;
    bool whole = held_in(taken.stick_x);
    whole = held_in(taken.stick_y) && whole;
    whole = held_in(taken.pointer_x) && whole;
    whole = held_in(taken.pointer_y) && whole;
    taken.motion &= LUMA_INPUT_MOTION_TILT | LUMA_INPUT_MOTION_ROLL | LUMA_INPUT_MOTION_DISTANCE;
    if ((taken.motion & LUMA_INPUT_MOTION_TILT) != 0u) {
        for (int i = 0; i < 3; ++i) {
            whole = held_in(taken.tilt[i]) && whole;
            whole = held_in(taken.sub_tilt[i]) && whole;
        }
    }
    if ((taken.motion & LUMA_INPUT_MOTION_ROLL) != 0u) {
        whole = held_in(taken.roll[0]) && whole;
        whole = held_in(taken.roll[1]) && whole;
    }
    if ((taken.motion & LUMA_INPUT_MOTION_DISTANCE) != 0u && !(taken.distance >= 0.0f && taken.distance <= 1000.0f)) {
        taken.motion &= ~static_cast<std::uint32_t>(LUMA_INPUT_MOTION_DISTANCE);
        whole = false;
    }
    if (!whole) {
        report(mod, where, 101u, "state");  // noted; the values as held go in
    }
    injection->state = taken;
    injection->set = true;
    return LUMA_OK;
}

std::int32_t inject_end(const LumaMod* mod, LumaHandle handle) {
    const char* const where = "input.inject.end";
    if (const std::int32_t status = enter(mod, where); status != LUMA_OK) {
        return status;
    }
    Injection* injection = injection_of(mod, handle);
    if (injection == nullptr) {
        return bad_handle(mod, where);
    }
    *injection = Injection{};
    g_active.store(any_asked() || g_text_is_open.load(std::memory_order_acquire), std::memory_order_release);
    return LUMA_OK;
}

// ---- input.dev 1.0 ---------------------------------------------------------------------------------------------------

std::int32_t dev_list(const LumaMod* mod, LumaInputDeviceInfo* out, std::uint32_t capacity, std::uint32_t* found) {
    const char* const where = "input.dev.list";
    if (const std::int32_t status = enter(mod, where); status != LUMA_OK) {
        return status;
    }
    if (luma_out_ready(mod_kernel(), mod, found) != LUMA_OK) {
        return argument(mod, where, "found");
    }
    (void)luma_value_out(mod_kernel(), mod, found, std::uint32_t{0});
    if (out == nullptr && capacity > 0u) {
        return argument(mod, where, "out");
    }
    // Each of the mod's structs' sizes through the kernel (M-029); only the first LUMA_INPUT_DEVICES_MOST are written.
    std::vector<std::uint32_t> sizes;
    for (std::uint32_t i = 0; i < capacity; ++i) {
        std::uint32_t size = 0;
        if (luma_struct_size(mod_kernel(), mod, &out[i], &size) != LUMA_OK) {
            return argument(mod, where, "out");
        }
        if (size < kDeviceInfoLeast) {
            return struct_size(mod, where, "LumaInputDeviceInfo", size, kDeviceInfoLeast);
        }
        if (i < LUMA_INPUT_DEVICES_MOST) {
            sizes.push_back(size);
        }
    }
#if defined(_WIN32)
    std::uint32_t count = 0;
    bool wrong = false;
    each_hid([&](const std::wstring& path) {
        const std::optional<HidFacts> facts = hid_facts(path);
        if (!facts || facts->keyboard_or_mouse) {
            return true;
        }
        if (count < capacity && !wrong &&
            luma_struct_out(mod_kernel(), mod, &out[count], sizes[count], facts->info) != LUMA_OK) {
            wrong = true;
        }
        count++;
        return count < LUMA_INPUT_DEVICES_MOST;
    });
    if (wrong) {
        return argument(mod, where, "out");
    }
    (void)luma_value_out(mod_kernel(), mod, found, count);
    return LUMA_OK;
#else
    return LUMA_E_ABSENT;  // an answer: raw devices on this platform are a later layer (the contract)
#endif
}

OpenDevice* device_of(const LumaMod* mod, LumaHandle handle) {
    for (OpenDevice* device : g_devices) {
        if (device->mod == mod && device->handle == handle && handle != 0u) {
            return device;
        }
    }
    return nullptr;
}

std::int32_t dev_open(const LumaMod* mod, const char* path_given, LumaEventFn fn, void* user, LumaHandle* out) {
    const char* const where = "input.dev.open";
    if (const std::int32_t status = enter(mod, where); status != LUMA_OK) {
        return status;
    }
    // The mod's path, function and out through the kernel (M-029).
    std::string path_text;
    if (galaxy::mod_memory::text(mod_kernel(), mod, path_given, kDevicePathMost, &path_text) != LUMA_OK ||
        path_text.empty()) {
        return argument(mod, where, "path");
    }
    const char* const path = path_text.c_str();
    if (!galaxy::mod_memory::code(mod_kernel(), mod, reinterpret_cast<const void*>(fn))) {
        return argument(mod, where, "fn");
    }
    if (luma_out_ready(mod_kernel(), mod, out) != LUMA_OK) {
        return argument(mod, where, "out");
    }
    (void)luma_value_out(mod_kernel(), mod, out, LumaHandle{0});
#if defined(_WIN32)
    std::uint32_t open_count = 0;
    for (const OpenDevice* device : g_devices) {
        open_count += device->mod == mod ? 1u : 0u;
    }
    if (open_count >= LUMA_INPUT_DEV_OPEN_MOST) {
        char most[16];
        std::snprintf(most, sizeof(most), "%u", LUMA_INPUT_DEV_OPEN_MOST);
        report(mod, where, 104u, "devices", most);  // Service.Limit
        return LUMA_E_LIMIT;
    }
    // Only a listed device: a path that names no HID interface present (a file, a pipe) is not one.
    const std::wstring wide = wide_of(path);
    bool listed = false;
    std::size_t report_bytes = 0;
    if (!wide.empty()) {
        each_hid([&](const std::wstring& present) {
            if (_wcsicmp(present.c_str(), wide.c_str()) != 0) {
                return true;
            }
            const std::optional<HidFacts> facts = hid_facts(present);
            listed = facts && !facts->keyboard_or_mouse;
            report_bytes = facts ? facts->info.input_bytes : 0u;
            return false;
        });
    }
    if (!listed) {
        return LUMA_E_NOT_FOUND;
    }
    HANDLE file = CreateFileW(wide.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                              FILE_FLAG_OVERLAPPED, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        const DWORD error = GetLastError();
        if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND || error == ERROR_DEVICE_NOT_CONNECTED) {
            return LUMA_E_NOT_FOUND;
        }
        return LUMA_E_BUSY;  // held by another program, or not ours to open
    }
    auto* device = new OpenDevice();
    device->node.mod = mod;
    device->node.deliver = deliver_reports;
    device->node.drop = drop_reports;
    device->mod = mod;
    device->handle = new_handle();
    device->fn = fn;
    device->user = user;
    device->file = file;
    device->stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (device->stop == nullptr) {
        CloseHandle(file);
        delete device;
        return LUMA_E_MEMORY;
    }
    if (!galaxy::guarded_step("input.dev's reader", [&] { device->reader = std::thread(read_reports, device, report_bytes); })) {
        CloseHandle(device->stop);
        CloseHandle(file);
        delete device;
        return LUMA_E_MEMORY;
    }
    g_devices.push_back(device);
    (void)luma_value_out(mod_kernel(), mod, out, device->handle);
    return LUMA_OK;
#else
    (void)user;
    return LUMA_E_ABSENT;
#endif
}

std::int32_t dev_write(const LumaMod* mod, LumaHandle handle, const void* data, std::uint32_t size) {
    const char* const where = "input.dev.write";
    if (const std::int32_t status = enter(mod, where); status != LUMA_OK) {
        return status;
    }
    OpenDevice* device = device_of(mod, handle);
    if (device == nullptr) {
        return bad_handle(mod, where);
    }
    std::uint8_t report_bytes[LUMA_INPUT_REPORT_MOST];
    if (data == nullptr || size == 0u || size > LUMA_INPUT_REPORT_MOST ||
        mod_kernel()->copy_in(mod, report_bytes, data, size) != LUMA_OK) {
        return argument(mod, where, "data");
    }
#if defined(_WIN32)
    // A short write with its own event: the device answers in milliseconds, and a refused one fails at once.
    OVERLAPPED overlapped{};
    overlapped.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (overlapped.hEvent == nullptr) {
        return LUMA_E_MEMORY;
    }
    DWORD wrote = 0;
    BOOL done = WriteFile(device->file, report_bytes, size, &wrote, &overlapped);
    if (!done && GetLastError() == ERROR_IO_PENDING) {
        if (WaitForSingleObject(overlapped.hEvent, 50) != WAIT_OBJECT_0) {
            CancelIoEx(device->file, &overlapped);
        }
        done = GetOverlappedResult(device->file, &overlapped, &wrote, TRUE);
    }
    CloseHandle(overlapped.hEvent);
    return done && wrote == size ? LUMA_OK : LUMA_E_IO;
#else
    return LUMA_E_IO;
#endif
}

std::int32_t dev_close(const LumaMod* mod, LumaHandle handle) {
    const char* const where = "input.dev.close";
    if (const std::int32_t status = enter(mod, where); status != LUMA_OK) {
        return status;
    }
    OpenDevice* device = device_of(mod, handle);
    if (device == nullptr) {
        return bad_handle(mod, where);
    }
    close_device(device);
    return LUMA_OK;
}

// ---- The providers ----------------------------------------------------------------------------------------------------

void registered(void*, const LumaServiceKernel* k) {
    g_kernel.store(k, std::memory_order_release);
}

// Game thread, before each mod's begin: the session's actions are declared (at the mods' start; here too, for a host
// that starts mods without it).
void mod_begin(void*, const LumaMod*) {
    declare();
    g_mods.store(true, std::memory_order_release);
}

// Game thread, after the mod's stop: its watch, rumble, injections, text request and devices end (the inject and dev
// providers have no hooks of their own: this one, which every mod with either also has, ends them all).
void mod_gone(void*, const LumaMod* mod) {
    look_give_up(mod);  // the look before it holds again; with none, the mouse goes back to the window's pointer
    capture_give_up(mod);  // the capture before it holds again; with none, the game reads the player
    if (g_pointer_mod == mod) {
        // Its choice of the pointer's source ends with it: the player's controls choose again.
        g_pointer_source.store(0u, std::memory_order_release);
        g_pointer_mod = nullptr;
    }
    for (Injection& injection : g_injections) {
        if (injection.mod == mod) {
            injection = Injection{};
        }
    }
    if (ModRecord* record = record_of(mod, false)) {
        record->watch = nullptr;
        record->watch_user = nullptr;
        record->changed = 0;
        for (std::uint32_t player = 0; player < LUMA_INPUT_PLAYERS; ++player) {
            record->rumble[player] = 0.0f;
            record->split[player] = {};
            record->light[player] = {};
        }
        record->seats = 0u;
        choose_seats();
    }
    {
        const std::lock_guard<std::mutex> lock(g_text_mutex);
        if (g_text_open != nullptr && g_text_open->mod == mod) {
            // Ended with nobody to tell: the kernel drops a node of a gone mod.
            end_open_text_locked(LUMA_E_CANCELLED);
        }
    }
    std::vector<OpenDevice*> own;
    for (OpenDevice* device : g_devices) {
        if (device->mod == mod) {
            own.push_back(device);
        }
    }
    for (OpenDevice* device : own) {
        close_device(device);
    }
    g_active.store(any_asked() || g_text_is_open.load(std::memory_order_acquire), std::memory_order_release);
}

void mod_end(void*, const LumaMod* mod) {
    ModRecord* record = record_of(mod, false);
    if (record == nullptr) {
        return;
    }
    g_records.erase(std::remove(g_records.begin(), g_records.end(), record), g_records.end());
    if (record->node.state != 0u) {
        record->orphan = true;  // drop frees it
        return;
    }
    delete record;
}

const LumaInputService kInput = {
    {sizeof(LumaInputService), LUMA_INPUT_MAJOR, LUMA_INPUT_MINOR},
    input_action,
    input_read,
    input_game,
    input_game_raw,
    input_device,
    input_watch_device,
    input_text_request,
    input_text_peek,
    input_text_cancel,
    input_rumble,
    input_pointer_source,
    input_user_action,
    input_look_mode,
    input_look,
    input_mouse_wheel,
    input_mouse_state,
    input_capture_game_input,
    input_seats,
    input_set_light,
    input_light_off,
    input_rumble_ex,
    input_motion,
    input_touch,
    input_controller_info,
    input_key_state,
};

const LumaInputInjectService kInject = {
    {sizeof(LumaInputInjectService), LUMA_INPUT_INJECT_MAJOR, LUMA_INPUT_INJECT_MINOR},
    inject_begin,
    inject_set,
    inject_end,
};

const LumaInputDevService kDev = {
    {sizeof(LumaInputDevService), LUMA_INPUT_DEV_MAJOR, LUMA_INPUT_DEV_MINOR},
    dev_list,
    dev_open,
    dev_write,
    dev_close,
};

// `input` keeps the records; a mod importing only input.inject or input.dev still has them ended through these.
const LumaServiceProvider kInputProvider = {
    sizeof(LumaServiceProvider), LUMA_INPUT_NAME, &kInput.base, nullptr, nullptr, 0u, nullptr,
    mod_begin, mod_gone, mod_end, registered,
};
const LumaServiceProvider kInjectProvider = {
    sizeof(LumaServiceProvider), LUMA_INPUT_INJECT_NAME, &kInject.base, nullptr, nullptr, 0u, nullptr,
    nullptr, mod_gone, nullptr, registered,
};
const LumaServiceProvider kDevProvider = {
    sizeof(LumaServiceProvider), LUMA_INPUT_DEV_NAME, &kDev.base, nullptr, nullptr, 0u, nullptr,
    nullptr, mod_gone, nullptr, registered,
};
const LumaServiceProvider* const kProviders[] = {&kInputProvider, &kInjectProvider, &kDevProvider};

}  // namespace

std::span<const LumaServiceProvider* const> providers(void (*log)(const char*)) noexcept {
    g_log = log;
    return kProviders;
}

void declare_actions(void (*log)(const char*)) noexcept {
    if (g_log == nullptr) g_log = log;
    declare();
}

void frame_begun() noexcept {
    g_frames.fetch_add(1u, std::memory_order_relaxed);
    g_look_frame.begin();
}

void mouse_frame(const MouseFrame& frame) noexcept {
    g_mouse.present = g_mouse.present || frame.present;
    g_mouse.menu_open = frame.menu_open;
    g_mouse.wheel = frame.wheel;
    g_mouse.buttons = frame.buttons & 0x1Fu;
    g_mouse.over = frame.over;
    if (frame.width > 0.0f && frame.height > 0.0f) {
        g_mouse.dx = g_mouse.seen ? frame.x - g_mouse.px : 0.0f;
        g_mouse.dy = g_mouse.seen ? frame.y - g_mouse.py : 0.0f;
        g_mouse.px = frame.x;
        g_mouse.py = frame.y;
        g_mouse.seen = true;
        // Layout units: 684 down, as far across as the picture's shape makes it (1216 at 16:9).
        const float scale = 684.0f / frame.height;
        g_mouse.x = frame.x * scale;
        g_mouse.y = frame.y * scale;
    } else {
        g_mouse.dx = g_mouse.dy = 0.0f;
    }
}

void game_read(std::uint32_t player, NebulaInputSample* sample, std::uint32_t device, bool motor) noexcept {
    if (!g_mods.load(std::memory_order_acquire) || player >= LUMA_INPUT_PLAYERS || sample == nullptr) {
        return;  // no mod: nothing asks
    }
    if (player == 0u && g_look_on.load(std::memory_order_acquire)) {
        // The look this read carries: what the live controls gathered since the last, added to the frame's (M-060: a
        // world rate above real time reads once a world step). Each mod's scale is applied when it reads (look).
        const std::lock_guard<std::mutex> lock(g_look_mutex);
        g_look_frame.read(g_look_yaw, g_look_pitch, g_look_holding, g_look_device);
        g_look_yaw = g_look_pitch = 0.0f;
        if (g_script_look != 0u) {
            g_look_frame.script(g_script_look - 1u, g_script_yaw, g_script_pitch, LUMA_INPUT_DEVICE_PAD);
        }
    }
    PlayerRead& read = g_players[player];
    const std::uint32_t before = read.device;
    read.read = true;
    read.device = device;
    read.motor = motor;
    read.reads++;
    // A mod's capture (1.5): the game reads a controller at rest, the mod reads the player (game_raw); let go while a
    // host menu is open. An injection still drives the player it injects.
    const bool captured = g_capture_on.load(std::memory_order_acquire) && !g_mouse.menu_open;
    if (!g_active.load(std::memory_order_acquire)) {
        read.raw = game_of(*sample, device, false);
        if (captured) {
            rest(*sample);
        }
        read.game = game_of(*sample, device, false);
        return;
    }
    read.raw = game_of(*sample, device, false);
    Injection& injection = g_injections[player];
    if (g_text_is_open.load(std::memory_order_acquire)) {
        rest(*sample);  // the keyboard is the player's: the game holds still
    } else if (injection.mod != nullptr) {
        rest(*sample);
        if (injection.set) {
            const LumaInputGame& state = injection.state;
            sample->buttons = state.buttons;
            sample->stick[0] = state.stick_x;
            sample->stick[1] = state.stick_y;
            sample->pointer_on = state.pointer_on;
            sample->pointer[0] = state.pointer_x;
            sample->pointer[1] = state.pointer_y;
            sample->spin_presses = state.shake;
            if ((state.motion & LUMA_INPUT_MOTION_TILT) != 0u) {
                for (int i = 0; i < 3; ++i) {
                    sample->lean[i] = state.tilt[i];
                    sample->sub_lean[i] = state.sub_tilt[i];
                }
            }
            if ((state.motion & LUMA_INPUT_MOTION_ROLL) != 0u) {
                sample->pointer_measures |= NEBULA_POINTER_ROLL;
                sample->roll[0] = state.roll[0];
                sample->roll[1] = state.roll[1];
            }
            if ((state.motion & LUMA_INPUT_MOTION_DISTANCE) != 0u) {
                sample->pointer_measures |= NEBULA_POINTER_DISTANCE;
                sample->distance = state.distance;
            }
        }
        injection.set = false;  // the next read is at rest unless the mod sets it again
    } else if (captured) {
        rest(*sample);
    }
    read.game = game_of(*sample, device, injection.mod != nullptr);
    // A change of device is one after an earlier read: the session's first read names the device, it changes nothing.
    if (device != before && read.reads > 1u) {
        for (ModRecord* record : g_records) {
            if (record->watch == nullptr) {
                continue;
            }
            record->changed |= 1u << player;
            (void)kernel()->post(&record->node);
        }
    }
}

PointerChoice pointer_choice() noexcept {
    PointerChoice choice;
    choice.source = static_cast<std::uint8_t>(g_pointer_source.load(std::memory_order_acquire));
    choice.gyro_scale = g_pointer_gyro_scale.load(std::memory_order_relaxed);
    return choice;
}

void set_pointer_sources(std::uint32_t bits) noexcept { g_pointer_sources.store(bits, std::memory_order_release); }

LookChoice look_choice() noexcept {
    LookChoice choice;
    choice.on = g_look_on.load(std::memory_order_acquire);
    return choice;
}

void look_sample(float yaw, float pitch, std::uint32_t device, bool holding) noexcept {
    const std::lock_guard<std::mutex> lock(g_look_mutex);
    if (std::isfinite(yaw) && std::isfinite(pitch)) {
        g_look_yaw += yaw;
        g_look_pitch += pitch;
    }
    if (device != 0u) {
        g_look_device = device;
    }
    g_look_holding = holding;
}

void script_look(std::uint64_t frame, float yaw, float pitch) noexcept {
    if (!std::isfinite(yaw) || !std::isfinite(pitch)) {
        return;
    }
    const std::lock_guard<std::mutex> lock(g_look_mutex);
    g_script_look = frame + 1u;
    g_script_yaw = yaw;
    g_script_pitch = pitch;
}

bool hardware_wanted() noexcept {
    return g_hardware_wanted.load(std::memory_order_acquire);
}

std::uint32_t seats_wanted() noexcept {
    return g_seats.load(std::memory_order_acquire);
}

void publish_hardware(std::uint32_t player, const Hardware& hardware) noexcept {
    if (player < LUMA_INPUT_PLAYERS) {
        g_players[player].hardware = hardware;
    }
}

void publish_keys(const std::array<std::uint64_t, 4>& keys, bool heard) noexcept {
    const std::uint64_t frame = g_frames.load(std::memory_order_relaxed);
    if (frame != g_keys.frame || !g_keys.published) {
        g_keys.before = g_keys.now;
        g_keys.frame = frame;
    }
    g_keys.now = heard ? keys : std::array<std::uint64_t, 4>{};
    if (!heard) {
        g_keys.before = {};  // a menu or a lost window is no press and no release
    }
    g_keys.published = true;
}

void player_gone(std::uint32_t player) noexcept {
    if (player < LUMA_INPUT_PLAYERS) {
        g_players[player] = PlayerRead{};
    }
}

LightChoice light_choice(std::uint32_t player) noexcept {
    LightChoice choice;
    std::uint64_t newest = 0;
    if (player < LUMA_INPUT_PLAYERS) {
        for (const ModRecord* record : g_records) {
            if (record->light[player].set && record->light_at[player] >= newest) {
                newest = record->light_at[player];
                choice = record->light[player];
            }
        }
    }
    return choice;
}

SplitRumble split_rumble(std::uint32_t player) noexcept {
    SplitRumble strongest;
    if (player >= LUMA_INPUT_PLAYERS || !g_active.load(std::memory_order_acquire)) {
        return strongest;
    }
    const std::uint64_t now = g_frames.load(std::memory_order_relaxed);
    for (ModRecord* record : g_records) {
        SplitRumble& split = record->split[player];
        if (now >= record->split_until[player]) {
            split = {};
        }
        if (std::max(split.low, split.high) > std::max(strongest.low, strongest.high)) {
            strongest = split;
        }
    }
    return strongest;
}

std::uint8_t mod_rumble(std::uint32_t player) noexcept {
    if (player >= LUMA_INPUT_PLAYERS || !g_active.load(std::memory_order_acquire)) {
        return 0u;
    }
    float strongest = 0.0f;
    const std::uint64_t now = g_frames.load(std::memory_order_relaxed);
    for (ModRecord* record : g_records) {
        if (record->rumble[player] <= 0.0f) {
            continue;
        }
        if (now >= record->rumble_until[player]) {
            record->rumble[player] = 0.0f;
            continue;
        }
        strongest = std::max(strongest, record->rumble[player]);
    }
    return static_cast<std::uint8_t>(std::lround(strongest * 255.0f));
}

void set_text_entry_available(bool available) noexcept {
    g_text_available.store(available, std::memory_order_release);
}

bool text_open() noexcept {
    return g_text_is_open.load(std::memory_order_acquire);
}

void text_char(char32_t point) noexcept {
    const std::lock_guard<std::mutex> lock(g_text_mutex);
    TextRequest* request = g_text_open;
    if (request == nullptr || request->text.size() >= request->most || !text_takes(*request, point)) {
        return;
    }
    request->text.insert(request->text.begin() + static_cast<std::ptrdiff_t>(request->caret), point);
    request->caret++;
}

void text_utf8(const char* text) noexcept {
    if (text == nullptr) {
        return;
    }
    const std::optional<std::u32string> points = decode_utf8(text);
    if (!points) {
        return;
    }
    for (const char32_t point : *points) {
        text_char(point);
    }
}

void text_key(TextKey key) noexcept {
    const std::lock_guard<std::mutex> lock(g_text_mutex);
    TextRequest* request = g_text_open;
    if (request == nullptr) {
        return;
    }
    switch (key) {
    case TextKey::Enter:
        end_open_text_locked(LUMA_OK);
        break;
    case TextKey::Escape:
        end_open_text_locked(LUMA_E_CANCELLED);
        break;
    case TextKey::Backspace:
        if (request->caret > 0u) {
            request->text.erase(request->caret - 1u, 1u);
            request->caret--;
        }
        break;
    case TextKey::Delete:
        if (request->caret < request->text.size()) {
            request->text.erase(request->caret, 1u);
        }
        break;
    case TextKey::Left:
        request->caret = request->caret > 0u ? request->caret - 1u : 0u;
        break;
    case TextKey::Right:
        request->caret = std::min(request->caret + 1u, request->text.size());
        break;
    case TextKey::Home:
        request->caret = 0u;
        break;
    case TextKey::End:
        request->caret = request->text.size();
        break;
    }
}

void text_focus_lost() noexcept {
    const std::lock_guard<std::mutex> lock(g_text_mutex);
    end_open_text_locked(LUMA_E_CANCELLED);
}

}  // namespace galaxy::luma_input
