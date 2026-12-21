// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// What a setting is: where its value lives, how the file writes it, which values it takes, which row of which page shows it
// and when a change takes effect. galaxy/ui/settings_keys.inc declares every setting once with these parts; the readers and
// writers of the files, the count of changes, Apply, Undo, settings_table.tsv and the tests are made from that list.

#include "galaxy/c_locale_number.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace galaxy::settings {

// The file or owner a value is kept in: config.ini, runtime_settings.ini, its controls part (tune. and bind. lines), the
// phone's on-screen controls (the host's), the update check's file, mods.ini.
enum class Store : std::uint8_t { Config, Runtime, Controls, Touch, Update, Mods };
// None: read from the file and offered nowhere.
enum class Page : std::uint8_t { None, Display, Graphics, Controls, Audio, General, Mods, System, Accessibility };
// When an applied change takes effect. Confirm: at once, kept only when the player says so within 15 seconds. Rebuild: the
// device and swap chain are made again by Apply. NextStart: at the next start of Nebula, nothing to do now. Restart: the
// menu offers the restart it needs.
enum class Scope : std::uint8_t { Now, Confirm, Rebuild, NextStart, Restart };

inline constexpr const char* kStoreNames[] = {"config", "runtime", "controls", "touch", "update", "mods"};
inline constexpr const char* kPageNames[] = {"-", "Display", "Graphics", "Controls", "Audio", "General", "Mods", "System",
                                             "Accessibility"};
inline constexpr const char* kScopeNames[] = {"now", "confirm", "rebuild", "next start", "restart"};

// ---- Reading and writing one value. Each codec has read (false: the text is no value of this setting, which then keeps
// what it had), write, clamp (any value into its range), values (the ones a test walks: both ends, a step in from each and
// those between that matter) and, for settings_table.tsv, kind and domain.

namespace detail {

inline bool same_text(std::string_view a, std::string_view b) noexcept {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
               return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
           });
}

// Digits only.
inline bool read_whole(std::string_view text, unsigned& out) noexcept {
    if (text.empty()) return false;
    std::uint64_t value = 0u;
    for (const char c : text) {
        if (c < '0' || c > '9') return false;
        value = value * 10u + static_cast<unsigned>(c - '0');
        if (value > std::numeric_limits<unsigned>::max()) return false;
    }
    out = static_cast<unsigned>(value);
    return true;
}

// A whole text that is one finite number, whatever the system's decimal mark.
inline bool read_number(std::string_view text, float& out) {
    const std::string copy(text);
    if (copy.empty() || std::isspace(static_cast<unsigned char>(copy.front())) != 0) return false;
    char* end = nullptr;
    errno = 0;
    const float value = galaxy::strtof_c(copy.c_str(), &end);
    if (end != copy.c_str() + copy.size() || errno == ERANGE || !std::isfinite(value)) return false;
    out = value;
    return true;
}

// As many digits as bring the same float back, the point as the decimal mark.
inline std::string write_number(float value) {
    char text[48]{};
    std::snprintf(text, sizeof(text), "%.*g", std::numeric_limits<float>::max_digits10, static_cast<double>(value));
    for (char& c : text) {
        if (c == ',') c = '.';
    }
    return text;
}

}  // namespace detail

struct BoolCodec {
    [[nodiscard]] constexpr const char* kind() const noexcept { return "bool"; }
    [[nodiscard]] bool read(std::string_view text, bool& out) const noexcept {
        if (text == "1" || detail::same_text(text, "true")) return out = true, true;
        if (text == "0" || detail::same_text(text, "false")) return out = false, true;
        return false;
    }
    [[nodiscard]] std::string write(bool value) const { return value ? "1" : "0"; }
    void clamp(bool&) const noexcept {}
    [[nodiscard]] std::vector<std::string> values() const { return {"0", "1"}; }
    [[nodiscard]] std::string domain() const { return "0|1"; }
};
constexpr BoolCodec Bool() noexcept { return {}; }

// A whole number from lo to hi; a number past either end is that end. `step` is the menu's.
struct WholeCodec {
    unsigned lo, hi, step;
    [[nodiscard]] constexpr const char* kind() const noexcept { return "int"; }
    template <class T>
    [[nodiscard]] bool read(std::string_view text, T& out) const noexcept {
        unsigned value = 0u;
        if (!detail::read_whole(text, value)) return false;
        out = static_cast<T>(std::clamp(value, lo, hi));
        return true;
    }
    template <class T>
    [[nodiscard]] std::string write(T value) const {
        return std::to_string(std::clamp(static_cast<unsigned>(value), lo, hi));
    }
    template <class T>
    void clamp(T& value) const noexcept {
        value = static_cast<T>(std::clamp(static_cast<unsigned>(value), lo, hi));
    }
    [[nodiscard]] std::vector<std::string> values() const {
        std::vector<std::string> list;
        for (const unsigned value : {lo, std::min(lo + step, hi), hi - std::min(step, hi - lo), hi}) {
            if (std::string text = std::to_string(value); std::find(list.begin(), list.end(), text) == list.end()) {
                list.push_back(std::move(text));
            }
        }
        return list;
    }
    [[nodiscard]] std::string domain() const {
        return std::to_string(lo) + ".." + std::to_string(hi) + (step > 1u ? "/" + std::to_string(step) : std::string());
    }
};
constexpr WholeCodec Whole(unsigned lo, unsigned hi, unsigned step) noexcept { return {lo, hi, step}; }

// A whole number in a range that nothing outside it stands for (text speed): other numbers are no value.
struct StrictWholeCodec : WholeCodec {
    template <class T>
    [[nodiscard]] bool read(std::string_view text, T& out) const noexcept {
        unsigned value = 0u;
        if (!detail::read_whole(text, value) || value < lo || value > hi) return false;
        out = static_cast<T>(value);
        return true;
    }
};
constexpr StrictWholeCodec StrictWhole(unsigned lo, unsigned hi, unsigned step) noexcept { return {{lo, hi, step}}; }

// 0 (automatic), or lo to hi.
struct AutoWholeCodec {
    unsigned lo, hi, step;
    [[nodiscard]] constexpr const char* kind() const noexcept { return "int"; }
    template <class T>
    [[nodiscard]] bool read(std::string_view text, T& out) const noexcept {
        unsigned value = 0u;
        if (!detail::read_whole(text, value)) return false;
        out = static_cast<T>(value);
        clamp(out);
        return true;
    }
    template <class T>
    [[nodiscard]] std::string write(T value) const {
        clamp(value);
        return std::to_string(static_cast<unsigned>(value));
    }
    template <class T>
    void clamp(T& value) const noexcept {
        if (static_cast<unsigned>(value) != 0u) value = static_cast<T>(std::clamp(static_cast<unsigned>(value), lo, hi));
    }
    [[nodiscard]] std::vector<std::string> values() const {
        return {"0", std::to_string(lo), std::to_string(lo + step), std::to_string(hi - step), std::to_string(hi)};
    }
    [[nodiscard]] std::string domain() const {
        return "0;" + std::to_string(lo) + ".." + std::to_string(hi) + (step > 1u ? "/" + std::to_string(step) : std::string());
    }
};
constexpr AutoWholeCodec AutoWhole(unsigned lo, unsigned hi, unsigned step) noexcept { return {lo, hi, step}; }

// One of a few numbers; another is the nearest below it (the lowest when there is none).
template <std::size_t N>
struct SetCodec {
    std::array<unsigned, N> list;
    [[nodiscard]] constexpr const char* kind() const noexcept { return "set"; }
    template <class T>
    [[nodiscard]] bool read(std::string_view text, T& out) const noexcept {
        unsigned value = 0u;
        if (!detail::read_whole(text, value)) return false;
        out = static_cast<T>(value);
        clamp(out);
        return true;
    }
    template <class T>
    [[nodiscard]] std::string write(T value) const {
        clamp(value);
        return std::to_string(static_cast<unsigned>(value));
    }
    template <class T>
    void clamp(T& value) const noexcept {
        unsigned taken = list[0];
        for (const unsigned allowed : list) {
            if (allowed <= static_cast<unsigned>(value)) taken = allowed;
        }
        value = static_cast<T>(taken);
    }
    [[nodiscard]] std::vector<std::string> values() const {
        std::vector<std::string> texts;
        for (const unsigned value : list) texts.push_back(std::to_string(value));
        return texts;
    }
    [[nodiscard]] std::string domain() const {
        std::string text;
        for (const unsigned value : list) text += (text.empty() ? "" : "|") + std::to_string(value);
        return text;
    }
};
template <class... Values>
constexpr SetCodec<sizeof...(Values)> Set(Values... values) noexcept {
    return {{static_cast<unsigned>(values)...}};
}

// A number with a fraction: lo to hi in the menu's steps, and what a file may name, read_lo to read_hi.
struct NumberCodec {
    float lo, hi, step, read_lo, read_hi;
    [[nodiscard]] constexpr const char* kind() const noexcept { return "float"; }
    [[nodiscard]] bool read(std::string_view text, float& out) const {
        float value = 0.0f;
        if (!detail::read_number(text, value)) return false;
        out = std::clamp(value, read_lo, read_hi);
        return true;
    }
    [[nodiscard]] std::string write(float value) const { return detail::write_number(value); }
    void clamp(float& value) const noexcept {
        if (std::isfinite(value)) value = std::clamp(value, read_lo, read_hi);
    }
    [[nodiscard]] std::vector<std::string> values() const {
        std::vector<std::string> list;
        for (const float value : {read_lo, lo, lo + step, hi - step, hi, read_hi}) {
            if (std::string text = detail::write_number(value); std::find(list.begin(), list.end(), text) == list.end()) {
                list.push_back(std::move(text));
            }
        }
        return list;
    }
    [[nodiscard]] std::string domain() const {
        return detail::write_number(lo) + ".." + detail::write_number(hi) +
               (step > 0.0f ? "/" + detail::write_number(step) : std::string());
    }
};
constexpr NumberCodec Number(float lo, float hi, float step) noexcept { return {lo, hi, step, lo, hi}; }
constexpr NumberCodec Number(float lo, float hi, float step, float read_lo, float read_hi) noexcept {
    return {lo, hi, step, read_lo, read_hi};
}

// One of a list of names; the value is the name's place. A file may hold the name in any case, or the place as a number.
// `numbers`: the file is written with the number (the keys 2.0.0 wrote so). `alias`: a name or a number an older file holds
// that is another's now: "fxaa" and 3 are SMAA.
struct Alias {
    const char* text;
    unsigned value;
};
template <std::size_t N, std::size_t A>
struct NamesCodec {
    std::array<const char*, N> names;
    std::array<Alias, A> aliases;
    bool numbers;
    // What a value out of range becomes (clamp): the last name, unless the setting names a safer one (unknown_as).
    unsigned fallback = static_cast<unsigned>(N - 1u);
    [[nodiscard]] constexpr NamesCodec unknown_as(unsigned value) const noexcept {
        NamesCodec copy = *this;
        copy.fallback = value < N ? value : static_cast<unsigned>(N - 1u);
        return copy;
    }
    // The places a file may hold as a number: all of them, unless the later names are read by name alone (numbers_below).
    unsigned numbered = static_cast<unsigned>(N);
    [[nodiscard]] constexpr NamesCodec numbers_below(unsigned count) const noexcept {
        NamesCodec copy = *this;
        copy.numbered = count < N ? count : static_cast<unsigned>(N);
        return copy;
    }
    [[nodiscard]] constexpr const char* kind() const noexcept { return "enum"; }
    template <class T>
    [[nodiscard]] bool read(std::string_view text, T& out) const noexcept {
        for (const Alias& alias : aliases) {
            if (detail::same_text(text, alias.text)) return out = static_cast<T>(alias.value), true;
        }
        for (std::size_t i = 0; i < N; ++i) {
            if (detail::same_text(text, names[i])) return out = static_cast<T>(i), true;
        }
        unsigned value = 0u;
        if (!detail::read_whole(text, value) || value >= numbered) return false;
        out = static_cast<T>(value);
        return true;
    }
    template <class T>
    [[nodiscard]] std::string write(T value) const {
        clamp(value);
        return numbers && static_cast<unsigned>(value) < numbered ? std::to_string(static_cast<unsigned>(value)) : std::string(names[static_cast<std::size_t>(value)]);
    }
    template <class T>
    void clamp(T& value) const noexcept {
        if (static_cast<std::size_t>(value) >= N) value = static_cast<T>(fallback);
    }
    [[nodiscard]] std::vector<std::string> values() const {
        std::vector<std::string> texts;
        for (std::size_t i = 0; i < N; ++i) texts.push_back(numbers && i < numbered ? std::to_string(i) : std::string(names[i]));
        return texts;
    }
    [[nodiscard]] std::string domain() const {
        std::string text;
        for (const char* name : names) text += (text.empty() ? "" : "|") + std::string(name);
        return text;
    }
};
template <std::size_t N, std::size_t... I>
constexpr std::array<const char*, N> names_of(const char* const (&names)[N], std::index_sequence<I...>) noexcept {
    return {names[I]...};
}
template <std::size_t N, class... Aliases>
constexpr NamesCodec<N, sizeof...(Aliases)> Named(const char* const (&names)[N], Aliases... aliases) noexcept {
    return {names_of(names, std::make_index_sequence<N>{}), {{aliases...}}, false};
}
template <std::size_t N, class... Aliases>
constexpr NamesCodec<N, sizeof...(Aliases)> Numbered(const char* const (&names)[N], Aliases... aliases) noexcept {
    return {names_of(names, std::make_index_sequence<N>{}), {{aliases...}}, true};
}

// A text in a fixed array (a display's name), cut to fit.
struct FixedTextCodec {
    [[nodiscard]] constexpr const char* kind() const noexcept { return "text"; }
    template <std::size_t N>
    [[nodiscard]] bool read(std::string_view text, std::array<char, N>& out) const noexcept {
        out.fill('\0');
        text = text.substr(0u, text.find('\0'));
        std::copy_n(text.begin(), std::min(text.size(), N - 1u), out.begin());
        return true;
    }
    template <std::size_t N>
    [[nodiscard]] std::string write(const std::array<char, N>& value) const {
        return {value.data(), strnlen(value.data(), N)};
    }
    template <std::size_t N>
    void clamp(std::array<char, N>& value) const noexcept {
        value.back() = '\0';
    }
    [[nodiscard]] std::vector<std::string> values() const { return {"", "one", "two"}; }
    [[nodiscard]] std::string domain() const { return "-"; }
};
constexpr FixedTextCodec FixedText() noexcept { return {}; }

// A codec of a type's own, from its functions: read, write and clamp as above, with the values a test walks.
template <class T, std::size_t N>
struct OwnCodec {
    const char* kind_;
    const char* text_domain;
    bool (*read_)(std::string_view, T&);
    std::string (*write_)(const T&);
    void (*clamp_)(T&);
    std::array<const char*, N> walked;
    [[nodiscard]] constexpr const char* kind() const noexcept { return kind_; }
    [[nodiscard]] bool read(std::string_view text, T& out) const { return read_(text, out); }
    [[nodiscard]] std::string write(const T& value) const { return write_(value); }
    void clamp(T& value) const { clamp_(value); }
    [[nodiscard]] std::vector<std::string> values() const { return {walked.begin(), walked.end()}; }
    [[nodiscard]] std::string domain() const { return text_domain; }
};
template <class T, class... Walked>
constexpr OwnCodec<T, sizeof...(Walked)> Own(const char* type, const char* domain, bool (*read)(std::string_view, T&),
                                             std::string (*write)(const T&), void (*clamp)(T&), Walked... walked) noexcept {
    return {type, domain, read, write, clamp, {walked...}};
}

// ---- One setting of a store whose values live in one struct `Owner`, with its type left out. `path`: the member as
// settings_keys.inc names it ("render.chosen.look"); `row`: the menu row it belongs to (one row is one change, however many
// values it sets); `seen`: whether Android, the game's menu and macOS offer it, as settings_table.tsv writes it; `offered`:
// when a page offers it.
struct Descriptor {
    const char* id;
    Store store;
    const char* path;
    const char* key;
    Page page;
    const char* row;
    Scope scope;
    const char* seen;
    const char* label;
    const char* offered;
    const char* type;
    bool (*read)(void* owner, std::string_view text);
    std::string (*write)(const void* owner);
    void (*clamp)(void* owner);
    bool (*same)(const void* a, const void* b);
    void (*copy)(void* to, const void* from);
    std::vector<std::string> (*values)();
    std::string (*domain)();
};

// ---- Every member of a settings struct has a SETTING or a SETTING_EXEMPT: counted as this compiles.

namespace detail {
struct AnyMember {
    template <class T>
    constexpr operator T() const noexcept;
};
template <class T, std::size_t... I>
consteval bool takes_members(std::index_sequence<I...>) {
    return requires { T{(static_cast<void>(I), AnyMember{})...}; };
}
}  // namespace detail

// The members of an aggregate; a C array counts once for each of its elements, and is named once for each ("levels[0]").
template <class T, std::size_t N = 0u>
consteval std::size_t member_count() {
    if constexpr (!detail::takes_members<T>(std::make_index_sequence<N + 1u>{})) {
        return N;
    } else {
        return member_count<T, N + 1u>();
    }
}

// The different members among `paths` directly under `prefix`: of "render.chosen.look" under "render.", "chosen".
template <std::size_t N>
consteval std::size_t named_members(const std::array<std::string_view, N>& paths, std::string_view prefix) {
    const auto member = [prefix](std::string_view path) {
        if (!path.starts_with(prefix)) return std::string_view();
        path.remove_prefix(prefix.size());
        return path.substr(0u, path.find('.'));
    };
    std::size_t count = 0u;
    for (std::size_t i = 0; i < N; ++i) {
        const std::string_view name = member(paths[i]);
        if (name.empty()) continue;
        bool first = true;
        for (std::size_t j = 0; j < i; ++j) first = first && member(paths[j]) != name;
        count += first ? 1u : 0u;
    }
    return count;
}

}  // namespace galaxy::settings
