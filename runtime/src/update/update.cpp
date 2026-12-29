// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The update check's rules and its service (update.h). The platform's transport and install step are in
// update_transport_*.cpp and update_install_*.cpp.
#include "update_internal.h"
#include "galaxy/path_text.h"
#include "galaxy/ui/launcher_model.h"
#include "galaxy/ui/settings_journal.h"

#include "galaxy/atomic_file.h"
#include "galaxy/platform_paths.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <sstream>
#include <thread>
#include <utility>
#include <variant>

#if !defined(_WIN32)
#include <cerrno>
#include <fcntl.h>
#include <unistd.h>
#endif

namespace galaxy::update {

namespace {

constexpr int kCheckTimeoutMs = 15000;
constexpr std::int64_t kCheckIntervalSeconds = 3600;
constexpr std::size_t kMaxListingBytes = 8u << 20;   // a listing is a few hundred kilobytes
constexpr std::size_t kMaxManifestBytes = 4096u;
constexpr std::size_t kMaxSignatureBytes = 65536u;
constexpr std::uint64_t kMaxPackageBytes = 2ull << 30;  // a release without a size in the listing
constexpr std::size_t kNotesLimit = ui::kNotesUnits;
// As Nebula Setup reads it (installer/native/setup_engine.cpp, updater::FindNewer).
constexpr const char* kReleasesUrl = "https://api.github.com/repos/keepvaibin/nebula/releases?per_page=30";

// ---- JSON: the subset a release listing and update-check.json use ----

struct Json;
using JsonObject = std::map<std::string, Json, std::less<>>;
using JsonArray = std::vector<Json>;
struct Json {
    std::variant<std::nullptr_t, bool, double, std::string, JsonArray, JsonObject> value;
    [[nodiscard]] const Json* get(std::string_view key) const {
        const auto* object = std::get_if<JsonObject>(&value);
        if (object == nullptr) return nullptr;
        const auto found = object->find(key);
        return found == object->end() ? nullptr : &found->second;
    }
    [[nodiscard]] std::string text(std::string_view key) const {
        const Json* item = get(key);
        const auto* s = item != nullptr ? std::get_if<std::string>(&item->value) : nullptr;
        return s != nullptr ? *s : std::string();
    }
    [[nodiscard]] double number(std::string_view key) const {
        const Json* item = get(key);
        const auto* n = item != nullptr ? std::get_if<double>(&item->value) : nullptr;
        return n != nullptr ? *n : 0.0;
    }
    [[nodiscard]] bool flag(std::string_view key, bool fallback = false) const {
        const Json* item = get(key);
        const auto* b = item != nullptr ? std::get_if<bool>(&item->value) : nullptr;
        return b != nullptr ? *b : fallback;
    }
};

class JsonReader {
public:
    explicit JsonReader(std::string_view text) : text_(text) {}
    bool read(Json& out) {
        if (!value(out, 0)) return false;
        space();
        return at_ == text_.size();
    }

private:
    void space() {
        while (at_ < text_.size() && (text_[at_] == ' ' || text_[at_] == '\t' || text_[at_] == '\r' || text_[at_] == '\n')) ++at_;
    }
    bool literal(std::string_view word) {
        if (text_.substr(at_, word.size()) != word) return false;
        at_ += word.size();
        return true;
    }
    static void append_utf8(std::string& out, std::uint32_t code) {
        if (code < 0x80u) out += static_cast<char>(code);
        else if (code < 0x800u) {
            out += static_cast<char>(0xC0u | (code >> 6));
            out += static_cast<char>(0x80u | (code & 0x3Fu));
        } else if (code < 0x10000u) {
            out += static_cast<char>(0xE0u | (code >> 12));
            out += static_cast<char>(0x80u | ((code >> 6) & 0x3Fu));
            out += static_cast<char>(0x80u | (code & 0x3Fu));
        } else {
            out += static_cast<char>(0xF0u | (code >> 18));
            out += static_cast<char>(0x80u | ((code >> 12) & 0x3Fu));
            out += static_cast<char>(0x80u | ((code >> 6) & 0x3Fu));
            out += static_cast<char>(0x80u | (code & 0x3Fu));
        }
    }
    bool hex4(std::uint32_t& code) {
        if (at_ + 4u > text_.size()) return false;
        code = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = text_[at_++];
            code <<= 4;
            if (c >= '0' && c <= '9') code |= static_cast<std::uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f') code |= static_cast<std::uint32_t>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') code |= static_cast<std::uint32_t>(c - 'A' + 10);
            else return false;
        }
        return true;
    }
    bool string(std::string& out) {
        if (at_ >= text_.size() || text_[at_] != '"') return false;
        ++at_;
        while (at_ < text_.size()) {
            const char c = text_[at_++];
            if (c == '"') return true;
            if (static_cast<unsigned char>(c) < 0x20u) return false;
            if (c != '\\') {
                out += c;
                continue;
            }
            if (at_ >= text_.size()) return false;
            const char e = text_[at_++];
            switch (e) {
            case '"': out += '"'; break;
            case '\\': out += '\\'; break;
            case '/': out += '/'; break;
            case 'b': out += '\b'; break;
            case 'f': out += '\f'; break;
            case 'n': out += '\n'; break;
            case 'r': out += '\r'; break;
            case 't': out += '\t'; break;
            case 'u': {
                std::uint32_t code = 0;
                if (!hex4(code)) return false;
                if (code >= 0xD800u && code < 0xDC00u) {
                    std::uint32_t low = 0;
                    if (!literal("\\u") || !hex4(low) || low < 0xDC00u || low >= 0xE000u) return false;
                    code = 0x10000u + ((code - 0xD800u) << 10) + (low - 0xDC00u);
                } else if (code >= 0xDC00u && code < 0xE000u) {
                    return false;
                }
                append_utf8(out, code);
                break;
            }
            default: return false;
            }
        }
        return false;
    }
    bool value(Json& out, int depth) {
        if (depth > 64) return false;
        space();
        if (at_ >= text_.size()) return false;
        const char c = text_[at_];
        if (c == '{') {
            ++at_;
            JsonObject object;
            space();
            if (at_ < text_.size() && text_[at_] == '}') {
                ++at_;
                out.value = std::move(object);
                return true;
            }
            for (;;) {
                space();
                std::string key;
                if (!string(key)) return false;
                space();
                if (at_ >= text_.size() || text_[at_++] != ':') return false;
                Json item;
                if (!value(item, depth + 1)) return false;
                object[std::move(key)] = std::move(item);
                space();
                if (at_ >= text_.size()) return false;
                if (text_[at_] == ',') { ++at_; continue; }
                if (text_[at_] == '}') { ++at_; break; }
                return false;
            }
            out.value = std::move(object);
            return true;
        }
        if (c == '[') {
            ++at_;
            JsonArray array;
            space();
            if (at_ < text_.size() && text_[at_] == ']') {
                ++at_;
                out.value = std::move(array);
                return true;
            }
            for (;;) {
                Json item;
                if (!value(item, depth + 1)) return false;
                array.push_back(std::move(item));
                space();
                if (at_ >= text_.size()) return false;
                if (text_[at_] == ',') { ++at_; continue; }
                if (text_[at_] == ']') { ++at_; break; }
                return false;
            }
            out.value = std::move(array);
            return true;
        }
        if (c == '"') {
            std::string s;
            if (!string(s)) return false;
            out.value = std::move(s);
            return true;
        }
        if (literal("true")) { out.value = true; return true; }
        if (literal("false")) { out.value = false; return true; }
        if (literal("null")) { out.value = nullptr; return true; }
        const std::size_t start = at_;
        while (at_ < text_.size() && (std::isdigit(static_cast<unsigned char>(text_[at_])) || text_[at_] == '-' || text_[at_] == '+' ||
                                      text_[at_] == '.' || text_[at_] == 'e' || text_[at_] == 'E')) ++at_;
        if (at_ == start) return false;
        const std::string number(text_.substr(start, at_ - start));
        char* end = nullptr;
        const double parsed = std::strtod(number.c_str(), &end);
        if (end != number.c_str() + number.size()) return false;
        out.value = parsed;
        return true;
    }

    std::string_view text_;
    std::size_t at_ = 0;
};

void write_json_string(std::string& out, std::string_view text) {
    out += '"';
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
    out += '"';
}

// ---- URLs ----

bool served_safely(std::string_view url) {
    if (url.starts_with("https://")) return url.size() > 8u;
    return url.starts_with("http://127.0.0.1:") || url.starts_with("http://127.0.0.1/");  // the tests' server
}

}  // namespace

// ---- Rules ----

int compare_versions(std::string_view a, std::string_view b) noexcept {
    // MAJOR.MINOR.PATCH[-label.N]: a release sorts after its previews (Updater.CompareVersions).
    const auto key = [](std::string_view version) {
        std::array<std::int64_t, 5> k{};
        if (version.empty()) return k;  // before every version, as Updater.CompareVersions has it
        const std::size_t dash = version.find('-');
        const std::string_view numbers = version.substr(0, dash);
        std::size_t at = 0;
        for (int i = 0; i < 3 && at <= numbers.size(); ++i) {
            const std::size_t dot = numbers.find('.', at);
            const std::string_view part = numbers.substr(at, dot == std::string_view::npos ? std::string_view::npos : dot - at);
            std::int64_t value = 0;
            bool digits = !part.empty();
            for (const char c : part) {
                if (c < '0' || c > '9' || value > 1'000'000'000) { digits = false; break; }
                value = value * 10 + (c - '0');
            }
            k[static_cast<std::size_t>(i)] = digits ? value : 0;
            if (dot == std::string_view::npos) break;
            at = dot + 1u;
        }
        k[3] = dash == std::string_view::npos ? 1 : 0;
        if (dash != std::string_view::npos) {
            const std::string_view label = version.substr(dash + 1u);
            const std::size_t dot = label.rfind('.');
            if (dot != std::string_view::npos) {
                std::int64_t value = 0;
                bool digits = dot + 1u < label.size();
                for (const char c : label.substr(dot + 1u)) {
                    if (c < '0' || c > '9' || value > 1'000'000'000) { digits = false; break; }
                    value = value * 10 + (c - '0');
                }
                k[4] = digits ? value : 0;
            }
        }
        return k;
    };
    const auto x = key(a), y = key(b);
    for (std::size_t i = 0; i < x.size(); ++i) {
        if (x[i] != y[i]) return x[i] < y[i] ? -1 : 1;
    }
    return 0;
}

bool is_beta(std::string_view version) noexcept { return version.find('-') != std::string_view::npos; }

bool takes(std::string_view installed, std::string_view version) noexcept {
    return is_beta(installed) || !is_beta(version);
}

std::optional<Release> select_newer(std::string_view listing_json, std::string_view installed, std::string_view release_asset,
                                    std::string_view beta_asset, bool& is_list) {
    Json root;
    is_list = false;
    if (!JsonReader(listing_json).read(root)) return std::nullopt;
    const auto* list = std::get_if<JsonArray>(&root.value);
    if (list == nullptr) return std::nullopt;
    is_list = true;
    std::optional<Release> best;
    for (const Json& item : *list) {
        if (!std::holds_alternative<JsonObject>(item.value) || item.flag("draft")) continue;
        const std::string tag = item.text("tag_name");
        const std::string version = tag.starts_with('v') ? tag.substr(1) : tag;
        if (version.empty() || !takes(installed, version)) continue;
        if (compare_versions(version, best ? std::string_view(best->version) : installed) <= 0) continue;
        const std::string_view asset = is_beta(version) ? beta_asset : release_asset;
        if (asset.empty()) continue;
        Release release;
        release.version = version;
        release.tag = tag;
        const Json* assets = item.get("assets");
        const auto* array = assets != nullptr ? std::get_if<JsonArray>(&assets->value) : nullptr;
        if (array == nullptr) continue;
        for (const Json& entry : *array) {
            const std::string name = entry.text("name");
            const std::string url = entry.text("browser_download_url");
            if (name == asset) {
                release.package_url = url;
                const double size = entry.number("size");
                release.package_bytes = size > 0.0 && size < 1e15 ? static_cast<std::uint64_t>(size) : 0u;
            } else if (name.size() == asset.size() + 9u && name.starts_with(asset) && name.ends_with(".manifest")) {
                release.manifest_url = url;
            } else if (name.size() == asset.size() + 13u && name.starts_with(asset) && name.ends_with(".manifest.sig")) {
                release.manifest_signature_url = url;
            }
        }
        if (!served_safely(release.package_url) || !served_safely(release.manifest_url) || !served_safely(release.manifest_signature_url)) continue;
        release.notes = plain_notes(item.text("body"), kNotesLimit);
        best = std::move(release);
    }
    return best;
}

namespace {

// The comment `<!-- name -->` in `text` from `from` on, spaces around the name or not: its place and its end, or npos.
std::pair<std::size_t, std::size_t> find_comment(std::string_view text, std::string_view name, std::size_t from) {
    for (std::size_t at = from; (at = text.find("<!--", at)) != std::string_view::npos; at += 4u) {
        const std::size_t begin = text.find_first_not_of(" \t", at + 4u);
        if (begin == std::string_view::npos || !text.substr(begin).starts_with(name)) continue;
        const std::size_t end = text.find_first_not_of(" \t", begin + name.size());
        if (end != std::string_view::npos && text.substr(end).starts_with("-->")) return {at, end + 3u};
    }
    return {std::string_view::npos, std::string_view::npos};
}

// What of a release's body the notice shows: what stands between `<!-- nebula-summary -->` and `<!-- /nebula-summary -->`
// (its first such block; GitHub's page shows neither mark, tools/release_check.ps1 refuses notes without them), or,
// without both marks, all of it. Comments are left out, as GitHub leaves them out.
std::string noted_part(std::string_view body) {
    if (const auto open = find_comment(body, "nebula-summary", 0u); open.first != std::string_view::npos) {
        const auto close = find_comment(body, "/nebula-summary", open.second);
        if (close.first != std::string_view::npos) body = body.substr(open.second, close.first - open.second);
    }
    std::string out;
    for (std::size_t at = 0; at < body.size();) {
        const std::size_t open = body.find("<!--", at);
        const std::size_t close = open == std::string_view::npos ? open : body.find("-->", open + 4u);
        out += body.substr(at, close == std::string_view::npos ? std::string_view::npos : open - at);
        if (close == std::string_view::npos) break;
        at = close + 3u;
    }
    return out;
}

}  // namespace

std::string plain_notes(std::string_view body, std::size_t limit) {
    const std::string markdown = noted_part(body);
    // As the Windows prompt shows them (ReleaseNotes.Plain): quotes and headings as their text, list items with a
    // dash, links as their text (and address when it differs), no emphasis or code marks, rules and repeated blank
    // lines dropped.
    std::string out;
    bool blank = true;
    std::size_t at = 0;
    while (at <= markdown.size()) {
        std::size_t end = markdown.find('\n', at);
        if (end == std::string_view::npos) end = markdown.size();
        std::string line(markdown.substr(at, end - at));
        at = end + 1u;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) line.pop_back();
        while (line.starts_with('>')) {
            line.erase(0, 1);
            line.erase(0, line.find_first_not_of(" \t") == std::string::npos ? line.size() : line.find_first_not_of(" \t"));
        }
        {
            std::size_t hashes = 0;
            while (hashes < line.size() && line[hashes] == '#') ++hashes;
            if (hashes >= 1u && hashes <= 6u && hashes < line.size() && (line[hashes] == ' ' || line[hashes] == '\t')) {
                line.erase(0, line.find_first_not_of(" \t", hashes));
            }
        }
        {
            const std::size_t indent = line.find_first_not_of(" \t");
            if (indent != std::string::npos && indent + 1u < line.size() && (line[indent] == '*' || line[indent] == '+') &&
                (line[indent + 1u] == ' ' || line[indent + 1u] == '\t')) {
                line[indent] = '-';
            }
        }
        // A rule: three or more of the same mark and nothing else.
        {
            std::size_t marks = 0;
            bool only = !line.empty();
            for (const char c : line) {
                if (c == '-' || c == '*' || c == '_') ++marks;
                else if (c != ' ' && c != '\t') { only = false; break; }
            }
            if (only && marks >= 3u) line.clear();
        }
        std::string plain;
        for (std::size_t i = 0; i < line.size();) {
            // [text](address)
            if (line[i] == '[') {
                const std::size_t close = line.find("](", i + 1u);
                const std::size_t paren = close == std::string::npos ? std::string::npos : line.find(')', close + 2u);
                if (paren != std::string::npos) {
                    const std::string text = line.substr(i + 1u, close - i - 1u);
                    const std::string address = line.substr(close + 2u, paren - close - 2u);
                    plain += text == address ? address : text + " (" + address + ")";
                    i = paren + 1u;
                    continue;
                }
            }
            // Emphasis and code marks: * _ ` around words (an underscore inside a word stays).
            if (line[i] == '*' || line[i] == '`') {
                ++i;
                continue;
            }
            if (line[i] == '_') {
                const bool inside = i > 0u && i + 1u < line.size() && std::isalnum(static_cast<unsigned char>(line[i - 1u])) &&
                                    std::isalnum(static_cast<unsigned char>(line[i + 1u]));
                if (!inside) {
                    ++i;
                    continue;
                }
            }
            plain += line[i++];
        }
        if (plain.empty()) {
            if (!blank) out += '\n';
            blank = true;
        } else {
            out += plain;
            out += '\n';
            blank = false;
        }
    }
    while (!out.empty() && (out.back() == '\n' || out.back() == ' ')) out.pop_back();
    return ui::notice_notes(out, limit, std::string::npos);
}

// ---- The service ----

namespace {

struct Kept {
    std::optional<Release> release;
    std::int64_t checked = 0;  // seconds since 1970, UTC
    std::string skipped;
    bool enabled = true;
    bool readable = false;
};

struct Check {
    std::mutex mutex;
    std::condition_variable changed;
    bool done = false;
    bool kept = false;         // the answer is in update-check.json too (or there was none to keep)
    bool failed = false;
    bool unreachable = false;  // the probe's verdict, when it came first
    std::optional<Release> release;
};

struct Service {
    std::mutex mutex;
    // Held while update-check.json is written (persist_kept), never with `mutex`: offer() never waits on the disk.
    std::mutex file_mutex;
    std::string installed;
    std::string asset;
    std::shared_ptr<Check> check;
    std::thread worker, probe;
    detail::Transport* transport = nullptr;
    std::filesystem::path data;
    // update-check.json as begin read it, and as this process has written it since (offer reads no file).
    std::optional<Kept> kept;
    // The install.
    std::thread installer;
    std::atomic_bool cancel{false};
    InstallProgress progress;
    bool installing = false;
};

Service& service() {
    static Service* s = new Service();  // never destroyed: threads may still hold it at exit
    return *s;
}

detail::Transport& transport_of(Service& s) { return s.transport != nullptr ? *s.transport : detail::platform_transport(); }

std::filesystem::path cache_path(Service& s) {
    const std::filesystem::path data = !s.data.empty() ? s.data : nebula_data_directory();
    if (data.empty()) {
        return std::filesystem::path();
    }
    return data / "update-check.json";
}

std::int64_t now_seconds() {
    return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

// ISO 8601 UTC ("2026-11-13T18:02:11Z", with or without fractions, as Windows writes "o"), to seconds since 1970.
bool parse_time(std::string_view text, std::int64_t& seconds) {
    // YYYY-MM-DDTHH:MM:SS, digits where the pattern has 9.
    constexpr std::string_view kPattern = "9999-99-99T99:99:99";
    if (text.size() < kPattern.size()) return false;
    for (std::size_t i = 0; i < kPattern.size(); ++i) {
        const bool digit = text[i] >= '0' && text[i] <= '9';
        if (kPattern[i] == '9' ? !digit : text[i] != kPattern[i]) return false;
    }
    const auto field = [&](std::size_t at, std::size_t count) {
        int value = 0;
        for (std::size_t i = at; i < at + count; ++i) value = value * 10 + (text[i] - '0');
        return value;
    };
    const int year = field(0, 4), month = field(5, 2), day = field(8, 2), hour = field(11, 2), minute = field(14, 2), second = field(17, 2);
    if (month < 1 || month > 12 || day < 1 || day > 31) return false;
    // Days from civil (Howard Hinnant's algorithm).
    const int y = year - (month <= 2 ? 1 : 0);
    const int era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - era * 400);
    const unsigned doy = static_cast<unsigned>((153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1);
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    const std::int64_t days = static_cast<std::int64_t>(era) * 146097 + static_cast<std::int64_t>(doe) - 719468;
    seconds = days * 86400 + hour * 3600 + minute * 60 + second;
    return true;
}

std::string format_time(std::int64_t seconds) {
    const std::int64_t days = seconds >= 0 ? seconds / 86400 : (seconds - 86399) / 86400;
    const std::int64_t rest = seconds - days * 86400;
    // Civil from days (Howard Hinnant's algorithm).
    const std::int64_t z = days + 719468;
    const std::int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned doe = static_cast<unsigned>(z - era * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp = (5 * doy + 2) / 153;
    const unsigned d = doy - (153 * mp + 2) / 5 + 1;
    const unsigned m = mp < 10 ? mp + 3 : mp - 9;
    const std::int64_t y = static_cast<std::int64_t>(yoe) + era * 400 + (m <= 2 ? 1 : 0);
    char text[40];
    std::snprintf(text, sizeof(text), "%04lld-%02u-%02uT%02lld:%02lld:%02lldZ", static_cast<long long>(y), m, d,
                  static_cast<long long>(rest / 3600), static_cast<long long>(rest / 60 % 60), static_cast<long long>(rest % 60));
    return text;
}

// update-check.json as it is on disk. Called with the service's lock released: a read never holds it (P-307).
// Nothing when the file is there and cannot be read now (another program holds it): what it says (the check turned off, a
// version skipped) is neither taken for the defaults nor written over, and it is read again when next asked for.
std::optional<Kept> read_kept(const std::filesystem::path& path) {
    Kept kept;
    if (path.empty()) return kept;
    std::string text;
    const io::ReadResult result = io::read_file(path, text);
    if (result == io::ReadResult::Held) {
        io::hold_writes(path);
        return std::nullopt;
    }
    io::allow_writes(path);
    if (result != io::ReadResult::Found || text.size() > kMaxListingBytes) return kept;
    if (text.starts_with("\xEF\xBB\xBF")) text.erase(0, 3);  // a byte order mark
    Json root;
    if (!JsonReader(text).read(root) || !std::holds_alternative<JsonObject>(root.value)) return kept;
    kept.enabled = root.flag("update_check", true);
    kept.skipped = root.text("skipped");
    if (!parse_time(root.text("checkedUtc"), kept.checked)) return kept;
    kept.readable = true;
    const std::string version = root.text("version");
    if (version.empty()) return kept;
    Release release;
    release.version = version;
    release.tag = root.text("tag");
    release.notes = root.text("notes");
    release.package_url = root.text("setupUrl");
    release.manifest_signature_url = root.text("signatureUrl");
    release.manifest_url = root.text("manifestUrl");
    const double size = root.number("setupSize");
    release.package_bytes = size > 0.0 && size < 1e15 ? static_cast<std::uint64_t>(size) : 0u;
    if (!release.package_url.empty() && !release.manifest_url.empty() && !release.manifest_signature_url.empty()) {
        kept.release = std::move(release);
    }
    return kept;
}

// The kept answer in memory, read from update-check.json first when it is not: the read with the lock released, the
// first answer set kept (P-307).
void load_kept(Service& s) {
    std::filesystem::path path;
    {
        std::lock_guard lock(s.mutex);
        if (s.kept) return;
        path = cache_path(s);
    }
    std::optional<Kept> read = read_kept(path);
    std::lock_guard lock(s.mutex);
    if (!s.kept) s.kept = std::move(read);
}

std::string kept_text(const Kept& kept) {
    std::string out = "{\n  \"checkedUtc\": ";
    write_json_string(out, format_time(kept.checked));
    if (!kept.enabled) out += ",\n  \"update_check\": false";
    if (!kept.skipped.empty()) {
        out += ",\n  \"skipped\": ";
        write_json_string(out, kept.skipped);
    }
    if (kept.release) {
        const Release& r = *kept.release;
        const std::pair<const char*, const std::string*> fields[] = {
            {"version", &r.version}, {"tag", &r.tag}, {"notes", &r.notes}, {"setupUrl", &r.package_url},
            {"signatureUrl", &r.manifest_signature_url}, {"manifestUrl", &r.manifest_url}};
        for (const auto& [name, value] : fields) {
            out += ",\n  \"";
            out += name;
            out += "\": ";
            write_json_string(out, *value);
        }
        out += ",\n  \"setupSize\": " + std::to_string(r.package_bytes);
        out += ",\n  \"prerelease\": ";
        out += is_beta(r.version) ? "true" : "false";
    }
    out += "\n}\n";
    return out;
}

bool write_kept(const std::filesystem::path& path, const Kept& kept) {
    if (path.empty()) return false;
    std::error_code ignored;
    std::filesystem::create_directories(path.parent_path(), ignored);
    // Never between an Apply's text of this file and its place (settings_journal.h).
    const std::lock_guard<std::mutex> writing(settings::files_mutex());
    return io::write_file_atomically(path, kept_text(kept));
}

// The kept answer as it is now to update-check.json, outside `mutex`. Writers queue on file_mutex and each takes the
// state when its turn comes, so the file ends as the latest state whatever order the writers ran in.
bool persist_kept(Service& s) {
    std::lock_guard file_lock(s.file_mutex);
    Kept snapshot;
    std::filesystem::path path;
    {
        std::lock_guard lock(s.mutex);
        if (!s.kept) return false;
        snapshot = *s.kept;
        path = cache_path(s);
    }
    return write_kept(path, snapshot);
}

bool offered(const std::optional<Release>& release, std::string_view installed, std::string_view skipped) {
    if (!release || compare_versions(release->version, installed) <= 0 || !takes(installed, release->version)) return false;
    return skipped.empty() || compare_versions(release->version, skipped) > 0;
}

void join_quietly(std::thread& thread) {
    if (thread.joinable()) thread.join();
}

}  // namespace

namespace {

// Starts a check (s.mutex held): the listing on one thread, the reachability probe on another. An earlier check's
// threads are let go: each holds its own Check, and the service is never destroyed.
void start_check(Service& s) {
    if (s.worker.joinable()) s.worker.detach();
    if (s.probe.joinable()) s.probe.detach();
    auto check = std::make_shared<Check>();
    s.check = check;
    detail::Transport* transport = &transport_of(s);
    const std::string installed = s.installed;
    const std::string release_asset = detail::platform_asset(false), beta_asset = detail::platform_asset(true);
    s.worker = std::thread([check, transport, installed, release_asset, beta_asset] {
        std::string body;
        const int status = transport->get(kReleasesUrl, body, kMaxListingBytes, kCheckTimeoutMs);
        bool is_list = false;
        std::optional<Release> release;
        if (status == 200) release = select_newer(body, installed, release_asset, beta_asset, is_list);
        Service& owner = service();
        if (is_list) {
            // Kept as the next start's answer (in memory now, on disk below); a failed check (offline, portal, rate
            // limit) keeps the last one. begin read the file, so `kept` is set.
            std::lock_guard service_lock(owner.mutex);
            Kept next = owner.kept ? *owner.kept : Kept{};
            next.release = release;
            next.checked = now_seconds();
            next.readable = true;
            owner.kept = std::move(next);
        }
        {
            // The answer first: offer() takes it within its budget whatever the disk does next.
            std::lock_guard check_lock(check->mutex);
            check->done = true;
            check->failed = !is_list;
            check->release = release;
            check->changed.notify_all();
        }
        if (is_list) persist_kept(owner);
        std::lock_guard check_lock(check->mutex);
        check->kept = true;
        check->changed.notify_all();
    });
    s.probe = std::thread([check, transport] {
        const bool unreachable = transport->unreachable(kReleasesUrl);
        std::lock_guard check_lock(check->mutex);
        if (!unreachable) return;
        check->unreachable = true;
        check->changed.notify_all();
    });
}

}  // namespace

namespace {
// RecompLauncher installs and updates the games it starts (RECOMPLAUNCHER=1): the game it started never updates itself.
bool launcher_manages() noexcept {
#if defined(_WIN32)
    char value[4]{};
    return GetEnvironmentVariableA("RECOMPLAUNCHER", value, sizeof value) == 1u && value[0] == '1';
#else
    const char* value = std::getenv("RECOMPLAUNCHER");
    return value != nullptr && std::string_view(value) == "1";
#endif
}
}  // namespace

void begin(std::string_view installed_version) {
    if (launcher_manages()) return;
    Service& s = service();
    std::filesystem::path path;
    {
        std::lock_guard lock(s.mutex);
        if (s.check) return;
        path = cache_path(s);
    }
    std::optional<Kept> read = read_kept(path);  // the disk, with the lock released
    std::lock_guard lock(s.mutex);
    if (s.check) return;
    s.installed = std::string(installed_version);
    s.asset = detail::platform_asset(is_beta(installed_version));
    if (s.asset.empty() || !read) return;  // held: whether the player turned the check off is not known, so none is made
    s.kept = std::move(read);
    const Kept& kept = *s.kept;
    const std::int64_t now = now_seconds();
    if (!kept.enabled) return;
    if (kept.readable && kept.checked <= now && now - kept.checked < kCheckIntervalSeconds) return;
    start_check(s);
}

namespace {
// offer() and found(): a skipped version only with `skipped_too`.
std::optional<Release> answer(int budget_ms, bool skipped_too) {
    Service& s = service();
    std::shared_ptr<Check> check;
    std::string installed;
    {
        std::lock_guard lock(s.mutex);
        check = s.check;
        installed = s.installed;
    }
    if (installed.empty()) return std::nullopt;  // begin was not called, or the check is off
    if (check) {
        std::unique_lock lock(check->mutex);
        check->changed.wait_for(lock, std::chrono::milliseconds(std::max(0, budget_ms)),
                                [&] { return check->done || check->unreachable; });
        if (check->done && !check->failed) {
            std::lock_guard service_lock(s.mutex);
            const std::string skipped = s.kept && !skipped_too ? s.kept->skipped : std::string();
            return offered(check->release, installed, skipped) ? check->release : std::nullopt;
        }
    }
    std::lock_guard service_lock(s.mutex);
    if (!s.kept) return std::nullopt;
    return offered(s.kept->release, installed, skipped_too ? std::string() : s.kept->skipped) ? s.kept->release : std::nullopt;
}
}  // namespace

std::optional<Release> offer(int budget_ms) { return answer(budget_ms, false); }

std::optional<Release> poll() { return offer(0); }

std::optional<Release> found() { return answer(0, true); }

bool skip(std::string_view version) {
    Service& s = service();
    load_kept(s);
    std::unique_lock lock(s.mutex);
    if (!s.kept) return false;  // held: nothing is known to add the skip to, and nothing is written
    Kept kept = *s.kept;
    if (!kept.readable) kept.checked = 0;  // no answer yet: the next start checks
    if (!kept.skipped.empty() && compare_versions(kept.skipped, version) >= 0) return true;
    kept.skipped = std::string(version);
    s.kept = std::move(kept);
    lock.unlock();
    return persist_kept(s);
}

bool check_enabled() {
    Service& s = service();
    load_kept(s);
    std::lock_guard lock(s.mutex);
    return s.kept && s.kept->enabled;  // held: Nebula does not check by itself
}

namespace {
// With s.mutex held. False: that is the answer already.
bool take_check_enabled(Service& s, bool on) {
    if (!s.kept || s.kept->enabled == on) return false;  // held: the file's switch stays as the player left it
    s.kept->enabled = on;
    if (!s.kept->readable) s.kept->checked = 0;  // no answer yet: the next start checks
    return true;
}
}  // namespace

void set_check_enabled(bool on, const ui::CommitToken&) {
    Service& s = service();
    load_kept(s);
    std::lock_guard lock(s.mutex);
    (void)take_check_enabled(s, on);
}

void set_check_enabled(bool on, ui::EngineCaller) {
    Service& s = service();
    load_kept(s);
    {
        std::lock_guard lock(s.mutex);
        if (!take_check_enabled(s, on)) return;
    }
    persist_kept(s);
}

CheckFile check_file_with(bool on) {
    Service& s = service();
    load_kept(s);
    std::lock_guard lock(s.mutex);
    Kept kept = s.kept.value_or(Kept{});
    if (kept.enabled != on && !kept.readable) kept.checked = 0;
    kept.enabled = on;
    return {cache_path(s), kept_text(kept)};
}

bool check_now(std::string_view installed_version) {
    Service& s = service();
    std::shared_ptr<Check> running;
    {
        std::lock_guard lock(s.mutex);
        running = s.check;
    }
    if (running) {
        std::lock_guard check_lock(running->mutex);
        if (!running->done) return false;
    }
    load_kept(s);
    std::lock_guard lock(s.mutex);
    if (s.check != running) return false;  // another caller started one meanwhile
    if (s.installed.empty()) {
        s.installed = std::string(installed_version);
        s.asset = detail::platform_asset(is_beta(installed_version));
    }
    if (s.asset.empty()) return false;
    start_check(s);
    return true;
}

CheckState check_state() {
    Service& s = service();
    std::shared_ptr<Check> check;
    bool readable = false;
    {
        std::lock_guard lock(s.mutex);
        if (s.asset.empty()) return detail::platform_asset(false).empty() ? CheckState::Unavailable : CheckState::Idle;
        check = s.check;
        readable = s.kept && s.kept->readable;
    }
    if (found()) return CheckState::Available;
    if (check) {
        std::lock_guard check_lock(check->mutex);
        if (!check->done) return CheckState::Checking;
        return check->failed ? CheckState::Failed : CheckState::UpToDate;
    }
    return readable ? CheckState::UpToDate : CheckState::Idle;
}

void finish() {
    Service& s = service();
    std::shared_ptr<Check> check;
    {
        std::lock_guard lock(s.mutex);
        check = s.check;
    }
    if (!check) return;
    std::unique_lock lock(check->mutex);
    check->changed.wait_for(lock, std::chrono::milliseconds(kCheckTimeoutMs + 1000), [&] { return check->kept; });
}

// ---- The install ----

namespace detail {

// The waits between an install's tries that bring nothing, one for each, in milliseconds, and the free space of a folder's disk
// (UINT64_MAX when it does not say). The tests set both.
namespace {
std::mutex g_install_mutex;
std::vector<unsigned> g_install_waits{2000u, 5000u, 15000u, 30000u, 30000u};
std::uint64_t g_free_space_for_tests = UINT64_MAX;
}  // namespace

std::vector<unsigned> install_waits() {
    const std::lock_guard<std::mutex> lock(g_install_mutex);
    return g_install_waits;
}
void set_install_waits_for_tests(std::vector<unsigned> milliseconds) {
    const std::lock_guard<std::mutex> lock(g_install_mutex);
    g_install_waits = std::move(milliseconds);
}
void set_free_space_for_tests(std::uint64_t bytes) {
    const std::lock_guard<std::mutex> lock(g_install_mutex);
    g_free_space_for_tests = bytes;
}
std::uint64_t free_space(const std::filesystem::path& folder) {
    {
        const std::lock_guard<std::mutex> lock(g_install_mutex);
        if (g_free_space_for_tests != UINT64_MAX) return g_free_space_for_tests;
    }
    std::error_code error;
    const std::filesystem::space_info space = std::filesystem::space(folder, error);
    return error ? UINT64_MAX : space.available;
}

}  // namespace detail

bool can_install() noexcept { return !launcher_manages() && detail::platform_can_install(); }

InstallProgress install_progress() {
    Service& s = service();
    std::lock_guard lock(s.mutex);
    return s.progress;
}

void cancel_install() { service().cancel.store(true, std::memory_order_relaxed); }

namespace {

void set_progress(InstallState state, std::uint64_t bytes, std::uint64_t total, std::string error = {}) {
    Service& s = service();
    std::lock_guard lock(s.mutex);
    s.progress = {state, bytes, total, std::move(error)};
    if (state == InstallState::Restart || state == InstallState::Failed || state == InstallState::Canceled) s.installing = false;
}

bool file_sha256(const std::filesystem::path& path, std::string& hex, std::uint64_t& size) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    detail::Sha256 sha;
    std::vector<char> buffer(1u << 16);
    size = 0;
    while (in) {
        in.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        const std::streamsize got = in.gcount();
        if (got <= 0) break;
        sha.update(buffer.data(), static_cast<std::size_t>(got));
        size += static_cast<std::uint64_t>(got);
    }
    const auto digest = sha.finish();
    static constexpr char kHex[] = "0123456789abcdef";
    hex.clear();
    for (const std::uint8_t byte : digest) {
        hex += kHex[byte >> 4];
        hex += kHex[byte & 15u];
    }
    return true;
}

void install(Release release, std::string installed, std::string asset, detail::Transport* transport, std::filesystem::path data) {
    const std::filesystem::path staging = data / "update-staging";
    Service& s = service();
    const auto canceled = [&] { return s.cancel.load(std::memory_order_relaxed); };
    // The signed manifest first: what it names is the only package this install takes.
    std::string manifest, signature;
    if (transport->get(release.manifest_url, manifest, kMaxManifestBytes, kCheckTimeoutMs) != 200 ||
        transport->get(release.manifest_signature_url, signature, kMaxSignatureBytes, kCheckTimeoutMs) != 200) {
        set_progress(canceled() ? InstallState::Canceled : InstallState::Failed, 0, release.package_bytes, "manifest download failed");
        return;
    }
    while (!signature.empty() && (signature.back() == '\n' || signature.back() == '\r' || signature.back() == ' ')) signature.pop_back();
    if (!verify_signature(manifest, signature)) {
        set_progress(InstallState::Failed, 0, release.package_bytes, "the manifest is not signed by the Nebula release key");
        return;
    }
    const detail::Manifest signed_for = detail::parse_manifest(manifest);
    const std::string& version = signed_for.version;
    const std::string& sha = signed_for.sha256;
    const std::uint64_t size = signed_for.size;
    // Monotonic: the signed version is this release's and newer than the running one (no replay, no downgrade), and
    // the package is this platform's (one key signs every platform's manifest).
    if (!detail::manifest_takes(signed_for, release.version, installed, asset)) {
        set_progress(InstallState::Failed, 0, size,
                     signed_for.asset != asset ? "the signed manifest is for another package" : "the signed manifest names another version");
        return;
    }
    std::error_code error;
    std::filesystem::create_directories(staging, error);
    const std::filesystem::path package = staging / ("update-" + version + ".partial");
    set_progress(InstallState::Downloading, 0, size);
    const auto length = [&package] {
        std::error_code none;
        const std::uint64_t bytes = std::filesystem::file_size(package, none);
        return none ? std::uint64_t{0} : bytes;
    };
    // Room for the rest of the package and for its files unpacked beside it. A disk that does not say is tried.
    const std::uint64_t room = detail::free_space(staging);
    const std::uint64_t needed = size - std::min(length(), size) + size + size / 5u;
    if (room < needed) {
        set_progress(InstallState::Failed, 0, size,
                     "not enough room: " + std::to_string(needed) + " bytes needed, " + std::to_string(room) + " free");
        return;
    }
    // A connection that breaks keeps what came, and the next try goes on from there (Transport::download asks for the
    // rest). Only a whole file that is not the signed one starts again from nothing, once.
    unsigned silent = 0;  // tries in a row that brought nothing
    bool mismatched = false;
    for (;;) {
        const std::uint64_t had = length();
        const int status = transport->download(release.package_url, package, size, s.cancel, [size](std::uint64_t bytes) {
            set_progress(InstallState::Downloading, bytes, size);
        });
        if (canceled()) {
            set_progress(InstallState::Canceled, 0, size);
            return;
        }
        const std::uint64_t have = length();
        // 416: the server's file ends where ours does, short of the signed size. It is not the signed file, as one with a wrong hash is not.
        if (status == -2 || status == 416 || have >= size) {
            set_progress(InstallState::Verifying, size, size);
            std::string hex;
            std::uint64_t got = 0;
            if (status != -2 && have >= size && file_sha256(package, hex, got) && got == size && hex == sha) {
                set_progress(InstallState::Installing, size, size);
                std::string why;
#if !defined(_WIN32)
                // Nebula Setup does this on Windows, in the same form and the same place.
                detail::keep_player_data(data, installed);
#endif
                if (!detail::platform_install(package, why)) {
                    std::filesystem::remove(package, error);
                    set_progress(InstallState::Failed, size, size, why);
                    return;
                }
                set_progress(InstallState::Restart, size, size);
                return;
            }
            std::filesystem::remove(package, error);
            if (mismatched) {
                set_progress(InstallState::Failed, 0, size, "the download does not match the signed manifest");
                return;
            }
            mismatched = true;
            set_progress(InstallState::Downloading, 0, size);
            continue;
        }
        // Short of the signed length: the line, the server or the disk.
        if (status >= 400 && status < 500 && status != 408 && status != 429) {
            set_progress(InstallState::Failed, have, size, "the server answered " + std::to_string(status));
            return;
        }
        if (detail::free_space(staging) < 1024u * 1024u) {
            set_progress(InstallState::Failed, have, size, "the disk is full");
            return;
        }
        silent = have > had ? 0u : silent + 1u;
        const std::vector<unsigned> waits = detail::install_waits();
        if (silent >= waits.size()) {
            set_progress(InstallState::Failed, have, size, status >= 500 ? "the server answered " + std::to_string(status) + "; what came is kept for the next try"
                                       : std::string("the connection broke; what came is kept for the next try"));
            return;
        }
        const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(waits[silent]);
        while (!canceled() && std::chrono::steady_clock::now() < until) std::this_thread::sleep_for(std::chrono::milliseconds(20));
        if (canceled()) {
            set_progress(InstallState::Canceled, 0, size);
            return;
        }
    }
}

}  // namespace

bool start_install(const Release& release) {
    if (!detail::platform_can_install()) return false;
    Service& s = service();
    std::lock_guard lock(s.mutex);
    const std::filesystem::path data = !s.data.empty() ? s.data : nebula_data_directory();
    if (s.installing || s.installed.empty() || data.empty()) return false;
    join_quietly(s.installer);
    s.installing = true;
    s.cancel.store(false, std::memory_order_relaxed);
    s.progress = {InstallState::Downloading, 0, release.package_bytes, {}};
    // The release's own package: a beta install updating to its final release takes the release's.
    s.installer = std::thread(install, release, s.installed, detail::platform_asset(is_beta(release.version)), &transport_of(s), data);
    return true;
}

namespace detail {

Manifest parse_manifest(std::string_view text) {
    std::map<std::string, std::string, std::less<>> fields;
    std::istringstream lines{std::string(text)};
    std::string line;
    while (std::getline(lines, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const std::size_t equals = line.find('=');
        if (equals != std::string::npos) fields[line.substr(0, equals)] = line.substr(equals + 1u);
    }
    Manifest manifest;
    manifest.version = fields["version"];
    manifest.sha256 = fields["sha256"];
    manifest.asset = fields["asset"];
    try { manifest.size = std::stoull(fields["size"]); } catch (...) { manifest.size = 0; }
    return manifest;
}

bool manifest_takes(const Manifest& manifest, std::string_view version, std::string_view installed, std::string_view asset) {
    return !manifest.version.empty() && manifest.version == version && compare_versions(manifest.version, installed) > 0 &&
           manifest.sha256.size() == 64u && manifest.size != 0u && manifest.size <= kMaxPackageBytes && !asset.empty() &&
           manifest.asset == asset;
}

bool flush_path(const std::filesystem::path& path) noexcept {
#if defined(_WIN32)
    (void)path;  // no install of Windows comes this way: Nebula Setup writes its files through (installer/native)
    return true;
#else
    const int file = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (file < 0) return false;
    // A file system that has no flush of a folder says EINVAL: its renames are then as safe as it makes them.
    const bool flushed = ::fsync(file) == 0 || errno == EINVAL;
    ::close(file);
    return flushed;
#endif
}

bool flush_tree(const std::filesystem::path& folder) {
    namespace fs = std::filesystem;
    std::error_code failure;
    bool whole = true;
    for (fs::recursive_directory_iterator at(folder, failure), end; !failure && at != end; at.increment(failure)) {
        if (at->is_symlink(failure)) continue;  // its name is in its folder, and its target is a file of this tree
        whole = flush_path(at->path()) && whole;
    }
    return whole && !failure && flush_path(folder);
}

// As installer/native/setup_engine.cpp snapshot::Take keeps them: the folder's name, what is in it and how many are kept.
namespace {

// The copies in update-backup, newest first: the folders named for a version (a number first). A half copy (.partial) and a
// folder of another name are none.
std::vector<std::filesystem::path> kept_copies(const std::filesystem::path& folder) {
    namespace fs = std::filesystem;
    std::vector<std::pair<fs::file_time_type, fs::path>> found;
    std::error_code failure;
    for (const fs::directory_entry& entry : fs::directory_iterator(folder, failure)) {
        const std::string name = galaxy::path_text(entry.path().filename());
        if (name.empty() || name.front() < '0' || name.front() > '9' || entry.path().extension() == ".partial") continue;
        if (entry.is_directory(failure)) found.emplace_back(entry.last_write_time(failure), entry.path());
    }
    std::sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    std::vector<fs::path> copies;
    for (auto& [time, path] : found) copies.push_back(std::move(path));
    return copies;
}

// Two folders hold the same files with the same bytes.
bool same_files(const std::filesystem::path& a, const std::filesystem::path& b) {
    namespace fs = std::filesystem;
    const auto files = [](const fs::path& root) {
        std::map<fs::path, fs::path> found;
        for (const fs::directory_entry& entry : fs::recursive_directory_iterator(root)) {
            if (!entry.is_directory()) found.emplace(entry.path().lexically_relative(root), entry.path());
        }
        return found;
    };
    const auto first = files(a), second = files(b);
    if (first.size() != second.size()) return false;
    for (const auto& [name, path] : first) {
        const auto other = second.find(name);
        if (other == second.end() || fs::is_symlink(path) != fs::is_symlink(other->second)) return false;
        if (fs::is_symlink(path)) {
            if (fs::read_symlink(path) != fs::read_symlink(other->second)) return false;
            continue;
        }
        if (fs::file_size(path) != fs::file_size(other->second)) return false;
        std::ifstream one(path, std::ios::binary), two(other->second, std::ios::binary);
        if (!one || !two || !std::equal(std::istreambuf_iterator<char>(one), std::istreambuf_iterator<char>(),
                                        std::istreambuf_iterator<char>(two), std::istreambuf_iterator<char>()))
            return false;
    }
    return true;
}

}  // namespace

void keep_player_data(const std::filesystem::path& data, std::string_view version) {
    namespace fs = std::filesystem;
    constexpr std::uintmax_t kSmallFile = 1u << 20u, kModsBudget = 64u << 20u;
    constexpr std::size_t kKeptCopies = 3u;
    std::string name(version);
    for (char& c : name) {
        if (c == '/' || c == '\\' || c == ':' || static_cast<unsigned char>(c) < 32u) c = '_';
    }
    if (name.empty() || name.front() == '.' || data.empty()) return;
    const fs::path folder = data / "update-backup";
    std::error_code failure;
    if (!fs::is_directory(data, failure)) return;
    // One copy for each update, not one for each version: the version that ran and when.
    const std::time_t now = std::time(nullptr);
    std::tm local{};
#if defined(_WIN32)
    localtime_s(&local, &now);
#else
    localtime_r(&now, &local);
#endif
    char stamp[24] = {};
    std::strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", &local);
    const std::string stamped = name + "_" + stamp;
    fs::path target = folder / stamped;
    for (int n = 2; fs::exists(target, failure); ++n) target = folder / (stamped + "-" + std::to_string(n));
    fs::path partial = target;
    partial += ".partial";
    const auto give_up = [&](const std::string& why) {
        std::fprintf(stderr, "[update] the saves and settings could not be copied aside (the update goes on; it does not touch them): %s\n", why.c_str());
        fs::remove_all(partial, failure);
    };
    try {
        fs::remove_all(partial);
        fs::create_directories(partial);
        std::size_t copied = 0u;
        for (const char* part : {"saves", "settings", "nand"}) {
            if (!fs::is_directory(data / part)) continue;
            fs::copy(data / part, partial / part, fs::copy_options::recursive | fs::copy_options::copy_symlinks);
            ++copied;
        }
        for (const fs::directory_entry& entry : fs::directory_iterator(data)) {
            if (entry.is_symlink() || !entry.is_regular_file() || entry.file_size() > kSmallFile) continue;
            fs::copy_file(entry.path(), partial / entry.path().filename());
            ++copied;
        }
        std::uintmax_t left = kModsBudget;
        std::size_t skipped = 0u;
        if (fs::is_directory(data / "mods")) {
            for (const fs::directory_entry& entry : fs::recursive_directory_iterator(data / "mods")) {
                if (entry.is_symlink() || !entry.is_regular_file()) continue;
                const std::uintmax_t size = entry.file_size();
                if (size > kSmallFile || size > left) {
                    ++skipped;
                    continue;
                }
                left -= size;
                const fs::path to = partial / fs::relative(entry.path(), data);
                fs::create_directories(to.parent_path());
                fs::copy_file(entry.path(), to);
                ++copied;
            }
        }
        if (copied == 0u) {
            fs::remove_all(partial);
            return;
        }
        if (!flush_tree(partial)) {
            give_up("the disk did not take them");
            return;
        }
        const std::vector<fs::path> older = kept_copies(folder);
        std::error_code moved;
        galaxy::io::move_path(partial, target, moved);
        if (moved) {
            give_up(moved.message());
            return;
        }
        (void)flush_path(folder);
        std::fprintf(stderr, "[update] the saves, settings and small mod files of %s are copied to %s (%zu larger files were left out)\n", name.c_str(),
                     galaxy::path_text(target).c_str(), skipped);
        // Nothing changed since the copy before: this one takes its place, so that copies of one state push no others out.
        if (!older.empty() && same_files(older.front(), target)) fs::remove_all(older.front(), failure);
        const std::vector<fs::path> copies = kept_copies(folder);
        std::string kept;
        for (std::size_t n = 0u; n < copies.size(); ++n) {
            if (n >= kKeptCopies) fs::remove_all(copies[n], failure);
            else kept += (kept.empty() ? "" : ", ") + galaxy::path_text(copies[n].filename());
        }
        std::fprintf(stderr, "[update] the copies kept in %s: %s\n", galaxy::path_text(folder).c_str(), kept.c_str());
    } catch (const std::exception& error) {
        give_up(error.what());
    }
}

std::filesystem::path versioned_root(const std::filesystem::path& program) {
    if (program.empty() || !program.has_parent_path() || program.parent_path().filename() != "versions") return {};
    const std::filesystem::path root = program.parent_path().parent_path();
    std::error_code error;
    if (!std::filesystem::is_regular_file(root / "current.json", error) ||
        !std::filesystem::is_regular_file(root / "nebula-launch", error)) {
        return {};
    }
    return root;
}

namespace {

// A version folder's list of its files (nebula-files.txt, one path a line, inside the folder): what an update and uninstall.sh take
// away. installer/linux/nebula-game.sh game_list writes the same.
constexpr const char* kFileList = "nebula-files.txt";

std::vector<std::string> read_list(const std::filesystem::path& list) {
    std::ifstream file(list, std::ios::binary);
    std::vector<std::string> names;
    for (std::string name; std::getline(file, name);) {
        if (!name.empty()) names.push_back(name);
    }
    return names;
}

// Takes from `folder` the files `names` names, then the folders that left empty and `folder` itself when empty. Nothing else is
// touched: a name that leads out of the folder, or through a link, is left.
void remove_listed(const std::filesystem::path& folder, const std::vector<std::string>& names) {
    namespace fs = std::filesystem;
    std::error_code failure;
    std::set<fs::path, std::greater<>> inner;  // a folder sorts after its parent: the deepest first
    for (const std::string& name : names) {
        const fs::path relative = galaxy::text_path(name);
        if (relative.empty() || relative.has_root_path() || std::find(relative.begin(), relative.end(), fs::path("..")) != relative.end()) continue;
        bool linked = false;
        for (fs::path parent = relative.parent_path(); !parent.empty(); parent = parent.parent_path()) {
            linked = linked || fs::is_symlink(folder / parent, failure);
        }
        if (linked) continue;
        for (fs::path parent = relative.parent_path(); !parent.empty(); parent = parent.parent_path()) inner.insert(parent);
        const fs::path file = folder / relative;
        if (!fs::is_directory(fs::symlink_status(file, failure))) fs::remove(file, failure);
    }
    for (const fs::path& sub : inner) fs::remove(folder / sub, failure);  // only when empty
    fs::remove(folder, failure);
}

// A version folder taken away: by its own list, else (one installed before there were lists) by `other`, and only when the program
// and the importer are in it. A folder that is neither stays as it is.
void remove_version(const std::filesystem::path& folder, const std::vector<std::string>& other) {
    std::error_code failure;
    if (std::filesystem::is_regular_file(folder / kFileList, failure)) {
        remove_listed(folder, read_list(folder / kFileList));
    } else if (std::filesystem::is_regular_file(folder / "nebula", failure) && std::filesystem::is_regular_file(folder / "nebula-import", failure)) {
        remove_listed(folder, other);
    }
}

}  // namespace

bool install_versioned(const std::filesystem::path& root, const std::filesystem::path& unpacked, std::string_view running,
                       std::string& error) {
    namespace fs = std::filesystem;
    std::error_code failure;
    std::string version;
    {
        std::ifstream file(unpacked / "support" / "VERSION");
        std::getline(file, version);
    }
    while (!version.empty() && (version.back() == '\r' || version.back() == ' ')) version.pop_back();
    // A version is one folder name: the package's own, never a path out of versions/.
    if (version.empty() || version == "." || version == ".." || version.find_first_of("/\\") != std::string::npos ||
        version == running) {
        error = "the package names no new version";
        return false;
    }
    const fs::path files = unpacked / "files";
    const fs::path launcher = unpacked / "support" / "nebula-launch";
    const fs::path uninstaller = unpacked / "support" / "uninstall.sh";
    if (!fs::is_directory(files, failure) || !fs::is_regular_file(launcher, failure) || !fs::is_regular_file(uninstaller, failure)) {
        error = "the package is not whole";
        return false;
    }
    const fs::path versions = root / "versions";
    const fs::path target = versions / version;
    const fs::path fresh = versions / (version + ".new");
    const fs::path aside = versions / (version + ".old");
    std::vector<std::string> names;
    std::string list;
    for (const fs::directory_entry& entry : fs::recursive_directory_iterator(files, failure)) {
        if (entry.is_directory(failure) && !entry.is_symlink(failure)) continue;
        names.push_back(galaxy::generic_path_text(entry.path().lexically_relative(files)));
    }
    names.push_back(kFileList);
    for (const std::string& name : names) list += name + "\n";
    remove_listed(fresh, names);
    remove_listed(aside, names);
    fs::create_directories(fresh, failure);
    // The list first: what a copy that ends half way leaves is named by it.
    if (!galaxy::io::write_file_atomically(fresh / kFileList, list)) {
        error = "could not copy the new version";
        return false;
    }
    fs::copy(files, fresh, fs::copy_options::recursive | fs::copy_options::copy_symlinks, failure);
    if (failure) {
        remove_listed(fresh, names);
        error = "could not copy the new version";
        return false;
    }
    constexpr fs::perms kRunnable = fs::perms::owner_all | fs::perms::group_read | fs::perms::group_exec |
                                    fs::perms::others_read | fs::perms::others_exec;
    for (const char* program : {"nebula", "nebula-import"}) {
        if (fs::is_regular_file(fresh / program, failure)) fs::permissions(fresh / program, kRunnable, failure);
    }
    // On the disk before current.json names it: a power cut after the switch finds every file whole.
    if (!flush_tree(fresh)) {
        remove_listed(fresh, names);
        error = "could not write the new version to the disk";
        return false;
    }
    // A folder of this version that is there already (gone back from it) is put aside until the new one is current.
    const bool had = fs::exists(target, failure);
    if (had) fs::rename(target, aside, failure);
    if (!had || !failure) fs::rename(fresh, target, failure);
    if (!failure && !flush_path(versions)) failure = std::make_error_code(std::errc::io_error);
    const auto undo = [&] {
        std::error_code ignored;
        remove_listed(target, names);
        if (had) fs::rename(aside, target, ignored);
    };
    if (failure) {
        std::error_code ignored;
        if (!fs::exists(fresh, ignored)) {
            undo();  // the new one is in place and is not on the disk
        } else {
            remove_listed(fresh, names);
            if (had && !fs::exists(target, ignored)) fs::rename(aside, target, ignored);
        }
        error = "could not put the new version in place";
        return false;
    }
    for (const char* script : {"nebula-launch", "uninstall.sh"}) {
        const fs::path next = root / (std::string(script) + ".new");
        fs::copy_file(unpacked / "support" / script, next, fs::copy_options::overwrite_existing, failure);
        if (!failure) fs::permissions(next, kRunnable, failure);
        if (!failure && !flush_path(next)) failure = std::make_error_code(std::errc::io_error);
        if (!failure) fs::rename(next, root / script, failure);
        if (failure) {
            fs::remove(next, failure);
            undo();
            error = std::string("could not replace ") + script;
            return false;
        }
    }
    const std::string current = "{\n  \"version\": \"" + version + "\",\n  \"previous\": \"" + std::string(running) + "\"\n}\n";
    if (!galaxy::io::write_file_atomically(root / "current.json", current)) {
        undo();
        error = "could not write current.json";
        return false;
    }
    // What was put in the folder that stood there goes into the new one.
    if (had) {
        remove_version(aside, names);
        std::vector<fs::path> left;
        for (const fs::directory_entry& entry : fs::recursive_directory_iterator(aside, failure)) {
            if (!entry.is_directory(failure) || entry.is_symlink(failure)) left.push_back(entry.path().lexically_relative(aside));
        }
        for (const fs::path& file : left) {
            fs::create_directories((target / file).parent_path(), failure);
            if (!fs::exists(fs::symlink_status(target / file, failure))) fs::rename(aside / file, target / file, failure);
        }
        std::vector<fs::path> folders;
        for (const fs::directory_entry& entry : fs::recursive_directory_iterator(aside, failure)) {
            if (entry.is_directory(failure) && !entry.is_symlink(failure)) folders.push_back(entry.path());
        }
        std::sort(folders.begin(), folders.end(), std::greater<>());  // a folder's folders before it
        folders.push_back(aside);
        for (const fs::path& folder : folders) fs::remove(folder, failure);  // only when empty
    }
    // install.sh keeps only the new version; the running one stays too, for the game now running and for rollback.
    std::vector<fs::path> others;
    for (const fs::directory_entry& entry : fs::directory_iterator(versions, failure)) {
        const std::string name = galaxy::path_text(entry.path().filename());
        if (name != version && name != running && entry.is_directory(failure)) others.push_back(entry.path());
    }
    for (const fs::path& other : others) remove_version(other, names);
    return true;
}

void set_transport_for_tests(Transport* transport) { service().transport = transport; }
void set_data_directory_for_tests(const std::filesystem::path& directory) { service().data = directory; }

void reset_for_tests() {
    Service& s = service();
    std::thread worker, probe, installer;
    {
        std::lock_guard lock(s.mutex);
        worker = std::move(s.worker);
        probe = std::move(s.probe);
        installer = std::move(s.installer);
    }
    join_quietly(worker);
    join_quietly(probe);
    join_quietly(installer);
    std::lock_guard lock(s.mutex);
    s.check.reset();
    s.kept.reset();
    s.installed.clear();
    s.asset.clear();
    s.progress = {};
    s.installing = false;
}

}  // namespace detail

std::filesystem::path restart_launcher(const std::filesystem::path& program_folder) {
    const std::filesystem::path root = detail::versioned_root(program_folder);
    if (root.empty()) return {};
    std::ifstream file(root / "current.json", std::ios::binary);
    std::stringstream text;
    text << file.rdbuf();
    const std::string json = text.str();
    Json current;
    if (!JsonReader(json).read(current)) return {};
    const std::string version = current.text("version");
    if (version.empty() || version == galaxy::path_text(program_folder.filename())) return {};
    return root / "nebula-launch";
}

}  // namespace galaxy::update
