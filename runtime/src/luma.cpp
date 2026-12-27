// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#include "galaxy/luma.h"

#include "galaxy/dev_session.h"
#include "galaxy/path_text.h"

#include <cstdio>

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <fstream>
#include <iterator>
#include <limits>
#include <memory>
#include <variant>

namespace galaxy::luma {
namespace {

// JSON as RFC 8259 has it; what a person might get wrong gives no value, never a crash. Nesting stops at a depth no manifest
// needs.
struct Value;
using Object = std::vector<std::pair<std::string, Value>>;
using Array = std::vector<Value>;

struct Value {
    std::variant<std::monostate, bool, double, std::string, std::shared_ptr<Array>, std::shared_ptr<Object>> data;

    [[nodiscard]] const std::string* string() const noexcept { return std::get_if<std::string>(&data); }
    [[nodiscard]] const double* number() const noexcept { return std::get_if<double>(&data); }
    [[nodiscard]] const Array* array() const noexcept {
        const auto* held = std::get_if<std::shared_ptr<Array>>(&data);
        return held != nullptr ? held->get() : nullptr;
    }
    [[nodiscard]] const Object* object() const noexcept {
        const auto* held = std::get_if<std::shared_ptr<Object>>(&data);
        return held != nullptr ? held->get() : nullptr;
    }
    [[nodiscard]] const Value* get(std::string_view key) const noexcept {
        const Object* fields = object();
        if (fields == nullptr) return nullptr;
        for (const auto& [name, value] : *fields) {
            if (name == key) return &value;
        }
        return nullptr;
    }
};

class Parser {
public:
    explicit Parser(std::string_view text) : text_(text) {
        if (text_.size() >= 3u && text_.substr(0, 3) == "\xEF\xBB\xBF") text_.remove_prefix(3);
    }

    [[nodiscard]] std::optional<Value> whole() {
        std::optional<Value> value = parse(0);
        space();
        if (!value || at_ != text_.size()) return std::nullopt;
        return value;
    }

private:
    static constexpr int kDeepest = 32;

    void space() noexcept {
        while (at_ < text_.size() && (text_[at_] == ' ' || text_[at_] == '\t' || text_[at_] == '\r' || text_[at_] == '\n')) ++at_;
    }

    bool word(std::string_view expected) noexcept {
        if (text_.substr(at_, expected.size()) != expected) return false;
        at_ += expected.size();
        return true;
    }

    std::optional<std::uint32_t> hex4() noexcept {
        if (at_ + 4u > text_.size()) return std::nullopt;
        std::uint32_t value = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = text_[at_++];
            value <<= 4u;
            if (c >= '0' && c <= '9') value |= static_cast<std::uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f') value |= static_cast<std::uint32_t>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') value |= static_cast<std::uint32_t>(c - 'A' + 10);
            else return std::nullopt;
        }
        return value;
    }

    static void put_utf8(std::string& out, std::uint32_t c) {
        if (c < 0x80u) {
            out += static_cast<char>(c);
        } else if (c < 0x800u) {
            out += static_cast<char>(0xC0u | (c >> 6u));
            out += static_cast<char>(0x80u | (c & 0x3Fu));
        } else if (c < 0x10000u) {
            out += static_cast<char>(0xE0u | (c >> 12u));
            out += static_cast<char>(0x80u | ((c >> 6u) & 0x3Fu));
            out += static_cast<char>(0x80u | (c & 0x3Fu));
        } else {
            out += static_cast<char>(0xF0u | (c >> 18u));
            out += static_cast<char>(0x80u | ((c >> 12u) & 0x3Fu));
            out += static_cast<char>(0x80u | ((c >> 6u) & 0x3Fu));
            out += static_cast<char>(0x80u | (c & 0x3Fu));
        }
    }

    std::optional<std::string> string() {
        if (at_ >= text_.size() || text_[at_] != '"') return std::nullopt;
        ++at_;
        std::string out;
        while (at_ < text_.size()) {
            const char c = text_[at_++];
            if (c == '"') return out;
            if (static_cast<unsigned char>(c) < 0x20u) return std::nullopt;
            if (c != '\\') {
                out += c;
                continue;
            }
            if (at_ >= text_.size()) return std::nullopt;
            const char escape = text_[at_++];
            switch (escape) {
            case '"': out += '"'; break;
            case '\\': out += '\\'; break;
            case '/': out += '/'; break;
            case 'b': out += '\b'; break;
            case 'f': out += '\f'; break;
            case 'n': out += '\n'; break;
            case 'r': out += '\r'; break;
            case 't': out += '\t'; break;
            case 'u': {
                std::optional<std::uint32_t> c1 = hex4();
                if (!c1) return std::nullopt;
                std::uint32_t code = *c1;
                if (code >= 0xD800u && code < 0xDC00u) {
                    if (!word("\\u")) return std::nullopt;
                    const std::optional<std::uint32_t> c2 = hex4();
                    if (!c2 || *c2 < 0xDC00u || *c2 >= 0xE000u) return std::nullopt;
                    code = 0x10000u + ((code - 0xD800u) << 10u) + (*c2 - 0xDC00u);
                } else if (code >= 0xDC00u && code < 0xE000u) {
                    return std::nullopt;
                }
                put_utf8(out, code);
                break;
            }
            default: return std::nullopt;
            }
        }
        return std::nullopt;
    }

    std::optional<Value> parse(int depth) {
        if (depth > kDeepest) return std::nullopt;
        space();
        if (at_ >= text_.size()) return std::nullopt;
        const char c = text_[at_];
        Value value;
        if (c == '{') {
            ++at_;
            auto fields = std::make_shared<Object>();
            space();
            if (at_ < text_.size() && text_[at_] == '}') {
                ++at_;
            } else {
                while (true) {
                    space();
                    std::optional<std::string> key = string();
                    if (!key) return std::nullopt;
                    space();
                    if (at_ >= text_.size() || text_[at_++] != ':') return std::nullopt;
                    std::optional<Value> field = parse(depth + 1);
                    if (!field) return std::nullopt;
                    fields->emplace_back(std::move(*key), std::move(*field));
                    space();
                    if (at_ >= text_.size()) return std::nullopt;
                    const char next = text_[at_++];
                    if (next == '}') break;
                    if (next != ',') return std::nullopt;
                }
            }
            value.data = std::move(fields);
            return value;
        }
        if (c == '[') {
            ++at_;
            auto items = std::make_shared<Array>();
            space();
            if (at_ < text_.size() && text_[at_] == ']') {
                ++at_;
            } else {
                while (true) {
                    std::optional<Value> item = parse(depth + 1);
                    if (!item) return std::nullopt;
                    items->push_back(std::move(*item));
                    space();
                    if (at_ >= text_.size()) return std::nullopt;
                    const char next = text_[at_++];
                    if (next == ']') break;
                    if (next != ',') return std::nullopt;
                }
            }
            value.data = std::move(items);
            return value;
        }
        if (c == '"') {
            std::optional<std::string> s = string();
            if (!s) return std::nullopt;
            value.data = std::move(*s);
            return value;
        }
        if (word("true")) {
            value.data = true;
            return value;
        }
        if (word("false")) {
            value.data = false;
            return value;
        }
        if (word("null")) return value;
        const std::size_t start = at_;
        if (at_ < text_.size() && text_[at_] == '-') ++at_;
        const std::size_t digits = at_;
        while (at_ < text_.size() && text_[at_] >= '0' && text_[at_] <= '9') ++at_;
        if (at_ == digits) return std::nullopt;
        if (at_ < text_.size() && text_[at_] == '.') {
            ++at_;
            const std::size_t fraction = at_;
            while (at_ < text_.size() && text_[at_] >= '0' && text_[at_] <= '9') ++at_;
            if (at_ == fraction) return std::nullopt;
        }
        if (at_ < text_.size() && (text_[at_] == 'e' || text_[at_] == 'E')) {
            ++at_;
            if (at_ < text_.size() && (text_[at_] == '+' || text_[at_] == '-')) ++at_;
            const std::size_t power = at_;
            while (at_ < text_.size() && text_[at_] >= '0' && text_[at_] <= '9') ++at_;
            if (at_ == power) return std::nullopt;
        }
        value.data = std::strtod(std::string(text_.substr(start, at_ - start)).c_str(), nullptr);
        return value;
    }

    std::string_view text_;
    std::size_t at_ = 0;
};

std::string text_field(const Value& value, std::string_view key) {
    const Value* field = value.get(key);
    const std::string* text = field != nullptr ? field->string() : nullptr;
    return text != nullptr ? *text : std::string();
}

// pre_standard's ids (an achievement's, a save tag): lower-case letters, digits and dashes, 1 to 64, and none of the
// names Windows keeps for itself, as the previous engine read them.
bool old_id(std::string_view id) {
    if (id.empty() || id.size() > 64u || id.front() == '-' || id.back() == '-') return false;
    for (const char c : id) {
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) return false;
    }
    if (id == "con" || id == "prn" || id == "aux" || id == "nul") return false;
    if (id.size() == 4u && (id.starts_with("com") || id.starts_with("lpt")) && id[3] >= '0' && id[3] <= '9') return false;
    return true;
}

Text read_text(const Value* value) {
    Text out;
    if (value == nullptr) return out;
    if (const std::string* text = value->string()) {
        out.fallback = *text;
        return out;
    }
    if (const Object* fields = value->object()) {
        for (const auto& [language, text] : *fields) {
            if (const std::string* s = text.string()) {
                if (language == "default") out.fallback = *s;
                else out.languages[language] = *s;
            }
        }
    }
    return out;
}

std::vector<std::string> string_list(const Value* value) {
    std::vector<std::string> out;
    const Array* items = value != nullptr ? value->array() : nullptr;
    if (items == nullptr) return out;
    for (const Value& item : *items) {
        if (const std::string* text = item.string()) out.push_back(*text);
    }
    return out;
}

std::vector<Dependency> dependency_list(const Value* value, std::string_view version_key) {
    std::vector<Dependency> out;
    const Array* items = value != nullptr ? value->array() : nullptr;
    if (items == nullptr) return out;
    for (const Value& item : *items) {
        Dependency dependency{text_field(item, "id"), text_field(item, version_key)};
        if (!dependency.id.empty()) out.push_back(std::move(dependency));
    }
    return out;
}

When read_when(const Value* value) {
    When when;
    const Object* fields = value != nullptr ? value->object() : nullptr;
    if (fields == nullptr) return when;
    for (const auto& [key, field] : *fields) {
        if (key == "version") {
            when.versions = string_list(&field);
        } else if (key == "language") {
            when.languages = string_list(&field);
        } else if (key == "platform") {
            when.platforms = string_list(&field);
        } else if (key == "option") {
            if (const Object* options = field.object()) {
                for (const auto& [option, choices] : *options) when.options[option] = string_list(&choices);
            }
        } else if (key == "mods") {
            when.mods = string_list(&field);
        } else if (key == "not" || key == "any") {
            std::vector<When>& list = key == "not" ? when.not_any : when.any_of;
            if (const Array* items = field.array()) {
                for (const Value& item : *items) list.push_back(read_when(&item));
            } else {
                list.push_back(read_when(&field));
            }
            for (const When& one : list) when.unknown = when.unknown || one.unknown;
        } else {
            when.unknown = true;
        }
    }
    return when;
}

// A path that stays in the mod's folder. A control character (a NUL ends the path where the system reads it) or a part
// of dots and spaces past "." (Windows drops a part's last dots and spaces: ".. " is "..") is refused too.
bool path_stays_inside(const std::string& path) {
    if (path.empty() || path[0] == '/' || path[0] == '\\' || path.find(':') != std::string::npos) return false;
    if (std::any_of(path.begin(), path.end(), [](char c) { return static_cast<unsigned char>(c) < 0x20u || c == 0x7F; })) return false;
    std::size_t at = 0;
    while (at <= path.size()) {
        std::size_t end = path.find_first_of("/\\", at);
        if (end == std::string::npos) end = path.size();
        const std::string_view part = std::string_view(path).substr(at, end - at);
        if (!part.empty() && part != "." && part.find_first_not_of(". ") == std::string_view::npos) return false;
        at = end + 1u;
    }
    return true;
}

bool contains(const std::vector<std::string>& list, std::string_view wanted) {
    return std::find(list.begin(), list.end(), wanted) != list.end();
}

// A manifest's number as a whole one: a fraction is cut and a value past the type's range stops at its end (a plain
// cast of such a double is undefined).
int whole_int(double value) {
    if (!(value == value)) return 0;
    if (value >= 2147483647.0) return std::numeric_limits<int>::max();
    if (value <= -2147483648.0) return std::numeric_limits<int>::min();
    return static_cast<int>(value);
}

bool read_rows(const Value& from, Rows& out) {
    if (const Value* story = from.get("story"); story != nullptr && story->object() != nullptr) {
        for (const auto& [key, value] : *story->object()) {
            if (const std::string* words = value.string()) {
                out.story[key] = *words;
            } else if (const double* number = value.number()) {
                out.story[key] = std::to_string(whole_int(*number));
            } else if (const bool* flag = std::get_if<bool>(&value.data)) {
                out.story[key] = *flag ? "on" : "off";
            }
        }
    }
    if (const Value* messages = from.get("text"); messages != nullptr && messages->object() != nullptr) {
        for (const auto& [id, words] : *messages->object()) {
            Text read = read_text(&words);
            // "like" names a game message, not a language.
            if (const auto like = read.languages.find("like"); like != read.languages.end()) {
                out.text_like[id] = like->second;
                read.languages.erase(like);
            }
            out.text[id] = std::move(read);
        }
    }
    if (const Value* galaxies = from.get("galaxies"); galaxies != nullptr && galaxies->array() != nullptr) {
        for (const Value& entry : *galaxies->array()) {
            Galaxy galaxy;
            galaxy.name = text_field(entry, "name");
            galaxy.map_pane = text_field(entry, "map_pane");
            if (galaxy.name.empty()) return false;
            if (const Value* conditions = entry.get("open_conditions"); conditions != nullptr && conditions->array() != nullptr) {
                for (const Value& condition : *conditions->array()) {
                    if (condition.string() != nullptr && galaxy.open_conditions.size() < 3u) galaxy.open_conditions.push_back(*condition.string());
                }
            }
            if (const Value* stars = entry.get("stars_to_open"); stars != nullptr && stars->number() != nullptr) galaxy.stars_to_open = whole_int(*stars->number());
            if (const Value* dome = entry.get("dome"); dome != nullptr && dome->number() != nullptr) galaxy.dome = whole_int(*dome->number());
            if (galaxy.stars_to_open < 0 || galaxy.stars_to_open > 255 || galaxy.dome < 0 || galaxy.dome > 255) return false;
            if (const Value* hungry = entry.get("hungry_luma"); hungry != nullptr && hungry->object() != nullptr) {
                const Value* slot = hungry->get("slot");
                const Value* bits = hungry->get("star_bits");
                if (slot == nullptr || slot->number() == nullptr || bits == nullptr || bits->number() == nullptr) return false;
                galaxy.hungry_slot = whole_int(*slot->number());
                galaxy.hungry_star_bits = whole_int(*bits->number());
            }
            if (const Value* place = entry.get("map_position"); place != nullptr && place->array() != nullptr && place->array()->size() == 2u) {
                const Value& x = (*place->array())[0];
                const Value& y = (*place->array())[1];
                if (x.number() == nullptr || y.number() == nullptr) return false;
                galaxy.has_map_position = true;
                galaxy.map_x = static_cast<float>(*x.number());
                galaxy.map_y = static_cast<float>(*y.number());
            }
            out.galaxies.push_back(std::move(galaxy));
        }
    }
    if (const Value* music = from.get("music"); music != nullptr && music->array() != nullptr) {
        for (const Value& entry : *music->array()) {
            Music track;
            track.name = text_field(entry, "name");
            track.file = text_field(entry, "file");
            if (track.name.empty() || track.file.empty()) return false;
            if (const Value* stages = entry.get("stages"); stages != nullptr && stages->array() != nullptr) {
                for (const Value& row : *stages->array()) {
                    MusicPlace place;
                    place.stage = text_field(row, "stage");
                    if (place.stage.empty()) return false;
                    if (const Value* scenario = row.get("scenario"); scenario != nullptr && scenario->number() != nullptr) place.scenario = whole_int(*scenario->number());
                    if (const Value* area = row.get("change_area"); area != nullptr && area->number() != nullptr) place.change_area = whole_int(*area->number());
                    track.places.push_back(std::move(place));
                }
            }
            out.music.push_back(std::move(track));
        }
    }
    if (const Value* flags = from.get("event_flags"); flags != nullptr && flags->array() != nullptr) {
        for (const Value& entry : *flags->array()) {
            EventFlag flag;
            flag.name = text_field(entry, "name");
            if (flag.name.empty()) return false;
            const auto whole = [&entry](const char* key) {
                const Value* value = entry.get(key);
                return value != nullptr && value->number() != nullptr ? whole_int(*value->number()) : 0;
            };
            flag.kind = whole("kind");
            flag.a = whole("a");
            flag.b = whole("b");
            flag.first = text_field(entry, "first");
            flag.second = text_field(entry, "second");
            out.event_flags.push_back(std::move(flag));
        }
    }
    if (const Value* schedule = from.get("comet_schedule"); schedule != nullptr && schedule->array() != nullptr) {
        for (const Value& entry : *schedule->array()) {
            CometSchedule dome;
            if (const Value* number = entry.get("dome"); number != nullptr && number->number() != nullptr) dome.dome = whole_int(*number->number());
            if (dome.dome < 1) return false;
            if (const Value* comets = entry.get("comets"); comets != nullptr && comets->array() != nullptr) {
                for (const Value& comet : *comets->array()) {
                    std::string galaxy = text_field(comet, "galaxy");
                    if (galaxy.empty()) return false;
                    const Value* coins = comet.get("coins");
                    dome.comets.emplace_back(std::move(galaxy), coins != nullptr && coins->number() != nullptr ? whole_int(*coins->number()) : 0);
                }
            }
            if (dome.comets.empty()) return false;
            out.comet_schedule.push_back(std::move(dome));
        }
    }
    return true;
}

// ---- pre_standard: the previous engine's rows ----
// Each key here is read as before until its general replacement is proven; then it leaves this reader, and at the v1
// gate the reader is gone. Not part of luma.md: the validator only notes each key a mod still uses.

// A layer's old keys: pre_standard.layers.<name>.
bool read_old_layer(const Value& entry, Layer& layer) {
    if (const Value* changes = entry.get("object_changes"); changes != nullptr && changes->array() != nullptr) {
        for (const Value& row : *changes->array()) {
            ObjectChange change;
            change.object = text_field(row, "object");
            if (change.object.empty()) return false;
            change.becomes = text_field(row, "becomes");
            const std::string where = text_field(row, "in");
            if (where == "display_models") change.where = 1;
            else if (where == "treasure_boxes") change.where = 2;
            else if (!where.empty() && where != "placed") return false;
            layer.object_changes.push_back(std::move(change));
        }
    }
    if (const Value* limits = entry.get("comet_time_limits"); limits != nullptr && limits->array() != nullptr) {
        for (const Value& row : *limits->array()) {
            CometLimit limit;
            limit.galaxy = text_field(row, "galaxy");
            if (limit.galaxy.empty()) return false;
            const Value* mission = row.get("mission");
            const Value* seconds = row.get("seconds");
            if (mission == nullptr || mission->number() == nullptr || seconds == nullptr || seconds->number() == nullptr) return false;
            limit.mission = whole_int(*mission->number());
            limit.seconds = whole_int(*seconds->number());
            layer.comet_time_limits.push_back(std::move(limit));
        }
    }
    if (const Value* stages = entry.get("stages"); stages != nullptr && stages->array() != nullptr) {
        for (const Value& row : *stages->array()) {
            StageRule rule;
            rule.stage = text_field(row, "stage");
            if (rule.stage.empty()) return false;
            if (const Value* scenario = row.get("scenario"); scenario != nullptr && scenario->number() != nullptr) rule.scenario = whole_int(*scenario->number());
            rule.acts_as = string_list(row.get("acts_as"));
            if (const Value* own = row.get("own_rules"); own != nullptr) {
                if (const bool* flag = std::get_if<bool>(&own->data)) rule.own_rules = *flag;
            }
            layer.stages.push_back(std::move(rule));
        }
    }
    if (const Value* constants = entry.get("player_constants"); constants != nullptr && constants->object() != nullptr) {
        // { "mario": {...}, "luigi": {...}, "both": {...} }, each a name with a number or a list of numbers.
        for (const auto& [who, fields] : *constants->object()) {
            if (fields.object() == nullptr || (who != "mario" && who != "luigi" && who != "both")) return false;
            for (const auto& [name, value] : *fields.object()) {
                const auto add = [&, name = name](int index, double number) {
                    // Past a float's range is infinite (a cast would be undefined): the start names it and sets nothing.
                    const float held = std::fabs(number) <= static_cast<double>(std::numeric_limits<float>::max())
                                           ? static_cast<float>(number)
                                           : (number > 0.0 ? 1.0f : -1.0f) * std::numeric_limits<float>::infinity();
                    if (who != "luigi") layer.player_constants.push_back({0, name, index, held, {}});
                    if (who != "mario") layer.player_constants.push_back({1, name, index, held, {}});
                };
                if (const double* number = value.number()) {
                    add(0, *number);
                } else if (const Value* option = value.get("option"); option != nullptr && option->string() != nullptr) {
                    if (who != "luigi") layer.player_constants.push_back({0, name, 0, 0.0f, *option->string()});
                    if (who != "mario") layer.player_constants.push_back({1, name, 0, 0.0f, *option->string()});
                } else if (const Array* list = value.array()) {
                    for (std::size_t i = 0; i < list->size(); ++i) {
                        // A null keeps the game's number at that place.
                        if (const double* item = (*list)[i].number()) add(static_cast<int>(i), *item);
                    }
                }
            }
        }
    }
    if (const Value* tunables = entry.get("tunables"); tunables != nullptr) {
        // { "GameRules.cPlayerHealth": 6, "GameRules.cDodoryuShellOnly": true, "GameRules.cMaxCoins": {"option": "coins"}, "JetTurtle.sGravityLevel": [0.02, null, 0.01] }
        if (tunables->object() == nullptr) return false;
        for (const auto& [key, value] : *tunables->object()) {
            if (key.find('.') == std::string::npos) return false;
            if (const double* number = value.number()) {
                layer.tunables.push_back({key, *number, {}});
            } else if (const bool* flag = std::get_if<bool>(&value.data)) {
                layer.tunables.push_back({key, *flag ? 1.0 : 0.0, {}});
            } else if (const Value* option = value.get("option"); option != nullptr && option->string() != nullptr) {
                layer.tunables.push_back({key, 0.0, *option->string()});
            } else if (const Array* list = value.array()) {
                // A list's places; a null keeps the game's number there.
                for (std::size_t i = 0; i < list->size(); ++i) {
                    if (const double* item = (*list)[i].number()) {
                        layer.tunables.push_back({key + "[" + std::to_string(i) + "]", *item, {}});
                    } else if (const bool* item_flag = std::get_if<bool>(&(*list)[i].data)) {
                        layer.tunables.push_back({key + "[" + std::to_string(i) + "]", *item_flag ? 1.0 : 0.0, {}});
                    } else if (!std::holds_alternative<std::monostate>((*list)[i].data)) {
                        return false;
                    }
                }
            } else {
                return false;
            }
        }
    }
    if (const Value* sounds = entry.get("sound_effects"); sounds != nullptr && sounds->array() != nullptr) {
        for (const Value& row : *sounds->array()) {
            SoundEffect sound{text_field(row, "name"), text_field(row, "file")};
            if (sound.name.empty() || sound.file.empty()) return false;
            layer.sound_effects.push_back(std::move(sound));
        }
    }
    if (const Value* animations = entry.get("player_animations"); animations != nullptr) {
        if (animations->array() == nullptr) return false;
        for (const Value& row : *animations->array()) {
            PlayerAnimation animation{text_field(row, "name"), text_field(row, "file")};
            if (animation.name.empty() || animation.file.empty()) return false;
            if (const Value* rate = row.get("rate"); rate != nullptr) {
                const double* number = rate->number();
                if (number == nullptr || !(*number > 0.0 && *number <= 100.0)) return false;
                animation.rate = *number;
            }
            if (const Value* blend = row.get("blend_frames"); blend != nullptr) {
                const double* number = blend->number();
                if (number == nullptr || !(*number >= 0.0 && *number <= 600.0) || *number != static_cast<double>(static_cast<int>(*number))) {
                    return false;
                }
                animation.blend_frames = static_cast<int>(*number);
            }
            layer.player_animations.push_back(std::move(animation));
        }
    }
    if (const Value* classes = entry.get("object_classes"); classes != nullptr && classes->array() != nullptr) {
        for (const Value& row : *classes->array()) {
            if (row.get("script") != nullptr) {
                layer.old_scripts = true;
                continue;
            }
            // A new name made like a game class.
            ObjectClass object{text_field(row, "name"), text_field(row, "like")};
            if (object.name.empty() || object.like.empty()) return false;
            layer.object_classes.push_back(std::move(object));
        }
    }
    if (const Value* forms = entry.get("forms"); forms != nullptr) {
        if (forms->array() == nullptr) return false;
        for (const Value& row : *forms->array()) {
            Form form;
            form.name = text_field(row, "name");
            form.model = text_field(row, "model");
            form.music = text_field(row, "music");
            if (row.get("script") != nullptr) layer.old_scripts = true;
            if (form.name.empty()) return false;
            // The game's forms by name (NEBULA_POWER_UP_*).
            const auto game_form = [&row](std::string_view key, int& out) {
                const std::string name = text_field(row, key);
                if (name.empty()) return true;
                static constexpr std::pair<std::string_view, int> names[] = {
                    {"normal", 0}, {"invincible", 1}, {"fire", 2}, {"ice", 3}, {"bee", 4},
                    {"spring", 5}, {"boo", 6},        {"flying", 7}, {"tornado", 9}};
                for (const auto& [known, number] : names) {
                    if (name == known) {
                        out = number;
                        return true;
                    }
                }
                return false;
            };
            const auto whole = [&row](std::string_view key, int& out, int most) {
                const Value* value = row.get(key);
                if (value == nullptr) return true;
                const double* number = value->number();
                if (number == nullptr || !(*number >= 0.0 && *number <= most) || *number != static_cast<double>(static_cast<int>(*number))) return false;
                out = static_cast<int>(*number);
                return true;
            };
            if (!game_form("acts_like", form.acts_like) || !game_form("looks_like", form.looks_like) ||
                !whole("color_frame", form.color_frame, 255) || !whole("frames", form.frames, 65535)) {
                return false;
            }
            layer.forms.push_back(std::move(form));
        }
    }
    if (entry.get("objects") != nullptr || entry.get("scripts") != nullptr) layer.old_scripts = true;
    if (const Value* materials = entry.get("materials"); materials != nullptr && materials->object() != nullptr) {
        for (const auto& [name, file] : *materials->object()) {
            if (file.string() == nullptr || !path_stays_inside(*file.string())) return false;
            layer.materials[name] = *file.string();
        }
    }
    if (!read_rows(entry, layer.rows)) return false;
    return true;
}

// The old keys of the whole mod: pre_standard's top (achievements, save, rows).
bool read_old_top(const Value& pre, Manifest& out) {
    if (const Value* list = pre.get("achievements"); list != nullptr && list->array() != nullptr) {
        for (const Value& entry : *list->array()) {
            Achievement achievement;
            achievement.id = text_field(entry, "id");
            achievement.name = read_text(entry.get("name"));
            achievement.description = read_text(entry.get("description"));
            if (const Value* hidden = entry.get("hidden"); hidden != nullptr) {
                if (const bool* flag = std::get_if<bool>(&hidden->data)) achievement.hidden = *flag;
            }
            if (const Value* when = entry.get("when"); when != nullptr && when->object() != nullptr) {
                achievement.event = text_field(*when, "event");
                achievement.event_name = text_field(*when, "name");
                if (const Value* value = when->get("value"); value != nullptr && value->number() != nullptr) {
                    achievement.has_value = true;
                    achievement.event_value = whole_int(*value->number());
                }
            }
            const bool taken = std::any_of(out.achievements.begin(), out.achievements.end(),
                                           [&](const Achievement& other) { return other.id == achievement.id; });
            if (old_id(achievement.id) && !achievement.name.fallback.empty() && !taken && out.achievements.size() < kMaxAchievements) {
                out.achievements.push_back(std::move(achievement));
            }
        }
    }
    if (const Value* save = pre.get("save"); save != nullptr && save->object() != nullptr) {
        out.save_path = text_field(*save, "path");
        if (!path_stays_inside(out.save_path)) out.save_path.clear();
        const std::string mode = text_field(*save, "mode");
        out.save_mode = mode == "own" ? SaveMode::Own : mode == "copy" ? SaveMode::Copy : SaveMode::Shared;
        out.save_tag = text_field(*save, "tag");
        const Value* change = save->get("player_can_change");
        const bool* can = change != nullptr ? std::get_if<bool>(&change->data) : nullptr;
        out.save_player_can_change = can != nullptr && *can;
    }
    if (out.save_tag.empty()) out.save_tag = out.id;
    // The tag names a folder of saves: an id's letters keep it in mods/.saves.
    if (!old_id(out.save_tag) && out.save_tag != out.id) return false;
    if (!read_rows(pre, out)) return false;
    return true;
}

// The form's "format": "<major>.<minor>", each a number without leading zeros.
bool read_format(const Value* value, std::uint32_t& major, std::uint32_t& minor) {
    const std::string* text = value != nullptr ? value->string() : nullptr;
    if (text == nullptr) return false;
    const std::size_t dot = text->find('.');
    if (dot == std::string::npos) return false;
    const auto number = [](std::string_view part, std::uint32_t& out) {
        if (part.empty() || part.size() > 9u || (part.size() > 1u && part.front() == '0')) return false;
        out = 0;
        for (const char c : part) {
            if (c < '0' || c > '9') return false;
            out = out * 10u + static_cast<std::uint32_t>(c - '0');
        }
        return true;
    };
    return number(std::string_view(*text).substr(0, dot), major) && number(std::string_view(*text).substr(dot + 1u), minor);
}

// The language code Text keys a game language folder by; a folder of an installed language mod is its own key.
std::string text_language(std::string_view folder) {
    static constexpr std::string_view kKnown[] = {"UsEnglish", "EuEnglish", "UsFrench", "EuFrench", "UsSpanish",
                                                  "EuSpanish", "EuGerman", "EuItalian", "EuDutch", "UsPortuguese",
                                                  "JpJapanese", "KrKorean", "CnSimpChinese", "TwTradChinese"};
    for (const std::string_view known : kKnown) {
        if (known == folder) return language_code(folder);
    }
    return std::string(folder);
}

// A text the form gives once at its place and per language under "text" (text.<folder>.<path...>).
Text form_text(const Value* fallback, const Value* text, std::initializer_list<std::string_view> path) {
    Text out;
    if (const std::string* plain = fallback != nullptr ? fallback->string() : nullptr) out.fallback = *plain;
    const Object* languages = text != nullptr ? text->object() : nullptr;
    if (languages == nullptr) return out;
    for (const auto& [folder, entry] : *languages) {
        const Value* at = &entry;
        for (const std::string_view key : path) {
            at = at != nullptr ? at->get(key) : nullptr;
        }
        if (const std::string* words = at != nullptr ? at->string() : nullptr) out.languages[text_language(folder)] = *words;
    }
    return out;
}

// A `when` value as the situation names it: a toggle's true and false are "on" and "off", a number as %g.
std::string when_value(const Value& value) {
    if (const std::string* text = value.string()) return *text;
    if (const bool* flag = std::get_if<bool>(&value.data)) return *flag ? "on" : "off";
    if (const double* number = value.number()) return number_text(*number);
    return {};
}

// The form's layer `when`: option, region, language, platform, code.
When read_form_when(const Value* value) {
    When when;
    const Object* fields = value != nullptr ? value->object() : nullptr;
    if (fields == nullptr) return when;
    for (const auto& [key, field] : *fields) {
        if (key == "region") {
            when.regions = string_list(&field);
        } else if (key == "language") {
            when.languages = string_list(&field);
        } else if (key == "platform") {
            when.platforms = string_list(&field);
        } else if (key == "code") {
            const bool* flag = std::get_if<bool>(&field.data);
            when.code = flag != nullptr && *flag;
            when.unknown = when.unknown || flag == nullptr || !*flag;
        } else if (key == "option") {
            if (const Object* options = field.object()) {
                for (const auto& [option, wanted] : *options) {
                    std::vector<std::string>& values = when.options[option];
                    if (const Array* list = wanted.array()) {
                        for (const Value& one : *list) values.push_back(when_value(one));
                    } else {
                        values.push_back(when_value(wanted));
                    }
                }
            }
        } else {
            when.unknown = true;
        }
    }
    return when;
}

// A rule of `enabled_when` or `visible_when` as written; a comparison's value in the form mods.option reads it (a
// toggle's "1" or "0", a colour in capitals). The validator checked its shape (L210); what does not read is left out.
OptionRule read_rule(const Value& value, const Value& options, int depth) {
    OptionRule rule;
    if (value.object() == nullptr || depth > 4) return rule;
    for (const auto& [group, op] : {std::pair{"all", OptionRule::Op::All}, std::pair{"any", OptionRule::Op::Any}}) {
        const Value* list = value.get(group);
        if (list == nullptr || list->array() == nullptr) continue;
        rule.op = op;
        for (const Value& one : *list->array()) rule.rules.push_back(read_rule(one, options, depth + 1));
        return rule;
    }
    rule.option = text_field(value, "option");
    bool toggle = false, color = false;
    for (const Value& entry : *options.array()) {
        if (text_field(entry, "key") != rule.option) continue;
        toggle = text_field(entry, "kind") == "toggle";
        color = text_field(entry, "kind") == "color";
    }
    const auto canonical = [toggle, color](const Value& one) {
        if (const bool* flag = std::get_if<bool>(&one.data); flag != nullptr && toggle) return std::string(*flag ? "1" : "0");
        std::string text = when_value(one);
        if (color) {
            for (char& c : text) c = c >= 'a' && c <= 'f' ? static_cast<char>(c - 'a' + 'A') : c;
        }
        return text;
    };
    if (const Value* one = value.get("equals")) {
        rule.op = OptionRule::Op::Equals;
        rule.values.push_back(canonical(*one));
    } else if (const Value* other = value.get("not_equals")) {
        rule.op = OptionRule::Op::NotEquals;
        rule.values.push_back(canonical(*other));
    } else if (value.get("not_empty") != nullptr) {
        rule.op = OptionRule::Op::NotEmpty;
    } else if (const Value* list = value.get("in"); list != nullptr && list->array() != nullptr) {
        rule.op = OptionRule::Op::In;
        for (const Value& item : *list->array()) rule.values.push_back(canonical(item));
    }
    return rule;
}

// What format 1.2 adds to any option: its section, help, rules and the reason it is disabled.
void read_option_extras(const Value& entry, const Value* text, const Value& options, Option& option) {
    if (const Value* section = entry.get("section"); section != nullptr && section->string() != nullptr) {
        option.section = form_text(section, text, {"sections", *section->string()});
    }
    option.help = form_text(entry.get("help"), text, {"options", option.id, "help"});
    option.disabled_reason = form_text(entry.get("disabled_reason"), text, {"options", option.id, "disabled_reason"});
    if (const Value* rule = entry.get("enabled_when")) option.enabled_when = read_rule(*rule, options, 1);
    if (const Value* rule = entry.get("visible_when")) option.visible_when = read_rule(*rule, options, 1);
}

// The form's options: choice (values, value_names) and toggle (on, off) have choices; number is a range (min, max,
// step), however many values it holds, and nothing lists them; text (max_length, its default text) has no choices: the
// player types it on the Mods page and a mod reads it as text. Key options are the mod's input actions
// (Manifest.keys), bound in Controls, not on the Mods page; they are options too, which a mod reads as its default
// control's name.
void read_options(const Value& root, Manifest& out) {
    const Value* options = root.get("options");
    const Value* text = root.get("text");
    if (options == nullptr || options->array() == nullptr) return;
    for (const Value& entry : *options->array()) {
        Option option;
        option.id = text_field(entry, "key");
        const std::string kind = text_field(entry, "kind");
        option.kind = kind;
        option.name = form_text(entry.get("name"), text, {"options", option.id, "name"});
        read_option_extras(entry, text, *options, option);
        const Value* start = entry.get("default");
        if (kind == "choice") {
            const Value* names = entry.get("value_names");
            for (const std::string& value : string_list(entry.get("values"))) {
                Choice choice{value, form_text(names != nullptr ? names->get(value) : nullptr, text, {"options", option.id, "value_names", value})};
                option.choices.push_back(std::move(choice));
            }
            option.fallback = start != nullptr ? when_value(*start) : std::string();
            if (const Value* images = entry.get("value_images"); images != nullptr && images->object() != nullptr) {
                for (const auto& [value, file] : *images->object()) {
                    if (file.string() != nullptr) option.value_images.emplace_back(value, *file.string());
                }
            }
            if (const Value* preview = entry.get("preview")) option.preview_mii = text_field(*preview, "mii_option");
        } else if (kind == "number") {
            const auto number = [&entry](const char* key, double missing) {
                const Value* value = entry.get(key);
                return value != nullptr && value->number() != nullptr ? *value->number() : missing;
            };
            option.min = number("min", 0.0);
            option.max = number("max", option.min);
            option.step = number("step", 1.0);
            option.slider = text_field(entry, "display") == "slider";
            option.unit = text_field(entry, "unit");
            // A range with no values (a step not above 0, max below min) is the validator's error: no option.
            if (option.id.empty() || !(option.step > 0.0) || !(option.max >= option.min) || !std::isfinite(option.max - option.min)) {
                continue;
            }
            // A default that is not one of its values (the validator's error too) starts on min.
            const std::optional<std::string> fallback =
                start != nullptr && start->number() != nullptr ? number_value(option, number_text(*start->number())) : std::nullopt;
            option.fallback = fallback ? *fallback : number_text(option.min);
            out.options.push_back(std::move(option));
            continue;
        } else if (kind == "key") {
            // An input action (services/input.md 2): in keys for Controls and the input service, and an option too, so
            // that mods.option reads its default as text (services/mods.md 8). The default is a game control, a chord
            // of them ("minus+plus"), "key:<key>" or "mouse:<button>", or (format 1.1) {"keyboard": ..., "pad": ...}
            // with either or both. The validator keeps each to its device's names (L210); the input service checks
            // them again.
            KeyOption key{option.id, option.name, {}, {}, {}};
            if (start != nullptr && start->object() != nullptr) {
                key.keyboard = text_field(*start, "keyboard");
                key.pad = text_field(*start, "pad");
            } else if (start != nullptr) {
                const std::string given = when_value(*start);
                (given.starts_with("key:") || given.starts_with("mouse:") ? key.keyboard : key.pad) = given;
            }
            key.fallback = !key.keyboard.empty() ? key.keyboard : key.pad;
            option.fallback = key.fallback;
            if (!option.id.empty()) {
                out.keys.push_back(std::move(key));
                out.options.push_back(std::move(option));
            }
            continue;
        } else if (kind == "toggle") {
            // The Mods page's "off" is the toggle's false; its one choice is "on".
            option.choices.push_back({"off", {}});
            option.choices.push_back({"on", {}});
            option.fallback = start != nullptr ? when_value(*start) : std::string("off");
        } else if (kind == "text") {
            // The validator refuses a text default over max_length (L210).
            option.fallback = text_field(entry, "default");
            const Value* most = entry.get("max_length");
            const double length = most != nullptr && most->number() != nullptr ? *most->number() : 256.0;
            option.max_length = length >= 1.0 && length <= 256.0 ? static_cast<std::uint32_t>(length) : 256u;
            if (!option.id.empty()) out.options.push_back(std::move(option));
            continue;
        } else if (kind == "color") {
            const Value* alpha = entry.get("alpha");
            option.alpha = alpha != nullptr && std::get_if<bool>(&alpha->data) != nullptr && std::get<bool>(alpha->data);
            // A default that is no colour (the validator's error) starts on black.
            const std::optional<std::string> written = option_value(option, text_field(entry, "default"));
            option.fallback = written ? *written : *option_value(option, option.alpha ? "#000000ff" : "#000000");
            if (!option.id.empty()) out.options.push_back(std::move(option));
            continue;
        } else if (kind == "mii" || kind == "button") {
            if (!option.id.empty()) out.options.push_back(std::move(option));
            continue;
        } else {
            continue;
        }
        if (option.id.empty() || option.choices.empty()) continue;
        const bool known = std::any_of(option.choices.begin(), option.choices.end(), [&](const Choice& c) { return c.id == option.fallback; });
        if (!known) option.fallback = option.choices.front().id;
        out.options.push_back(std::move(option));
    }
}

}  // namespace

// luma.h. Windows' own names are a gap the validator does not check yet (named to G).
bool valid_session_mod_id(std::string_view id) noexcept {
    const std::size_t plus = id.find('+');
    return plus == std::string_view::npos ? valid_mod_id(id) : valid_mod_id(id.substr(0, plus)) && valid_mod_id(id.substr(plus + 1u));
}

bool valid_mod_id(std::string_view id) noexcept {
    if (id.size() < 3u || id.size() > 64u || !(id.front() >= 'a' && id.front() <= 'z') || id.back() == '.') return false;
    for (const char c : id) {
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.')) return false;
    }
    if (id.find("..") != std::string_view::npos) return false;
    const std::string_view first = id.substr(0, id.find('.'));
    if (first == "con" || first == "prn" || first == "aux" || first == "nul") return false;
    if (first.size() == 4u && (first.starts_with("com") || first.starts_with("lpt")) && first[3] >= '0' && first[3] <= '9') return false;
    return true;
}

const std::string& Text::in(std::string_view language) const {
    if (const auto it = languages.find(std::string(language)); it != languages.end()) return it->second;
    const std::size_t dash = language.find('-');
    const std::string_view base = language.substr(0, dash);
    if (dash != std::string_view::npos) {
        if (const auto it = languages.find(std::string(base)); it != languages.end()) return it->second;
    }
    // Then the same language of another region (fr-CA for fr, es for es-MX), as the game's own text falls back.
    for (const auto& [key, text] : languages) {
        if (std::string_view(key).substr(0, key.find('-')) == base) return text;
    }
    return fallback;
}

std::string number_text(double value) {
    if (!std::isfinite(value)) return "0";
    if (value == 0.0) return "0";  // never "-0"
    char text[48];
    for (int digits = 1; digits <= 17; ++digits) {
        std::snprintf(text, sizeof(text), "%.*g", digits, value);
        if (std::strtod(text, nullptr) == value) break;
    }
    // Plain digits where a person writes them (20000, not 2e+04): the fewest decimals that read back.
    if (std::strchr(text, 'e') != nullptr && std::fabs(value) >= 1e-4 && std::fabs(value) < 1e15) {
        for (int decimals = 0; decimals <= 17; ++decimals) {
            std::snprintf(text, sizeof(text), "%.*f", decimals, value);
            if (std::strtod(text, nullptr) == value) break;
        }
    }
    return text;
}

namespace {

// The whole steps from min to max (k from 0 to this one are the option's values).
double last_step(const Option& option) {
    return std::floor((option.max - option.min) / option.step + 1e-9);
}

// Step k as number_text writes the shortest decimal that is nearest to step k of all the option's values: 0.1 + 2 * 0.1
// is written 0.3, not 0.30000000000000004.
std::string step_text(const Option& option, double k) {
    const double exact = option.min + k * option.step;
    char text[32];
    for (int digits = 1; digits <= 17; ++digits) {
        std::snprintf(text, sizeof(text), "%.*g", digits, exact);
        const double back = std::strtod(text, nullptr);
        if (std::fabs((back - option.min) / option.step - k) < 1e-6) return number_text(back);
    }
    return number_text(exact);
}

// The step a value is on, or nothing: within the range, at most a millionth of a step off a whole one (decimals are
// not exact in binary).
std::optional<double> step_of(const Option& option, double value) {
    if (!std::isfinite(value)) return std::nullopt;
    const double k = (value - option.min) / option.step;
    const double whole = std::round(k);
    if (std::fabs(k - whole) > 1e-6 || whole < 0.0 || whole > last_step(option)) return std::nullopt;
    return whole;
}

}  // namespace

std::optional<std::string> option_value(const Option& option, std::string_view text) {
    if (option.kind == "toggle") {
        return text == "0" || text == "1" ? std::optional<std::string>(text) : std::nullopt;
    }
    if (option.kind == "choice") {
        const bool known = std::any_of(option.choices.begin(), option.choices.end(), [text](const Choice& c) { return c.id == text; });
        return known ? std::optional<std::string>(text) : std::nullopt;
    }
    if (option.kind == "number") return number_value(option, text);
    if (option.kind == "text") {
        // Code points, as max_length counts them; no control character, as the validator's L909.
        std::uint32_t points = 0;
        for (const char c : text) {
            const auto byte = static_cast<unsigned char>(c);
            if (byte < 0x20u || byte == 0x7Fu) return std::nullopt;
            if ((byte & 0xC0u) != 0x80u) ++points;
        }
        return points <= option.max_length ? std::optional<std::string>(text) : std::nullopt;
    }
    if (option.kind == "color") {
        if (text.size() != (option.alpha ? 9u : 7u) || text.front() != '#') return std::nullopt;
        std::string out(text);
        for (std::size_t i = 1; i < out.size(); ++i) {
            char& c = out[i];
            if (c >= 'a' && c <= 'f') c = static_cast<char>(c - 'a' + 'A');
            if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'F'))) return std::nullopt;
        }
        return out;
    }
    if (option.kind == "mii") {
        const bool id = text.size() == 16u && std::all_of(text.begin(), text.end(), [](char c) {
            return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
        });
        return text.empty() || id ? std::optional<std::string>(text) : std::nullopt;
    }
    return std::nullopt;
}

bool rule_holds(const OptionRule& rule, const std::function<std::optional<std::string>(std::string_view key)>& value) {
    if (rule.op == OptionRule::Op::All) {
        return std::all_of(rule.rules.begin(), rule.rules.end(), [&value](const OptionRule& r) { return rule_holds(r, value); });
    }
    if (rule.op == OptionRule::Op::Any) {
        return std::any_of(rule.rules.begin(), rule.rules.end(), [&value](const OptionRule& r) { return rule_holds(r, value); });
    }
    const std::optional<std::string> now = value(rule.option);
    if (!now) return false;
    if (rule.op == OptionRule::Op::NotEmpty) return !now->empty();
    const bool among = std::find(rule.values.begin(), rule.values.end(), *now) != rule.values.end();
    return rule.op == OptionRule::Op::NotEquals ? !among : among;
}

std::optional<std::string> number_value(const Option& option, std::string_view text) {
    // A decimal number as a person writes it: an optional minus, digits with at most one point, an optional exponent.
    // No spaces, no plus, no hexadecimal, infinity or not-a-number, which strtod alone would take.
    if (text.empty() || text.size() > 64u) return std::nullopt;
    std::size_t at = text[0] == '-' ? 1u : 0u;
    std::size_t digits = 0u;
    bool point = false;
    for (; at < text.size(); ++at) {
        const char c = text[at];
        if (c >= '0' && c <= '9') {
            ++digits;
        } else if (c == '.' && !point) {
            point = true;
        } else {
            break;
        }
    }
    if (digits == 0u) return std::nullopt;
    if (at < text.size() && (text[at] == 'e' || text[at] == 'E')) {
        ++at;
        if (at < text.size() && (text[at] == '+' || text[at] == '-')) ++at;
        const std::size_t power = at;
        while (at < text.size() && text[at] >= '0' && text[at] <= '9') ++at;
        if (at == power) return std::nullopt;
    }
    if (at != text.size()) return std::nullopt;
    const std::string copy(text);
    const double value = std::strtod(copy.c_str(), nullptr);
    if (!step_of(option, value)) return std::nullopt;
    return number_text(value);
}

std::string number_stepped(const Option& option, std::string_view text, double steps) {
    std::optional<double> k;
    if (const std::optional<std::string> now = number_value(option, text)) k = step_of(option, std::strtod(now->c_str(), nullptr));
    if (!k) k = step_of(option, std::strtod(option.fallback.c_str(), nullptr));
    const double next = std::clamp(std::round(k.value_or(0.0) + steps), 0.0, last_step(option));
    return step_text(option, next);
}

bool is_about_file(std::string_view text) {
    return text.starts_with("media/") && text.ends_with(".md") && text.find_first_of("\r\n") == std::string_view::npos &&
           path_stays_inside(std::string(text));
}

std::optional<Manifest> parse_manifest(std::string_view text) {
    const std::optional<Value> root = Parser(text).whole();
    if (!root || root->object() == nullptr) return std::nullopt;
    Manifest out;
    if (!read_format(root->get("format"), out.format, out.format_minor)) return std::nullopt;
    out.id = text_field(*root, "id");
    if (!valid_mod_id(out.id)) return std::nullopt;
    // A newer format's other fields may mean anything: its format and id are all a reader can say of it (L205).
    if (out.format > kFormat || (out.format == kFormat && out.format_minor > kFormatMinor)) return out;
    const Value* words = root->get("text");
    out.name = form_text(root->get("name"), words, {"name"});
    out.description = form_text(root->get("summary"), words, {"summary"});
    out.version = text_field(*root, "version");
    if (const Value* game = root->get("game"); game != nullptr) {
        out.game = text_field(*game, "id");
        out.regions = string_list(game->get("regions"));
    }
    out.authors = string_list(root->get("authors"));
    out.license = text_field(*root, "license");
    if (const Value* links = root->get("links"); links != nullptr) {
        out.homepage = text_field(*links, "home");
        out.source = text_field(*links, "source");
        out.issues = text_field(*links, "issues");
    }
    out.nebula = text_field(*root, "nebula");
    out.icon = text_field(*root, "icon");
    if (!out.icon.empty() && !path_stays_inside(out.icon)) out.icon.clear();
    // A picture is its path, or (1.1) {"path", "caption"}.
    if (const Value* pictures = root->get("pictures"); pictures != nullptr && pictures->array() != nullptr) {
        for (const Value& entry : *pictures->array()) {
            const bool shaped = entry.object() != nullptr;
            std::string picture = shaped ? text_field(entry, "path") : entry.string() != nullptr ? *entry.string() : std::string();
            if (out.pictures.size() >= kMaxPictures || picture.empty() || !path_stays_inside(picture)) continue;
            out.pictures.push_back(std::move(picture));
            out.captions.push_back(shaped ? text_field(entry, "caption") : std::string());
        }
    }
    if (out.format_minor >= 1u) {
        out.banner = text_field(*root, "banner");
        if (!out.banner.empty() && !path_stays_inside(out.banner)) out.banner.clear();
        // Each language's description may be a file or text in its own right (text.<language>.description): `about`
        // keeps them as given, and a reader takes a value that is a media/*.md path as that file.
        out.about = form_text(root->get("description"), words, {"description"});
        if (is_about_file(out.about.fallback)) out.about_file = out.about.fallback;
        if (const Value* credits = root->get("credits"); credits != nullptr && credits->array() != nullptr) {
            for (const Value& entry : *credits->array()) {
                if (out.credits.size() >= kMaxCredits || entry.object() == nullptr) continue;
                Manifest::Credit credit{text_field(entry, "name"), text_field(entry, "role")};
                if (!credit.name.empty()) out.credits.push_back(std::move(credit));
            }
        }
        out.categories = string_list(root->get("categories"));
        if (out.categories.size() > kMaxCategories) out.categories.resize(kMaxCategories);
        out.tags = string_list(root->get("tags"));
        if (out.tags.size() > kMaxTags) out.tags.resize(kMaxTags);
    }
    out.needs = dependency_list(root->get("needs"), "version");
    out.conflicts = dependency_list(root->get("conflicts"), "");
    if (const Value* library = root->get("library"); library != nullptr) {
        const bool* is = std::get_if<bool>(&library->data);
        out.library = is != nullptr && *is;
    }
    if (const Value* load = root->get("load"); load != nullptr) {
        out.load_after = string_list(load->get("after"));
        out.load_before = string_list(load->get("before"));
    }
    out.takes_over = string_list(root->get("takes_over"));
    read_options(*root, out);

    // pre_standard: the previous engine's rows, read as before from this one key (OLD-ROWS.md).
    const Value* pre = root->get("pre_standard");
    const Value* pre_layers = pre != nullptr ? pre->get("layers") : nullptr;
    if (pre != nullptr && !read_old_top(*pre, out)) return std::nullopt;
    // Format 1.1's save_mode: the mod's own saves ("own"), its own started from the player's ("copy"), or the player's
    // ("shared"). It takes the place of pre_standard.save's mode; the tag stays the mod's id.
    if (const Value* mode = root->get("save_mode"); mode != nullptr && mode->string() != nullptr) {
        const std::string& chosen = *mode->string();
        out.save_mode = chosen == "own" ? SaveMode::Own : chosen == "copy" ? SaveMode::Copy : SaveMode::Shared;
        if (out.save_tag.empty()) out.save_tag = out.id;
    }
    if (const Value* layers = root->get("layers"); layers != nullptr && layers->array() != nullptr) {
        out.layers_listed = true;
        for (const Value& entry : *layers->array()) {
            Layer layer;
            const std::string name = text_field(entry, "name");
            if (name.empty() || name.find_first_of("/\\") != std::string::npos || !path_stays_inside(name)) return std::nullopt;
            layer.path = "layers/" + name;
            layer.when = read_form_when(entry.get("when"));
            if (const Value* old = pre_layers != nullptr ? pre_layers->get(name) : nullptr) {
                if (!read_old_layer(*old, layer)) return std::nullopt;
                // The old `when` (mods, version, not, any) and-ed with the form's: one any_of entry.
                if (const Value* old_when = old->get("when"); old_when != nullptr) {
                    layer.when.any_of.push_back(read_when(old_when));
                    layer.when.unknown = layer.when.unknown || layer.when.any_of.back().unknown;
                }
            }
            out.layers.push_back(std::move(layer));
        }
    }
    if (out.save_tag.empty()) out.save_tag = out.id;

    // luma.md 6: code/<platform>/mod.<ending>, found by that path alone (the one route for a mod's code).
    if (const Value* code = root->get("code"); code != nullptr) {
        if (code->object() == nullptr) return std::nullopt;
        Plugin plugin;
        for (const std::string& platform : string_list(code->get("platforms"))) {
            const std::string entry = code_entry(platform);
            if (entry.empty() || plugin.binaries.count(platform) != 0u) return std::nullopt;
            plugin.binaries[platform] = entry;
        }
        if (const Value* libraries = code->get("libraries"); libraries != nullptr) {
            if (libraries->object() == nullptr) return std::nullopt;
            for (const auto& [platform, files] : *libraries->object()) {
                if (plugin.binaries.count(platform) == 0u || files.array() == nullptr) return std::nullopt;
                std::vector<std::string>& list = out.code_libraries[platform];
                for (const Value& file : *files.array()) {
                    // A file name in code/<platform>/: no folder part, not the entry library itself.
                    const std::string* name = file.string();
                    if (name == nullptr || name->find_first_of("/\\") != std::string::npos || !path_stays_inside(*name) ||
                        "code/" + platform + "/" + *name == plugin.binaries[platform]) {
                        return std::nullopt;
                    }
                    list.push_back(*name);
                }
            }
        }
        if (!plugin.binaries.empty()) out.plugins.push_back(std::move(plugin));
    }
    // The validator has refused a bad list (L211); a permission without its name here is not read, never half-read.
    if (const Value* permissions = root->get("permissions"); permissions != nullptr && permissions->array() != nullptr) {
        for (const Value& entry : *permissions->array()) {
            Permission permission{text_field(entry, "name"), text_field(entry, "why"), string_list(entry.get("hosts")),
                                  string_list(entry.get("roots"))};
            if (permission.name.empty()) return std::nullopt;
            // Its reason per language, keyed by its name in the text block's own `permissions` (never an option's).
            permission.why_text = form_text(entry.get("why"), words, {"permissions", permission.name});
            out.permissions.push_back(std::move(permission));
        }
    }
    if (const Value* renderer = root->get("renderer"); renderer != nullptr) {
        const Value* const trace = renderer->get("trace");
        const bool* const asked = trace != nullptr ? std::get_if<bool>(&trace->data) : nullptr;
        out.trace = asked != nullptr && *asked;
    }
    return out;
}

// A luma.json past this is not read: real ones are kilobytes.
constexpr std::uintmax_t kManifestLimit = 16u << 20u;

std::optional<PackManifest> parse_pack_manifest(std::string_view text) {
    const std::optional<Value> root = Parser(text).whole();
    if (!root || root->object() == nullptr) return std::nullopt;
    const auto string_of = [](const Value* value) { return value != nullptr && value->string() != nullptr ? *value->string() : std::string(); };
    const auto flag_of = [](const Value* value, bool otherwise) {
        const bool* const flag = value != nullptr ? std::get_if<bool>(&value->data) : nullptr;
        return flag != nullptr ? *flag : otherwise;
    };
    if (string_of(root->get("format")) != "1.0") return std::nullopt;
    PackManifest pack;
    pack.id = string_of(root->get("id"));
    pack.name = string_of(root->get("name"));
    pack.version = string_of(root->get("version"));
    pack.saves_own = string_of(root->get("saves")) == "own";
    if (!valid_mod_id(pack.id)) return std::nullopt;
    const Value* const mods = root->get("mods");
    const Array* const list = mods != nullptr ? mods->array() : nullptr;
    if (list == nullptr) return std::nullopt;
    for (const Value& entry : *list) {
        PackManifest::Member member;
        member.id = string_of(entry.get("id"));
        if (!valid_mod_id(member.id)) return std::nullopt;
        member.version = string_of(entry.get("version"));
        member.file = string_of(entry.get("file"));
        member.required = flag_of(entry.get("required"), true);
        member.on_by_default = flag_of(entry.get("enabled_by_default"), true);
        member.role = string_of(entry.get("role"));
        member.note = string_of(entry.get("note"));
        pack.members.push_back(std::move(member));
    }
    // "options": {"<member id>": {"<option id>": value}}, each value as the member's own form writes a default.
    if (const Value* const given = root->get("options"); given != nullptr && given->object() != nullptr) {
        for (PackManifest::Member& member : pack.members) {
            const Value* const values = given->get(member.id);
            const Object* const fields = values != nullptr ? values->object() : nullptr;
            if (fields == nullptr) continue;
            for (const auto& [option, value] : *fields) {
                std::string written = when_value(value);
                if (!written.empty() || value.string() != nullptr) member.options.emplace_back(option, std::move(written));
            }
        }
    }
    return pack;
}

void apply_pack_options(Manifest& manifest, const std::vector<std::pair<std::string, std::string>>& values) {
    for (const auto& [id, value] : values) {
        const auto option = std::find_if(manifest.options.begin(), manifest.options.end(), [&id](const Option& o) { return o.id == id; });
        if (option == manifest.options.end()) continue;
        if (option->kind == "choice" || option->kind == "toggle") {
            if (std::any_of(option->choices.begin(), option->choices.end(), [&value](const Choice& c) { return c.id == value; })) {
                option->fallback = value;
            }
        } else if (option->kind == "number") {
            if (const std::optional<std::string> stepped = number_value(*option, value)) option->fallback = *stepped;
        } else if (option->kind == "text" || option->kind == "color" || option->kind == "mii") {
            if (const std::optional<std::string> kept = option_value(*option, value)) option->fallback = *kept;
        } else if (option->kind == "key" && !value.empty()) {
            // One device's default, the other's kept: a key: or mouse: name is the keyboard's, anything else the pad's.
            const auto key = std::find_if(manifest.keys.begin(), manifest.keys.end(), [&id](const KeyOption& k) { return k.id == id; });
            if (key == manifest.keys.end()) continue;
            (value.starts_with("key:") || value.starts_with("mouse:") ? key->keyboard : key->pad) = value;
            key->fallback = !key->keyboard.empty() ? key->keyboard : key->pad;
            option->fallback = key->fallback;
        }
    }
}

std::optional<PackManifest> read_pack_manifest(const std::filesystem::path& folder) {
    std::error_code size_error;
    const std::uintmax_t size = std::filesystem::file_size(folder / "pack.json", size_error);
    if (size_error || size > kManifestLimit) return std::nullopt;
    std::ifstream in(folder / "pack.json", std::ios::binary);
    if (!in) return std::nullopt;
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return parse_pack_manifest(text);
}

std::optional<Manifest> read_manifest(const std::filesystem::path& folder) {
    std::error_code size_error;
    const std::uintmax_t size = std::filesystem::file_size(folder / "luma.json", size_error);
    if (size_error || size > kManifestLimit) return std::nullopt;
    std::ifstream in(folder / "luma.json", std::ios::binary);
    if (!in) return std::nullopt;
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::optional<Manifest> manifest = parse_manifest(text);
    // No "layers": the one layer "base" when layers/base is there (luma.md 4).
    std::error_code base_error;
    if (manifest && !manifest->layers_listed) {
        const std::filesystem::path base_folder = folder / "layers" / "base";
        if (std::filesystem::is_directory(base_folder, base_error)) {
            Layer base;
            base.path = "layers/base";
            manifest->layers.push_back(std::move(base));
        }
    }
    return manifest;
}

int compare_versions(std::string_view a, std::string_view b) {
    while (!a.empty() || !b.empty()) {
        const auto next = [](std::string_view& text) {
            unsigned long value = 0;
            std::size_t i = 0;
            for (; i < text.size() && text[i] >= '0' && text[i] <= '9'; ++i) value = value * 10u + static_cast<unsigned long>(text[i] - '0');
            while (i < text.size() && text[i] != '.') ++i;
            text.remove_prefix(i < text.size() ? i + 1u : i);
            return value;
        };
        const unsigned long left = next(a);
        const unsigned long right = next(b);
        if (left != right) return left < right ? -1 : 1;
    }
    return 0;
}

namespace {

// The dotted version `text` bumped at part `part` (0 major, 1 minor), the later parts dropped: "1.4.2", 1 -> "1.5".
std::string bumped(std::string_view text, std::size_t part) {
    std::vector<unsigned long> parts;
    while (!text.empty()) {
        unsigned long value = 0;
        std::size_t i = 0;
        for (; i < text.size() && text[i] >= '0' && text[i] <= '9'; ++i) value = value * 10u + static_cast<unsigned long>(text[i] - '0');
        parts.push_back(value);
        while (i < text.size() && text[i] != '.') ++i;
        text.remove_prefix(i < text.size() ? i + 1u : i);
    }
    parts.resize(part + 1u, 0u);
    ++parts[part];
    std::string out;
    for (std::size_t i = 0; i < parts.size(); ++i) out += (i == 0 ? "" : ".") + std::to_string(parts[i]);
    return out;
}

}  // namespace

int version_in_range(std::string_view version, std::string_view range) {
    // One alternative: 0 inside, -1 below a floor, 1 above a ceiling or off an exact version; 2 when it cannot be read.
    const auto alternative = [version](std::string_view text) {
        int result = 0;
        bool read = false;
        while (!text.empty()) {
            const std::size_t start = text.find_first_not_of(" ,\t");
            if (start == std::string_view::npos) break;
            text.remove_prefix(start);
            std::size_t end = text.find_first_of(" ,\t");
            std::string_view item = text.substr(0, end);
            text.remove_prefix(end == std::string_view::npos ? text.size() : end);
            std::string_view op;
            for (std::string_view candidate : {">=", "<=", ">", "<", "=", "^", "~"}) {
                if (item.starts_with(candidate)) {
                    op = candidate;
                    item.remove_prefix(candidate.size());
                    break;
                }
            }
            // A comparator written with a space after it (">= 1.2") takes the next word.
            if (item.empty() && !op.empty()) {
                const std::size_t next = text.find_first_not_of(" ,\t");
                if (next == std::string_view::npos) return 2;
                text.remove_prefix(next);
                end = text.find_first_of(" ,\t");
                item = text.substr(0, end);
                text.remove_prefix(end == std::string_view::npos ? text.size() : end);
            }
            if (item.starts_with('v')) item.remove_prefix(1u);
            if (const std::size_t tag = item.find_first_of("-+"); tag != std::string_view::npos) item = item.substr(0, tag);
            if (item == "*" || item == "x" || item == "X") {
                read = true;
                continue;
            }
            if (item.empty() || item[0] < '0' || item[0] > '9') return 2;
            // A part written x or * ("1.x") is a ~ or ^ on what comes before it.
            std::string bound(item);
            std::size_t wild = bound.find_first_of("xX*");
            if (wild != std::string::npos && (op.empty() || op == "=")) {
                bound = bound.substr(0, wild > 0 ? wild - 1u : 0u);
                op = std::count(bound.begin(), bound.end(), '.') == 0 ? "^" : "~";
            } else if (wild != std::string::npos) {
                return 2;
            }
            read = true;
            const int against = compare_versions(version, bound);
            if (op == ">=") {
                if (against < 0 && result == 0) result = -1;
            } else if (op == ">") {
                if (against <= 0 && result == 0) result = -1;
            } else if (op == "<=") {
                if (against > 0 && result == 0) result = 1;
            } else if (op == "<") {
                if (against >= 0 && result == 0) result = 1;
            } else if (op == "^" || op == "~") {
                // ^: up to the next major (the next minor for 0.x); ~: up to the next minor.
                const bool zero_major = compare_versions(bound, "1") < 0;
                const std::string ceiling = bumped(bound, op == "~" || zero_major ? 1u : 0u);
                if (against < 0 && result == 0) result = -1;
                if (compare_versions(version, ceiling) >= 0 && result == 0) result = 1;
            } else if (against != 0 && result == 0) {
                result = against;
            }
        }
        return read ? result : 2;
    };
    int first = 2;
    while (true) {
        const std::size_t bar = range.find("||");
        const int result = alternative(range.substr(0, bar));
        if (result == 0) return 0;
        if (first == 2) first = result;
        if (bar == std::string_view::npos) break;
        range.remove_prefix(bar + 2u);
    }
    return first == 2 ? 0 : first;
}

bool when_holds(const When& when, const Situation& situation) {
    if (when.unknown) return false;
    if (!when.regions.empty() && !contains(when.regions, situation.region)) return false;
    if (!when.versions.empty() && !contains(when.versions, situation.version)) return false;
    if (!when.languages.empty() && !contains(when.languages, situation.language)) return false;
    // A platform as luma.md names it (windows-x64), or an operating system's name alone for each of its machines.
    if (!when.platforms.empty() && std::none_of(when.platforms.begin(), when.platforms.end(), [&](const std::string& platform) {
            return platform == situation.platform || (situation.platform.size() > platform.size() &&
                                                      situation.platform.compare(0, platform.size(), platform) == 0 &&
                                                      situation.platform[platform.size()] == '-');
        })) {
        return false;
    }
    if (when.code && !situation.code) return false;
    for (const auto& [option, choices] : when.options) {
        const auto it = situation.options.find(option);
        if (it == situation.options.end() || !contains(choices, it->second)) return false;
    }
    for (const std::string& mod : when.mods) {
        if (!contains(situation.mods, mod)) return false;
    }
    for (const When& one : when.not_any) {
        if (when_holds(one, situation)) return false;
    }
    if (!when.any_of.empty() && std::none_of(when.any_of.begin(), when.any_of.end(), [&](const When& one) { return when_holds(one, situation); })) return false;
    return true;
}

bool layer_used(const Layer& layer, const Situation& situation) {
    if (layer.when.code && !contains(situation.code_layers, layer_name(layer))) return false;
    return when_holds(layer.when, situation);
}

std::string layer_name(const Layer& layer) {
    constexpr std::string_view kFolder = "layers/";
    std::string_view path = layer.path;
    if (path.starts_with(kFolder)) path.remove_prefix(kFolder.size());
    return std::string(path);
}

std::string_view plugin_target() noexcept {
#if defined(_M_ARM64) || defined(__aarch64__)
#define NEBULA_PLUGIN_ARCH "arm64"
#else
#define NEBULA_PLUGIN_ARCH "x64"
#endif
#if defined(_WIN32)
    return "windows-" NEBULA_PLUGIN_ARCH;
#elif defined(__ANDROID__)
    return "android-" NEBULA_PLUGIN_ARCH;
#elif defined(__APPLE__) && TARGET_OS_IPHONE
    return "ios-arm64";
#elif defined(__APPLE__)
    return "macos-" NEBULA_PLUGIN_ARCH;
#else
    return "linux-" NEBULA_PLUGIN_ARCH;
#endif
#undef NEBULA_PLUGIN_ARCH
}

std::string code_entry(std::string_view platform) {
    static constexpr std::pair<std::string_view, std::string_view> kEndings[] = {
        {"windows-x64", "dll"},   {"windows-arm64", "dll"}, {"linux-x64", "so"},     {"linux-arm64", "so"},
        {"macos-arm64", "dylib"}, {"macos-x64", "dylib"},   {"android-arm64", "so"}, {"android-x64", "so"},
        {"ios-arm64", "dylib"},
    };
    for (const auto& [name, ending] : kEndings) {
        if (name == platform) return "code/" + std::string(platform) + "/mod." + std::string(ending);
    }
    return {};
}

std::string language_code(std::string_view folder) {
    static constexpr std::pair<std::string_view, std::string_view> kCodes[] = {
        {"UsEnglish", "en"},       {"EuEnglish", "en-GB"},    {"UsFrench", "fr-CA"},      {"EuFrench", "fr"},
        {"UsSpanish", "es-MX"},    {"EuSpanish", "es"},       {"EuGerman", "de"},         {"EuItalian", "it"},
        {"EuDutch", "nl"},         {"UsPortuguese", "pt"},    {"JpJapanese", "ja"},       {"KrKorean", "ko"},
        {"CnSimpChinese", "zh-Hans"}, {"TwTradChinese", "zh-Hant"},
    };
    for (const auto& [name, code] : kCodes) {
        if (name == folder) return std::string(code);
    }
    return "en";
}

namespace {

// Every language folder a game of the series has messages in (nebula-import's cook/overlay.rs MESSAGE_LANGUAGES).
constexpr std::string_view kMessageLanguages[] = {
    "UsEnglish", "UsFrench", "UsSpanish", "EuEnglish", "EuFrench", "EuGerman", "EuItalian", "EuSpanish", "EuDutch",
    "JpJapanese", "KrKorean", "CnSimpChinese", "TwTradChinese", "UsPortuguese",
};

std::string key_of(std::initializer_list<std::string_view> fields) {
    std::string key;
    for (const std::string_view field : fields) {
        if (!key.empty()) key += '\t';
        key += field;
    }
    return key;
}

std::string lower_text(std::string_view text) {
    std::string out(text);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

// A JSON value as one piece of a key: a number as the shortest text that reads back as it.
std::string value_text(const Value& value) {
    if (const std::string* text = value.string()) return *text;
    if (const double* number = value.number()) {
        char out[32];
        std::snprintf(out, sizeof(out), "%.17g", *number);
        return out;
    }
    if (const bool* flag = std::get_if<bool>(&value.data)) return *flag ? "true" : "false";
    return "null";
}

// A table row named by its "where" columns, sorted, so that two mods naming them in another order name one row.
std::string row_text(const Value& where) {
    const Object* fields = where.object();
    if (fields == nullptr) return value_text(where);
    std::vector<std::string> parts;
    for (const auto& [column, value] : *fields) parts.push_back(column + "=" + value_text(value));
    std::sort(parts.begin(), parts.end());
    std::string out;
    for (const std::string& part : parts) out += (out.empty() ? "" : ",") + part;
    return out;
}

void add_lines(std::vector<std::string>& keys, std::string_view kind, std::string_view id, std::string_view language) {
    if (!language.empty()) {
        keys.push_back(key_of({kind, id, language}));
        return;
    }
    for (const std::string_view folder : kMessageLanguages) keys.push_back(key_of({kind, id, folder}));
}

}  // namespace

bool rows_set_game(const Rows& rows) noexcept {
    return !rows.galaxies.empty() || !rows.music.empty() || !rows.event_flags.empty() || !rows.comet_schedule.empty() ||
           !rows.text.empty() || !rows.text_like.empty() || !rows.story.empty();
}

bool layer_sets_game(const Layer& layer) noexcept {
    return rows_set_game(layer.rows) || !layer.materials.empty() || !layer.object_changes.empty() || !layer.comet_time_limits.empty() ||
           !layer.stages.empty() || !layer.player_constants.empty() || !layer.tunables.empty() || !layer.object_classes.empty() || !layer.forms.empty() ||
           !layer.sound_effects.empty() || !layer.player_animations.empty();
}

bool manifest_sets_game(const Manifest& manifest) noexcept {
    if (rows_set_game(manifest) || !manifest.achievements.empty() || manifest.save_mode != SaveMode::Shared) return true;
    const std::string target(plugin_target());
    return std::any_of(manifest.plugins.begin(), manifest.plugins.end(),
                       [&target](const Plugin& plugin) { return plugin.binaries.find(target) != plugin.binaries.end(); });
}

std::vector<std::string> setting_keys(const Rows& rows) {
    std::vector<std::string> keys;
    for (const Galaxy& galaxy : rows.galaxies) keys.push_back(key_of({"galaxy", galaxy.name}));
    for (const Music& music : rows.music) keys.push_back(key_of({"music", music.name}));
    for (const EventFlag& flag : rows.event_flags) keys.push_back(key_of({"event flag", flag.name}));
    for (const CometSchedule& schedule : rows.comet_schedule) keys.push_back(key_of({"comet schedule", std::to_string(schedule.dome)}));
    for (const auto& [id, words] : rows.text) add_lines(keys, "line", id, {});
    for (const auto& [part, value] : rows.story) keys.push_back(key_of({"story", part}));
    return keys;
}

std::vector<std::string> setting_keys(const Layer& layer) {
    std::vector<std::string> keys = setting_keys(layer.rows);
    for (const auto& [material, file] : layer.materials) keys.push_back(key_of({"material", lower_text(material)}));
    for (const ObjectChange& change : layer.object_changes) {
        keys.push_back(key_of({"object", std::to_string(change.where), change.object}));
    }
    for (const CometLimit& limit : layer.comet_time_limits) {
        keys.push_back(key_of({"comet limit", limit.galaxy, std::to_string(limit.mission)}));
    }
    for (const StageRule& rule : layer.stages) keys.push_back(key_of({"stage", rule.stage, std::to_string(rule.scenario)}));
    for (const PlayerConstant& constant : layer.player_constants) {
        keys.push_back(key_of({"constant", std::to_string(constant.character), constant.name, std::to_string(constant.index)}));
    }
    for (const Tunable& tunable : layer.tunables) keys.push_back(key_of({"tunable", tunable.key}));
    for (const ObjectClass& object : layer.object_classes) keys.push_back(key_of({"class", object.name}));
    for (const Form& form : layer.forms) keys.push_back(key_of({"form", form.name}));
    for (const SoundEffect& sound : layer.sound_effects) keys.push_back(key_of({"sound", sound.name}));
    for (const PlayerAnimation& animation : layer.player_animations) keys.push_back(key_of({"animation", animation.name}));
    return keys;
}

namespace {
std::atomic<TableReader> s_table_reader{nullptr};
}

void set_table_reader(TableReader reader) noexcept {
    s_table_reader.store(reader, std::memory_order_release);
}

std::vector<std::string> merge_keys(std::string_view path, std::string_view json) {
    std::vector<std::string> keys;
    const std::string lower = lower_text(path.substr(path.starts_with('/') ? 1u : 0u));
    if (lower.ends_with(".tsv")) {
        if (const TableReader reader = s_table_reader.load(std::memory_order_acquire); reader != nullptr) {
            for (const std::string& row : reader(lower, json)) keys.push_back(key_of({"row", row}));
        }
        return keys;
    }
    if (!lower.ends_with(".json") || lower.ends_with(".jpc.json") || lower.ends_with("particlenames.bcsv.json")) return keys;
    const std::optional<Value> root = Parser(json).whole();
    if (!root || root->object() == nullptr) return keys;
    // Messages: every language the game has, or the one its folder names.
    std::string language;
    bool messages = lower == "messagedata/messages.json";
    if (!messages && lower.ends_with("/messagedata/message.arc/message.bmg.json") && std::count(lower.begin(), lower.end(), '/') == 3) {
        messages = true;
        language = std::string(path.substr(path.starts_with('/') ? 1u : 0u, lower.find('/')));
    }
    if (messages) {
        for (const char* part : {"lines", "flows"}) {
            if (const Value* entries = root->get(part); entries != nullptr && entries->object() != nullptr) {
                for (const auto& [id, value] : *entries->object()) add_lines(keys, part[0] == 'l' ? "line" : "flow", id, language);
            }
        }
        return keys;
    }
    const std::string table = lower.substr(0, lower.size() - 5u);
    if (const Value* removes = root->get("remove"); removes != nullptr && removes->array() != nullptr) {
        for (const Value& where : *removes->array()) keys.push_back(key_of({"row", table, row_text(where)}));
    }
    if (const Value* changes = root->get("change"); changes != nullptr && changes->array() != nullptr) {
        for (const Value& change : *changes->array()) {
            const Value* where = change.get("where");
            const Value* set = change.get("set");
            if (where == nullptr || set == nullptr || set->object() == nullptr) continue;
            const std::string row = row_text(*where);
            for (const auto& [column, value] : *set->object()) keys.push_back(key_of({"cell", table, row, column}));
        }
    }
    return keys;
}

}  // namespace galaxy::luma

// ---- Official Dev Mode's session file (dev_session.h), read with the manifest's JSON reader --------------------------

namespace galaxy::dev_session {

namespace {

constexpr std::size_t kMostListed = 64;  // dev_mods, watch, mandatory: each at most this many

bool lower_hex(std::string_view text) noexcept {
    for (const char c : text) {
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    }
    return true;
}

// A list of texts, each passing `good`; false (and `why`) for anything else.
template <typename Good>
bool text_list(const luma::Value* value, std::string_view key, std::vector<std::string>& out, std::string& why, Good good) {
    if (value == nullptr) return true;
    const luma::Array* items = value->array();
    if (items == nullptr) {
        why = std::string(key) + " is not a list";
        return false;
    }
    if (items->size() > kMostListed) {
        why = std::string(key) + " lists more than 64";
        return false;
    }
    for (const luma::Value& item : *items) {
        const std::string* text = item.string();
        if (text == nullptr || !good(*text)) {
            why = std::string(key) + " holds an entry that is not of its form";
            return false;
        }
        out.push_back(*text);
    }
    return true;
}

bool absolute_path(const std::string& text) {
    return !text.empty() && text.size() <= 4096u && text.find('\0') == std::string::npos && text_path(text).is_absolute();
}

// Days from 1970-01-01 to the date (the proleptic Gregorian calendar).
std::int64_t days_from_civil(std::int64_t year, unsigned month, unsigned day) noexcept {
    year -= month <= 2 ? 1 : 0;
    const std::int64_t era = (year >= 0 ? year : year - 399) / 400;
    const unsigned year_of_era = static_cast<unsigned>(year - era * 400);
    const unsigned day_of_year = (153u * (month + (month > 2 ? static_cast<unsigned>(-3) : 9u)) + 2u) / 5u + day - 1u;
    const unsigned day_of_era = year_of_era * 365u + year_of_era / 4u - year_of_era / 100u + day_of_year;
    return era * 146097 + static_cast<std::int64_t>(day_of_era) - 719468;
}

}  // namespace

std::optional<Saves> saves_named(std::string_view name) {
    if (name == "isolated") return Saves::Isolated;
    if (name == "main") return Saves::Main;
    if (name == "preset:120stars") return Saves::Preset120;
    return std::nullopt;
}

std::string_view saves_folder(Saves saves) {
    switch (saves) {
        case Saves::Main:
            return "";
        case Saves::Preset120:
            return "dev-preset-120stars";
        case Saves::Isolated:
            break;
    }
    return "dev";
}

std::optional<std::int64_t> utc_seconds(std::string_view text) {
    // YYYY-MM-DDTHH:MM:SS, then an optional fraction, then Z.
    if (text.size() < 20u || text.back() != 'Z') return std::nullopt;
    const auto digits = [&](std::size_t at, std::size_t count, unsigned& out) {
        out = 0;
        for (std::size_t i = at; i < at + count; ++i) {
            if (text[i] < '0' || text[i] > '9') return false;
            out = out * 10u + static_cast<unsigned>(text[i] - '0');
        }
        return true;
    };
    unsigned year = 0, month = 0, day = 0, hour = 0, minute = 0, second = 0;
    if (!digits(0, 4, year) || text[4] != '-' || !digits(5, 2, month) || text[7] != '-' || !digits(8, 2, day) ||
        (text[10] != 'T' && text[10] != 't') || !digits(11, 2, hour) || text[13] != ':' || !digits(14, 2, minute) ||
        text[16] != ':' || !digits(17, 2, second)) {
        return std::nullopt;
    }
    std::string_view rest = text.substr(19, text.size() - 20u);
    if (!rest.empty()) {
        if (rest.size() < 2u || rest.size() > 10u || rest[0] != '.') return std::nullopt;
        for (const char c : rest.substr(1)) {
            if (c < '0' || c > '9') return std::nullopt;
        }
    }
    static constexpr unsigned kMonthDays[] = {31, 29, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    const bool leap = (year % 4u == 0u && year % 100u != 0u) || year % 400u == 0u;
    if (month < 1u || month > 12u || day < 1u || day > kMonthDays[month - 1u] || (month == 2u && day == 29u && !leap) ||
        hour > 23u || minute > 59u || second > 59u) {
        return std::nullopt;
    }
    return days_from_civil(year, month, day) * 86400 + static_cast<std::int64_t>(hour) * 3600 +
           static_cast<std::int64_t>(minute) * 60 + static_cast<std::int64_t>(second);
}

std::optional<Session> parse(std::string_view text, std::string& why) {
    const std::optional<luma::Value> root = luma::Parser(text).whole();
    const luma::Object* fields = root ? root->object() : nullptr;
    if (fields == nullptr) {
        why = "it is not a JSON object";
        return std::nullopt;
    }
    static constexpr std::string_view kKeys[] = {"format", "nonce", "parent_pid", "dev_mods", "watch", "save", "mandatory", "created"};
    for (std::size_t i = 0; i < fields->size(); ++i) {
        const std::string& name = (*fields)[i].first;
        if (std::find(std::begin(kKeys), std::end(kKeys), name) == std::end(kKeys)) {
            why = "it has a key the session's form lacks: " + name.substr(0, 64);
            return std::nullopt;
        }
        for (std::size_t j = 0; j < i; ++j) {
            if ((*fields)[j].first == name) {
                why = "it names " + name + " twice";
                return std::nullopt;
            }
        }
    }
    Session session;
    const double* format = root->get("format") != nullptr ? root->get("format")->number() : nullptr;
    if (format == nullptr || *format != 1.0) {
        why = "its format is not 1";
        return std::nullopt;
    }
    const std::string* nonce = root->get("nonce") != nullptr ? root->get("nonce")->string() : nullptr;
    if (nonce == nullptr || nonce->size() != 32u || !lower_hex(*nonce)) {
        why = "its nonce is not 32 lower-case hex digits";
        return std::nullopt;
    }
    session.nonce = *nonce;
    const double* pid = root->get("parent_pid") != nullptr ? root->get("parent_pid")->number() : nullptr;
    if (pid == nullptr || !(*pid >= 1.0 && *pid <= 4294967295.0) || *pid != std::floor(*pid)) {
        why = "its parent_pid is not a process id";
        return std::nullopt;
    }
    session.parent_pid = static_cast<std::uint64_t>(*pid);
    if (!text_list(root->get("dev_mods"), "dev_mods", session.dev_mods, why, [](const std::string& id) { return luma::valid_mod_id(id); })) {
        return std::nullopt;
    }
    std::vector<std::string> texts;
    if (!text_list(root->get("watch"), "watch", texts, why, absolute_path)) return std::nullopt;
    for (const std::string& path : texts) session.watch.push_back(text_path(path));
    texts.clear();
    const auto luma_file = [](const std::string& path) {
        return absolute_path(path) && path.size() > 5u && path.compare(path.size() - 5u, 5u, ".luma") == 0;
    };
    if (!text_list(root->get("mandatory"), "mandatory", texts, why, luma_file)) return std::nullopt;
    for (const std::string& path : texts) session.mandatory.push_back(text_path(path));
    if (const luma::Value* save = root->get("save"); save != nullptr) {
        const std::string* name = save->string();
        const std::optional<Saves> saves = name != nullptr ? saves_named(*name) : std::nullopt;
        if (!saves) {
            why = "its save is not isolated, main or preset:120stars";
            return std::nullopt;
        }
        session.saves = *saves;
    }
    const std::string* created = root->get("created") != nullptr ? root->get("created")->string() : nullptr;
    const std::optional<std::int64_t> seconds = created != nullptr ? utc_seconds(*created) : std::nullopt;
    if (!seconds) {
        why = "its created is not a UTC time (YYYY-MM-DDTHH:MM:SSZ)";
        return std::nullopt;
    }
    session.created = *seconds;
    return session;
}

namespace {
constexpr std::string_view kReloadKindNames[] = {"code", "textures", "shaders", "tables", "messages", "manifest"};

// A package path: '/' between parts, no empty, "." or ".." part, no '\\' or ':' (not a drive), no 0.
bool package_path(const std::string& text) {
    if (text.empty() || text.size() > 1024u || text.find('\0') != std::string::npos || text.find('\\') != std::string::npos ||
        text.find(':') != std::string::npos) {
        return false;
    }
    std::size_t start = 0;
    while (start <= text.size()) {
        const std::size_t end = std::min(text.find('/', start), text.size());
        const std::string_view part(text.data() + start, end - start);
        if (part.empty() || part == "." || part == "..") return false;
        start = end + 1u;
    }
    return true;
}
}  // namespace

std::string_view reload_kind_name(ReloadKind kind) {
    const auto index = static_cast<std::size_t>(kind);
    return index < std::size(kReloadKindNames) ? kReloadKindNames[index] : std::string_view("code");
}

std::optional<ReloadKind> reload_kind_named(std::string_view name) {
    for (std::size_t i = 0; i < std::size(kReloadKindNames); ++i) {
        if (kReloadKindNames[i] == name) return static_cast<ReloadKind>(i);
    }
    return std::nullopt;
}

bool reload_kind_served(ReloadKind kind) {
    return std::find(std::begin(kReloadKindsServed), std::end(kReloadKindsServed), kind) != std::end(kReloadKindsServed);
}

}  // namespace galaxy::dev_session

namespace galaxy::luma {
namespace {
bool same_json(const Value& a, const Value& b) {
    if (a.data.index() != b.data.index()) return false;
    if (const std::string* text = a.string()) return *text == *b.string();
    if (const double* number = a.number()) return *number == *b.number();
    if (const bool* flag = std::get_if<bool>(&a.data)) return *flag == std::get<bool>(b.data);
    if (const Array* items = a.array()) {
        const Array* others = b.array();
        if (others == nullptr || items->size() != others->size()) return false;
        for (std::size_t i = 0; i < items->size(); ++i) {
            if (!same_json((*items)[i], (*others)[i])) return false;
        }
        return true;
    }
    if (const Object* fields = a.object()) {
        const Object* others = b.object();
        if (others == nullptr || fields->size() != others->size()) return false;
        for (const auto& [name, value] : *fields) {
            const Value* other = b.get(name);
            if (other == nullptr || !same_json(value, *other)) return false;
        }
        return true;
    }
    return true;  // null
}
}  // namespace

std::optional<std::vector<std::string>> changed_keys(std::string_view before, std::string_view after) {
    const std::optional<Value> old_root = Parser(before).whole();
    const std::optional<Value> new_root = Parser(after).whole();
    if (!old_root || !new_root || old_root->object() == nullptr || new_root->object() == nullptr) return std::nullopt;
    std::vector<std::string> changed;
    for (const auto& [name, value] : *new_root->object()) {
        const Value* old_value = old_root->get(name);
        if ((old_value == nullptr || !same_json(*old_value, value)) && std::find(changed.begin(), changed.end(), name) == changed.end()) {
            changed.push_back(name);
        }
    }
    for (const auto& [name, value] : *old_root->object()) {
        if (new_root->get(name) == nullptr && std::find(changed.begin(), changed.end(), name) == changed.end()) changed.push_back(name);
    }
    return changed;
}

bool key_needs_restart(std::string_view key) {
    static constexpr std::string_view kLive[] = {"name", "version", "authors", "summary", "license", "links",
                                                 "icon", "pictures", "options", "keys", "text", "description",
                                                 "banner", "credits", "categories", "tags"};
    return std::find(std::begin(kLive), std::end(kLive), key) == std::end(kLive);
}
}  // namespace galaxy::luma

namespace galaxy::dev_session {

std::optional<ReloadRequest> parse_reload_request(std::string_view text, std::string& why) {
    const std::optional<luma::Value> root = luma::Parser(text).whole();
    if (!root || root->object() == nullptr) {
        why = "it is not a JSON object";
        return std::nullopt;
    }
    ReloadRequest request;
    if (const luma::Value* n = root->get("n"); n != nullptr && n->number() != nullptr) {
        const double number = *n->number();
        if (!(number >= -9007199254740991.0 && number <= 9007199254740991.0) || number != std::floor(number)) {
            why = "its n is not an integer";
            return std::nullopt;
        }
        request.n = std::to_string(static_cast<long long>(number));
    } else if (n != nullptr && !std::holds_alternative<std::monostate>(n->data)) {
        why = "its n is not an integer";
        return std::nullopt;
    }
    if (const luma::Value* kind = root->get("kind"); kind != nullptr) {
        const std::string* name = kind->string();
        const std::optional<ReloadKind> named = name != nullptr ? reload_kind_named(*name) : std::nullopt;
        if (!named) {
            why = "its kind is not code, textures, shaders, tables, messages or manifest";
            return std::nullopt;
        }
        request.kind = *named;
    }
    if (const luma::Value* paths = root->get("paths"); paths != nullptr) {
        const luma::Array* items = paths->array();
        if (items == nullptr || items->size() > kMostReloadPaths) {
            why = "its paths are not a list of at most 4096";
            return std::nullopt;
        }
        for (const luma::Value& item : *items) {
            const std::string* path = item.string();
            if (path == nullptr || !package_path(*path)) {
                why = "its paths hold one that is not a package path";
                return std::nullopt;
            }
            request.paths.push_back(*path);
        }
    }
    return request;
}

}  // namespace galaxy::dev_session
