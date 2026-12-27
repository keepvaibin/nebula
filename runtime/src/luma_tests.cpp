// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// luma.json in the one form (docs/modding/reference/luma-json.md; the validator is the rule): what the reader takes,
// pre_standard's rows (OLD-ROWS.md), and what a person might get wrong. Refusals are the validator's, tested there.
#include "galaxy/luma.h"
#include "galaxy/test_temp.h"
#include "nebula_text_tags.h"
#include "../../native/include/nebula_color_wheel.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <optional>
#include <string>

namespace {

int failed = 0;

void check(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "FAILED: %s\n", what);
        ++failed;
    }
}

// A manifest of the form with `more` (members after the required ones, each with its leading comma).
std::string one_form(const std::string& id, const std::string& more) {
    return R"({"format":"1.0","id":")" + id + R"(","name":"N","version":"1.0.0","summary":"S","authors":["A"],"game":{"id":"RMG"})" + more + "}";
}

// One layer "l" whose old keys (pre_standard.layers.l) are `old`.
std::string old_layer(const std::string& old) {
    return one_form("abc", R"(,"layers":[{"name":"l"}],"pre_standard":{"layers":{"l":{)" + old + "}}}");
}

// pre_standard's top holding `old`.
std::string old_top(const std::string& old) {
    return one_form("abc", R"(,"layers":[],"pre_standard":{)" + old + "}");
}

constexpr const char* kGood = R"({
  "format": "1.0",
  "id": "kaizo",
  "name": "Kaizo",
  "summary": "Harder.\nMuch \"harder\" \u00e9 \ud83d\ude00",
  "version": "2.1.0",
  "game": { "id": "RMG", "regions": ["RMGE01", "RMGJ01"] },
  "authors": ["A", "B"],
  "license": "MIT",
  "links": { "home": "https://x.example", "source": "https://y.example" },
  "text": {
    "JpJapanese": { "name": "カイゾウ", "options": { "lives": { "name": "残機", "value_names": { "one": "一" } } } },
    "EuFrench": { "name": "Kaïzo", "summary": "Plus dur." }
  },
  "needs": [{ "id": "base-mod", "version": ">=1.2" }],
  "conflicts": [{ "id": "old-mod", "why": "Both change the lives." }, { "id": "other", "why": "Same stage." }],
  "load": { "after": ["base-mod"] },
  "options": [
    { "key": "lives", "kind": "choice", "name": "Lives", "default": "one", "values": ["off", "one"], "value_names": { "off": "Off", "one": "One" } },
    { "key": "bad", "kind": "choice", "name": "Falls back", "default": "nope", "values": ["first"], "value_names": { "first": "F" } },
    { "key": "hard", "kind": "toggle", "name": "Hard", "default": true },
    { "key": "label", "kind": "text", "name": "Label", "default": "x", "max_length": 8 },
    { "key": "jump", "kind": "key", "name": "Jump", "default": "A" }
  ],
  "layers": [
    { "name": "base" },
    { "name": "one", "when": { "option": { "lives": ["one"] } } },
    { "name": "jp", "when": { "region": ["RMGJ01"], "language": ["JpJapanese"], "platform": ["android-arm64", "windows-x64"] } },
    { "name": "odd", "when": { "someday": true } },
    { "name": "coded", "when": { "code": true } },
    { "name": "hard", "when": { "option": { "hard": true } } },
    { "name": "old", "when": { "language": ["UsEnglish"] } }
  ],
  "pre_standard": {
    "save": { "mode": "copy", "path": "save", "tag": "family", "player_can_change": true },
    "layers": {
      "base": { "tunables": { "GameRules.cDodoryuShellOnly": true, "SequenceUtil.cMissStarPieceNum": -999 } },
      "old": { "when": { "mods": ["base-mod"], "platform": ["windows"] } }
    }
  },
  "future_field": { "anything": [1, 2, { "x": null }] }
})";

// A JSON string's text (the table's: no \u escapes).
std::string unquoted(const std::string& json) {
    std::string out;
    for (std::size_t i = 1; i + 1u < json.size(); ++i) {
        char c = json[i];
        if (c == '\\') {
            c = json[++i];
            if (c == 't') c = '\t';
        }
        out += c;
    }
    return out;
}

// The game reads every value of the validator's table (crates/luma-validate/tests/data/option-values.tsv) as it does.
void check_option_values() {
    using namespace galaxy::luma;
    const std::filesystem::path table = std::filesystem::path(__FILE__).parent_path().parent_path().parent_path() /
                                        "crates" / "luma-validate" / "tests" / "data" / "option-values.tsv";
    std::ifstream in(table, std::ios::binary);
    std::string line;
    unsigned rows = 0;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        const std::size_t first = line.find('\t');
        const std::size_t second = line.find('\t', first + 1u);
        const std::string option = line.substr(0, first);
        const std::string value = unquoted(line.substr(first + 1u, second - first - 1u));
        const std::string stored = line.substr(second + 1u);
        const std::optional<Manifest> read = parse_manifest(one_form("abc", R"(,"layers":[],"options":[)" + option + "]"));
        check(read && read->options.size() == 1u, line.c_str());
        if (!read || read->options.size() != 1u) continue;
        const std::optional<std::string> got = option_value(read->options[0], value);
        check(stored == "refused" ? !got : got && *got == unquoted(stored), line.c_str());
        ++rows;
    }
    check(rows > 40u, "the table of option values read");
}

// The colour wheel of a "color" option: what it shows is written back as read, and each part's arrows move that part.
void check_color_wheel() {
    bool same = true;
    char out[10] = {}, state[64] = {};
    for (unsigned at = 0; at <= 0xFFFFFFu; at += 4099u) {  // a stride that visits every byte's values
        char text[10];
        std::snprintf(text, sizeof(text), "#%06X", at);
        nebula_color::Pick pick, kept;
        same = same && nebula_color::read_text(pick, text);
        nebula_color::write_state(pick, state);
        same = same && nebula_color::read_state(kept, state);
        nebula_color::write_text(kept, out);
        same = same && std::string(out) == text;
    }
    check(same, "a colour nobody changed is written back as it was read, through the state the picture is drawn from");
    nebula_color::Pick pick;
    pick.alpha = true;
    check(nebula_color::read_text(pick, "#ffd04080"), "a colour with opacity is read, small letters too");
    nebula_color::write_text(pick, out);
    check(std::string(out) == "#FFD04080", "a colour with opacity is written in capitals");
    for (const char* bad : {"", "#FFF", "FFD040", "#FFD04", "#GG0000", "#FFD040801"}) {
        check(!nebula_color::read_text(pick, bad), "text that is no colour is refused");
    }
    pick.area = nebula_color::kAlpha;
    nebula_color::step(pick, -1, 0);
    nebula_color::write_text(pick, out);
    check(std::string(out).substr(0, 7) == "#FFD040" && std::string(out) != "#FFD04080", "the opacity bar's arrows change the opacity only");
    pick.area = nebula_color::kPalette;
    nebula_color::step(pick, 0, -1);
    check(nebula_color::palette_of(pick) == 0, "from a colour that is no palette colour the first press takes the first");
    nebula_color::step(pick, 1, 0);
    check(nebula_color::palette_of(pick) == 1, "right takes the next palette colour");
    nebula_color::Pick solid;
    solid.area = nebula_color::kValue;
    nebula_color::next_area(solid, 1);
    check(solid.area == nebula_color::kPalette, "a colour without opacity has no opacity part");
}

// Format 1.2: what an option gains, and the rules.
void check_format_1_2() {
    using namespace galaxy::luma;
    // A manifest that says 1.2 is read whole, not by format and id only as a newer one is.
    const std::optional<Manifest> said = parse_manifest(
        R"({"format":"1.2","id":"abc","name":"Said","version":"1.0.0","summary":"S","authors":["A"],"game":{"id":"RMG"},)"
        R"("options":[{"key":"match","kind":"button","name":"Match"}]})");
    check(said && said->name.fallback == "Said" && said->options.size() == 1u, "1.2: a manifest of format 1.2 is read");
    const std::optional<Manifest> read = parse_manifest(one_form("abc", R"(,"layers":[],"options":[
        {"key":"who","kind":"mii","name":"Mii","default":"","section":"Character","help":"Whose face."},
        {"key":"body","kind":"choice","name":"Body","default":"tall","values":["small","tall"],"value_names":{"small":"S","tall":"T"},
         "value_images":{"small":"media/s.png"},"preview":{"kind":"mii_body","mii_option":"who"}},
        {"key":"match","kind":"button","name":"Match","enabled_when":{"option":"who","not_empty":true},"disabled_reason":"Choose a Mii."},
        {"key":"glow","kind":"color","name":"Glow","default":"#aabbcc80","alpha":true,
         "visible_when":{"all":[{"option":"body","in":["tall"]},{"any":[{"option":"big","equals":true},{"option":"shirt","not_equals":"#ffffff"}]}]}},
        {"key":"size","kind":"number","name":"Size","default":1,"min":0,"max":2,"step":0.5,"display":"slider","unit":"x"},
        {"key":"big","kind":"toggle","name":"Big","default":false},
        {"key":"shirt","kind":"color","name":"Shirt","default":"#FFFFFF"}],
        "text":{"EuFrench":{"sections":{"Character":"Personnage"},"options":{"who":{"help":"Le visage."},"match":{"disabled_reason":"Un Mii."}}}})"));
    check(read && read->options.size() == 7u, "1.2: every option read, a button and a mii too");
    if (!read || read->options.size() != 7u) return;
    const std::vector<Option>& o = read->options;
    check(o[0].kind == "mii" && o[0].fallback.empty() && o[0].section.fallback == "Character" && o[0].section.in("fr") == "Personnage" &&
              o[0].help.fallback == "Whose face." && o[0].help.in("fr") == "Le visage.",
          "1.2: a mii option with its section and help, translated");
    check(o[1].preview_mii == "who" && o[1].value_images.size() == 1u && o[1].value_images[0].first == "small" &&
              o[1].value_images[0].second == "media/s.png",
          "1.2: a choice's pictures and preview");
    check(o[2].kind == "button" && o[2].enabled_when && o[2].disabled_reason.fallback == "Choose a Mii." &&
              o[2].disabled_reason.in("fr") == "Un Mii.",
          "1.2: a button's rule and reason");
    check(o[3].alpha && o[3].fallback == "#AABBCC80" && !o[6].alpha && o[6].fallback == "#FFFFFF", "1.2: colours in capitals");
    check(o[4].slider && o[4].unit == "x" && !o[0].slider, "1.2: a slider and its unit");
    if (!o[2].enabled_when || !o[3].visible_when) return;
    std::map<std::string, std::string, std::less<>> now{{"who", ""}, {"body", "tall"}, {"big", "0"}, {"shirt", "#FFFFFF"}};
    const auto value = [&now](std::string_view key) -> std::optional<std::string> {
        const auto found = now.find(key);
        return found == now.end() ? std::nullopt : std::optional<std::string>(found->second);
    };
    check(!rule_holds(*o[2].enabled_when, value), "1.2: not_empty with no Mii");
    now["who"] = "0123456789abcdef";
    check(rule_holds(*o[2].enabled_when, value), "1.2: not_empty with a Mii");
    check(!rule_holds(*o[3].visible_when, value), "1.2: neither of any");
    now["big"] = "1";
    check(rule_holds(*o[3].visible_when, value), "1.2: equals true is a toggle's 1");
    now["big"] = "0";
    now["shirt"] = "#000000";
    check(rule_holds(*o[3].visible_when, value), "1.2: not_equals, the colour written in small letters");
    now["body"] = "small";
    check(!rule_holds(*o[3].visible_when, value), "1.2: all needs each");
    now.erase("who");
    check(!rule_holds(*o[2].enabled_when, value), "1.2: an option that is not there holds nothing");
}

}  // namespace

int main() {
    using namespace galaxy::luma;
    // The validator's id: 3 to 64 of a-z 0-9 - ., a letter first, no "..", no "." at the end; no name Windows keeps.
    for (const char* bad : {"../up", "a/b", "a\\b", "UPPER", "with space", "", "ab", "1ab", "-ab", "a..b", "abc.", "con", "nul",
                            "com1", "lpt9", "con.mod"}) {
        const std::string text = one_form(std::string(bad) == "a\\b" ? "a\\\\b" : bad, R"(,"layers":[])");
        check(!parse_manifest(text).has_value(), bad);
    }
    check(parse_manifest(one_form("a-1", R"(,"layers":[])")).has_value(), "a good id");
    check(parse_manifest(one_form("my.mod-2", R"(,"layers":[])")).has_value(), "an id with a dot");
    // The same rule for every reader of an id (valid_mod_id: the ids record, the data folders; M-093, M-083).
    for (const char* bad : {"../up", "a/b", "UPPER", "", "ab", "1ab", "-ab", "a..b", "abc.", "con", "com1", "con.mod"}) {
        check(!valid_mod_id(bad), bad);
    }
    check(valid_mod_id("a-1") && valid_mod_id("my.mod-2") && valid_mod_id("speedrun.timer"), "valid_mod_id takes a dot inside an id");
    const std::optional<Manifest> read = parse_manifest(kGood);
    check(read.has_value(), "a good file reads");
    if (!read) return 1;
    const Manifest& m = *read;
    check(m.format == 1u && m.format_minor == 0u && m.id == "kaizo" && m.version == "2.1.0" && m.game == "RMG", "the plain fields");
    check(m.regions == std::vector<std::string>{"RMGE01", "RMGJ01"}, "game.regions");
    check(m.name.in("ja") == "カイゾウ", "a translation from text.<language>.name");
    check(m.name.in("fr-CA") == "Kaïzo", "the language without its region");
    check(m.name.in("de") == "Kaizo", "the name as given");
    check(m.description.fallback == "Harder.\nMuch \"harder\" \xC3\xA9 \xF0\x9F\x98\x80" && m.description.in("fr") == "Plus dur.",
          "summary: escapes and pairs, and its translation");
    check(m.license == "MIT" && m.homepage == "https://x.example", "license and links.home");
    check(m.authors.size() == 2u, "authors");
    check(m.needs.size() == 1u && m.needs[0].id == "base-mod" && m.needs[0].version == ">=1.2", "needs");
    check(m.conflicts.size() == 2u && m.conflicts[0].id == "old-mod" && m.conflicts[0].version.empty(), "conflicts by id");
    check(m.load_after == std::vector<std::string>{"base-mod"} && m.load_before.empty(), "load.after");
    check(m.options.size() == 5u, "choice, choice, toggle, text and key read (services-mods 8)");
    if (m.options.size() == 5u) {
        check(m.options[3].kind == "text" && m.options[3].fallback == "x" && m.options[3].max_length == 8u &&
                  m.options[3].choices.empty(),
              "a text option: its default text and max_length, no choices");
        check(m.options[4].kind == "key" && m.options[4].fallback == "A" && m.options[4].choices.empty(),
              "a key option: its default control");
        check(m.options[0].kind == "choice" && m.options[2].kind == "toggle", "the kinds kept");
        const Option& lives = m.options[0];
        check(lives.id == "lives" && lives.fallback == "one" && lives.choices.size() == 2u && lives.choices[1].name.fallback == "One" &&
                  lives.choices[1].name.in("ja") == "一" && lives.name.in("ja") == "残機",
              "a choice option, its value names and their translations");
        check(m.options[1].fallback == "first", "a default that isn't a value falls back to the first");
        check(m.options[2].choices.size() == 2u && m.options[2].choices[0].id == "off" && m.options[2].choices[1].id == "on" &&
                  m.options[2].fallback == "on",
              "a toggle is off and on, true starts on");
    }
    check(m.layers.size() == 7u && m.layers_listed && m.layers[0].path == "layers/base", "layers by name, at layers/<name>");
    check(m.layers.size() == 7u && std::any_of(m.layers[0].tunables.begin(), m.layers[0].tunables.end(), [](const Tunable& t) {
              return t.key == "SequenceUtil.cMissStarPieceNum" && t.value == -999.0;
          }),
          "a layer's old tunables from pre_standard.layers.<name>");
    check(m.save_path == "save" && m.save_mode == SaveMode::Copy && m.save_tag == "family" && m.save_player_can_change,
          "pre_standard's save");
    const std::optional<Manifest> plain = parse_manifest(one_form("abc", R"(,"layers":[])"));
    check(plain && plain->save_mode == SaveMode::Shared && plain->save_tag == "abc" && !plain->save_player_can_change,
          "normal saves unless pre_standard says");
    check(plain && plain->regions.empty(), "no game.regions: every disc");
    {
        // Format 1.1's save_mode, at the top: the three modes, the tag the mod's id; it wins over pre_standard.save's mode.
        const auto mode_of = [](const std::string& more) {
            const std::optional<Manifest> m = parse_manifest(one_form("abc", R"(,"layers":[])" + more));
            return m ? std::optional<std::pair<SaveMode, std::string>>({m->save_mode, m->save_tag}) : std::nullopt;
        };
        check(mode_of(R"(,"save_mode":"own")") == std::make_pair(SaveMode::Own, std::string("abc")), "save_mode own");
        check(mode_of(R"(,"save_mode":"copy")") == std::make_pair(SaveMode::Copy, std::string("abc")), "save_mode copy");
        check(mode_of(R"(,"save_mode":"shared")") == std::make_pair(SaveMode::Shared, std::string("abc")), "save_mode shared");
        check(mode_of(R"(,"save_mode":"own","pre_standard":{"save":{"mode":"copy","tag":"family"}})") ==
                  std::make_pair(SaveMode::Own, std::string("family")),
              "save_mode over pre_standard.save's mode, its tag kept");
    }
    {
        // pre_standard's keys are read there only: the same keys at the top or in a form layer are not read.
        const std::optional<Manifest> top = parse_manifest(one_form("abc", R"(,"layers":[{"name":"l","tunables":{"A.b":1}}],"save":{"mode":"own"})"));
        check(top && top->layers.size() == 1u && top->layers[0].tunables.empty() && top->save_mode == SaveMode::Shared,
              "old keys outside pre_standard are not read (L220 names them)");
        const std::optional<Manifest> lone = parse_manifest(one_form("abc", R"(,"layers":[],"pre_standard":{"layers":{"gone":{"tunables":{"A.b":1}}}})"));
        check(lone && lone->layers.empty(), "a pre_standard layer the form does not list is not read");
    }
    {
        // Power-ups from data: the game's forms by name, whole numbers.
        const auto forms = [](const char* row) { return parse_manifest(old_layer(std::string(R"("forms":[)") + row + "]")); };
        const std::optional<Manifest> gold =
            forms(R"({"name":"gold","acts_like":"fire","looks_like":"fire","color_frame":2,"frames":600,"music":"BGM_FIRE_A"})");
        check(gold && gold->layers[0].forms.size() == 1u && gold->layers[0].forms[0].acts_like == 2 && gold->layers[0].forms[0].color_frame == 2 &&
                  gold->layers[0].forms[0].frames == 600 && !gold->layers[0].old_scripts,
              "forms: a power-up from data");
        check(forms(R"({"name":"plain"})") && forms(R"({"name":"plain"})")->layers[0].forms[0].acts_like == 0, "forms: normal unless it says");
        check(!forms(R"({"acts_like":"fire"})"), "forms: a name");
        check(!forms(R"({"name":"x","acts_like":"lava"})"), "forms: only the game's forms");
        check(!forms(R"({"name":"x","frames":1.5})"), "forms: whole frames");
        const std::optional<Manifest> scripted = forms(R"({"name":"x","script":"gold"})");
        check(scripted && scripted->layers[0].old_scripts, "forms: a script is the removed interpreter's: marked, the mod refused (mods.cpp)");
    }
    {
        // A player number past a float's range is held as infinite (the start names it and sets nothing), not cast.
        const std::optional<Manifest> huge =
            parse_manifest(old_layer(R"("player_constants":{"mario":{"mJumpHeight":1e300},"luigi":{"mJumpHeight":-1e300}})"));
        check(huge && huge->layers.size() == 1u && huge->layers[0].player_constants.size() == 2u &&
                  std::isinf(huge->layers[0].player_constants[0].value) && huge->layers[0].player_constants[0].value > 0.0f &&
                  std::isinf(huge->layers[0].player_constants[1].value) && huge->layers[0].player_constants[1].value < 0.0f,
              "a player number past a float's range is infinite");
    }
    {
        // The page's metadata: the icon and pictures stay inside the mod, at most kMaxPictures of them.
        std::string more = R"(,"layers":[],"icon":"../icon.png","pictures":["p/1.png","../2.png","/abs.png","C:/x.png","",3)";
        for (int i = 0; i < 20; ++i) more += ",\"many/" + std::to_string(i) + ".png\"";
        more += "]";
        const std::optional<Manifest> pictured = parse_manifest(one_form("abc", more));
        check(pictured && pictured->icon.empty(), "an icon outside the mod is dropped");
        check(pictured && pictured->pictures.size() == kMaxPictures && pictured->pictures[0] == "p/1.png" &&
                  pictured->pictures[1] == "many/0.png",
              "pictures: inside the mod only, the first kMaxPictures");
    }
    {
        // Achievements (pre_standard): each id once, a name needed; an event with its name and value, or none.
        const std::optional<Manifest> earned = parse_manifest(old_top(
            R"("achievements":[)"
            R"({"id":"first","name":{"default":"First","fr":"Premier"},"description":"Win a star","when":{"event":"star_get","name":"EggStarGalaxy","value":1}},)"
            R"({"id":"first","name":"Again"},{"id":"Bad Id","name":"x"},{"id":"nameless"},)"
            R"({"id":"secret","name":"Secret","hidden":true}])"));
        check(earned && earned->achievements.size() == 2u, "achievements: two of five kept");
        if (earned && earned->achievements.size() == 2u) {
            const Achievement& first = earned->achievements[0];
            check(first.id == "first" && first.name.in("fr") == "Premier" && first.description.fallback == "Win a star" &&
                      first.event == "star_get" && first.event_name == "EggStarGalaxy" && first.has_value && first.event_value == 1 && !first.hidden,
                  "an achievement's name, description and event");
            check(earned->achievements[1].hidden && earned->achievements[1].event.empty(), "a hidden one code unlocks");
        }
    }

    if (m.layers.size() == 7u) {
        Situation s;
        s.region = "RMGE01";
        s.version = "E";
        s.language = "UsEnglish";
        s.platform = "windows-x64";
        s.options["lives"] = "off";
        s.options["hard"] = "off";
        check(layer_used(m.layers[0], s), "no conditions: always");
        check(!layer_used(m.layers[1], s), "an option not chosen");
        s.options["lives"] = "one";
        check(layer_used(m.layers[1], s), "an option chosen");
        check(!layer_used(m.layers[2], s), "another region");
        s.region = "RMGJ01";
        s.language = "JpJapanese";
        check(layer_used(m.layers[2], s), "every condition holds");
        s.platform = "linux-x64";
        check(!layer_used(m.layers[2], s), "another device");
        check(!layer_used(m.layers[3], s), "a condition this game doesn't know: not used");
        check(!layer_used(m.layers[4], s), "code: true while the code does not run");
        s.code = true;
        check(!layer_used(m.layers[4], s), "code: true while it runs, not chosen by its code");
        s.code_layers = {"other"};
        check(!layer_used(m.layers[4], s), "code: true, its code chose another layer");
        s.code_layers = {"other", "coded"};
        check(layer_used(m.layers[4], s), "code: true, chosen by its code while it runs");
        s.code = false;
        check(!layer_used(m.layers[4], s), "code: true, chosen once, while its code does not run here");
        s.code = true;
        check(layer_name(m.layers[4]) == "coded", "a layer's name is its folder under layers/");
        check(!layer_used(m.layers[5], s), "a toggle off");
        s.options["hard"] = "on";
        check(layer_used(m.layers[5], s), "a toggle on");
        s.language = "UsEnglish";
        s.platform = "windows-x64";
        check(!layer_used(m.layers[6], s), "the old when: a mod not on");
        s.mods = {"base-mod"};
        check(layer_used(m.layers[6], s), "the old when and the form's both hold; an operating system's name holds for its machines");
        s.platform = "windows-arm64";
        check(layer_used(m.layers[6], s), "every machine of it");
        s.platform = "windowsx";
        check(!layer_used(m.layers[6], s), "a name it only starts with is not it");
    }

    // luma.md 6: code/<platform>/mod.<ending>, by `code.platforms` alone; the one route for code.
    {
        const std::string here(plugin_target());
        const auto coded_with = [](const std::string& code) { return parse_manifest(one_form("abc", R"(,"layers":[],)" + code)); };
        const std::optional<Manifest> coded =
            coded_with(R"("code":{"platforms":[")" + here + R"(","linux-arm64"],"libraries":{"linux-arm64":["libphysics.so"]}})");
        check(coded && coded->plugins.size() == 1u, "code: one entry library per platform");
        if (coded && coded->plugins.size() == 1u) {
            check(coded->plugins[0].binaries.at(here) == code_entry(here) &&
                      coded->plugins[0].binaries.at("linux-arm64") == "code/linux-arm64/mod.so",
                  "code: each platform's entry library by its path");
            check(coded->code_libraries.at("linux-arm64") == std::vector<std::string>{"libphysics.so"}, "code: extra libraries in order");
            check(manifest_sets_game(*coded), "code for this device sets the game");
        }
        check(code_entry("windows-x64") == "code/windows-x64/mod.dll" && code_entry("macos-arm64") == "code/macos-arm64/mod.dylib" &&
                  code_entry("ios-arm64") == "code/ios-arm64/mod.dylib" && code_entry("android-x64") == "code/android-x64/mod.so" &&
                  code_entry("windows").empty(),
              "code_entry: the format's endings; none for an unknown platform");
        check(!coded_with(R"("code":{"platforms":["somewhere-else"]})"), "code: a platform the format does not name: not read");
        const std::optional<Manifest> other =
            coded_with(R"("code":{"platforms":[")" + std::string(here == "linux-arm64" ? "linux-x64" : "linux-arm64") + R"("]})");
        check(other && other->plugins.size() == 1u && other->plugins[0].binaries.count(here) == 0u,
              "code for another device only: read, no entry here (L507 says so)");
        const std::optional<Manifest> old = coded_with(R"("plugins":[{"api":3,"binaries":{")" + here + R"(":"a.dll"}}])");
        check(old && old->plugins.empty(), "the old \"plugins\" route is gone: nothing read from it");
        for (const char* bad : {R"("code":[])", R"("code":{"platforms":["linux-x64","linux-x64"]})",
                                R"("code":{"platforms":["linux-x64"],"libraries":{"linux-arm64":["a.so"]}})",
                                R"("code":{"platforms":["linux-x64"],"libraries":{"linux-x64":["sub/a.so"]}})",
                                R"("code":{"platforms":["linux-x64"],"libraries":{"linux-x64":[".."]}})",
                                R"("code":{"platforms":["linux-x64"],"libraries":{"linux-x64":["mod.so"]}})"}) {
            check(!coded_with(bad), (std::string("code not read: ") + bad).c_str());
        }
    }

    // The removed interpreter's rows (pre_standard "objects", "scripts", a class's "script"): nothing read, the layer
    // marked, and the mod refused with its reason (mods.cpp); never read as if they would run.
    {
        const std::optional<Manifest> objects = parse_manifest(old_layer(
            R"("objects":[{"name":"GlideBlock","script":"blocks/glide","archive":"Kinopio","kind":"map"}])"));
        check(objects && objects->layers.size() == 1u && objects->layers[0].old_scripts, "objects with scripts: marked");
        const std::optional<Manifest> wide = parse_manifest(old_layer(R"("scripts":["main","rules/coins"])"));
        check(wide && wide->layers.size() == 1u && wide->layers[0].old_scripts, "mod-wide scripts: marked");
        const std::optional<Manifest> on_class =
            parse_manifest(old_layer(R"("object_classes":[{"name":"Kuribo","script":"walk"},{"name":"Big","like":"Kuribo"}])"));
        check(on_class && on_class->layers.size() == 1u && on_class->layers[0].old_scripts && on_class->layers[0].object_classes.size() == 1u &&
                  on_class->layers[0].object_classes[0].like == "Kuribo",
              "a class's script: marked; a class made like another still read");
        const std::optional<Manifest> no_script = parse_manifest(old_layer(R"("object_classes":[{"name":"Big","like":"Kuribo"}])"));
        check(no_script && !no_script->layers.empty() && !no_script->layers[0].old_scripts, "no script: not marked");
        check(!parse_manifest(old_layer(R"("object_classes":[{"name":"Big"}])")), "a class row without like: refused");
    }

    const std::optional<Manifest> newer = parse_manifest(R"({"format":"2.0","id":"later","everything":"different"})");
    check(newer && newer->format == 2u && newer->id == "later" && newer->name.fallback.empty(),
          "a newer format reads its format and id only (L205 refuses it), never called damaged");
    const std::optional<Manifest> minor = parse_manifest(R"({"format":"1.7","id":"later","name":"x"})");
    check(minor && minor->format_minor == 7u && minor->name.fallback.empty(), "a newer minor too");

    for (const char* bad : {"", "{", "[]", "not json", R"({"format":"1.0"})", R"({"format":1,"id":"abc"})", R"({"format":"1","id":"abc"})",
                            R"({"format":"01.0","id":"abc"})", R"({"format":"1.0x","id":"abc"})", R"({"format":"1.0","id":"abc","layers":[{"name":"../up"}]})",
                            R"({"format":"1.0","id":"abc","layers":[{"name":"a/b"}]})", R"({"format":"1.0","id":"abc","layers":[{"name":"C:"}]})",
                            R"({"format":"1.0","id":"abc","layers":[{"name":".. "}]})", R"({"format":"1.0","id":"abc","layers":[{"name":""}]})",
                            R"({"format":"1.0","id":"abc","layers":[],"pre_standard":{"save":{"mode":"own","tag":"../../up"}}})",
                            R"({"format":"1.0","id":"abc","layers":[]} trailing)", R"({"a":"\ud800"})", R"({"a":"unterminated)"}) {
        check(!parse_manifest(bad).has_value(), bad);
    }
    std::string deep(100000, '[');
    check(!parse_manifest(deep).has_value(), "nesting past what a manifest needs");
    check(parse_manifest(std::string("\xEF\xBB\xBF") + kGood).has_value(), "a file saved with a byte order mark");

    check(compare_versions("2.10", "2.9") > 0, "2.10 is above 2.9");
    check(compare_versions("2.1", "2.1.0") == 0, "2.1 equals 2.1.0");
    check(compare_versions("1", "1.0.1") < 0, "1 is below 1.0.1");
    // needs' ranges (the Mods page says a need outside its range as the player changes the list).
    check(version_in_range("1.2.0", ">=1.2") == 0, ">=1.2 holds 1.2.0");
    check(version_in_range("1.1.9", ">=1.2") < 0, ">=1.2 is above 1.1.9");
    check(version_in_range("2.0.0", ">=1.2 <2.0") > 0, "<2.0 is below 2.0.0");
    check(version_in_range("1.9.3", ">= 1.2, < 2") == 0, "spaced comparators and a comma");
    check(version_in_range("1.4.0", "^1.2") == 0 && version_in_range("2.0", "^1.2") > 0, "^1.2 is 1.2 up to 2");
    check(version_in_range("0.3.1", "^0.3") == 0 && version_in_range("0.4.0", "^0.3") > 0, "^0.3 is 0.3 up to 0.4");
    check(version_in_range("1.2.9", "~1.2.3") == 0 && version_in_range("1.3.0", "~1.2.3") > 0, "~1.2.3 up to 1.3");
    check(version_in_range("1.5", "1.x") == 0 && version_in_range("2.1", "1.x") > 0, "1.x is a ^1");
    check(version_in_range("3.0", "1.0 || >=3") == 0 && version_in_range("2.0", "1.0 || >=3") > 0, "alternatives");
    check(version_in_range("1.0", "1.0.0") == 0 && version_in_range("1.0.1", "=1.0.0") > 0, "an exact version");
    check(version_in_range("1.0", "") == 0 && version_in_range("1.0", "*") == 0, "no range and * hold any");
    check(version_in_range("1.0", "latest") == 0, "a range this cannot read is the validator's");
    check(version_in_range("1.2.0-beta", ">=1.2") == 0, "a prerelease tag is not compared");
    check(language_code("EuFrench") == "fr" && language_code("JpJapanese") == "ja" && language_code("?") == "en", "language codes");
    {
        // A language an installed language mod adds keys its own text by its folder name, never as English.
        const std::optional<Manifest> extra = parse_manifest(one_form("abc", R"(,"layers":[],"text":{"EuCatalan":{"name":"Català"}})"));
        check(extra && extra->name.in("en") == "N" && extra->name.in("EuCatalan") == "Català", "an added language's own key");
    }
    {
        // A permission's why per language: text.<language>.permissions.<name>, never an option's text of that name.
        const std::optional<Manifest> asked = parse_manifest(one_form(
            "abc", R"(,"layers":[],"permissions":[{"name":"net.internet","why":"Sends times.","hosts":["a.org"]}],)"
                   R"("text":{"UsFrench":{"permissions":{"net.internet":"Envoie les temps."},"options":{"net.internet":{"name":"X"}}}})"));
        check(asked && asked->permissions.size() == 1u && asked->permissions[0].why == "Sends times." &&
                  asked->permissions[0].why_text.in("fr") == "Envoie les temps." && asked->permissions[0].why_text.in("es") == "Sends times.",
              "a permission's why in the text block, the manifest's line otherwise");
    }

    // Rows (pre_standard): a dome is any number from 1 (the game checks it against the domes its data has), a number is
    // cut to its type.
    {
        const std::optional<Manifest> comets = parse_manifest(old_top(
            R"("comet_schedule":[{"dome":1,"comets":[{"galaxy":"EggStarGalaxy","coins":0}]},{"dome":17,"comets":[{"galaxy":"Other","coins":1}]}])"));
        check(comets && comets->comet_schedule.size() == 2u && comets->comet_schedule[0].dome == 1 && comets->comet_schedule[1].dome == 17 &&
                  comets->comet_schedule[1].comets.size() == 1u && comets->comet_schedule[1].comets[0].second == 1,
              "comet domes past 16 are read");
        const std::optional<Manifest> huge = parse_manifest(old_top(R"("comet_schedule":[{"dome":1e300,"comets":[{"galaxy":"G","coins":0}]}])"));
        check(huge && huge->comet_schedule.size() == 1u && huge->comet_schedule[0].dome == std::numeric_limits<int>::max(),
              "a dome past the int range stops at its end");
        check(!parse_manifest(old_top(R"("comet_schedule":[{"dome":0,"comets":[{"galaxy":"G","coins":0}]}])")).has_value(), "dome 0 is refused");
        check(!parse_manifest(old_top(R"("comet_schedule":[{"dome":-5,"comets":[{"galaxy":"G","coins":0}]}])")).has_value(), "a negative dome is refused");
        check(!parse_manifest(old_top(R"("comet_schedule":[{"dome":2,"comets":[]}])")).has_value(), "a dome with no comets is refused");
    }
    {
        check(parse_manifest(old_top(R"("galaxies":[{"name":"G","stars_to_open":255,"dome":255}])")).has_value(), "stars and dome up to a byte");
        check(!parse_manifest(old_top(R"("galaxies":[{"name":"G","stars_to_open":256}])")).has_value(), "stars past a byte are refused");
        check(!parse_manifest(old_top(R"("galaxies":[{"name":"G","dome":256}])")).has_value(), "a galaxy's dome past a byte is refused");
        check(!parse_manifest(old_top(R"("galaxies":[{"name":"G","dome":-1}])")).has_value(), "a negative dome is refused");
        check(!parse_manifest(old_top(R"("galaxies":[{"name":"G","stars_to_open":1e300}])")).has_value(), "a number past the int range is refused, not cast");
    }
    {
        // A file's tuning numbers (pre_standard): a number, a bool, or an option's choice; a key without a file, or
        // another kind of value, refuses the file.
        const std::optional<Manifest> tuned =
            parse_manifest(old_layer(R"("tunables":{"Kuribo.cWalkSpeed":2.5,"Kuribo.cIsSmall":true,"Koopa.cHp":{"option":"hp"}})"));
        check(tuned && tuned->layers.size() == 1u && tuned->layers[0].tunables.size() == 3u, "tunables read");
        if (tuned && tuned->layers.size() == 1u && tuned->layers[0].tunables.size() == 3u) {
            const std::vector<Tunable>& rows = tuned->layers[0].tunables;
            const auto find = [&](const char* key) -> const Tunable* {
                for (const Tunable& row : rows) {
                    if (row.key == key) return &row;
                }
                return nullptr;
            };
            const Tunable* walk = find("Kuribo.cWalkSpeed");
            const Tunable* small = find("Kuribo.cIsSmall");
            const Tunable* hp = find("Koopa.cHp");
            check(walk != nullptr && walk->value == 2.5 && walk->option.empty(), "a number");
            check(small != nullptr && small->value == 1.0, "a bool is 1 or 0");
            check(hp != nullptr && hp->option == "hp", "an option's choice");
        }
        check(!parse_manifest(old_layer(R"("tunables":{"cWalkSpeed":2.0})")).has_value(), "a key without its file is refused");
        check(!parse_manifest(old_layer(R"("tunables":{"Kuribo.cWalkSpeed":"fast"})")).has_value(), "text is refused");
        check(!parse_manifest(old_layer(R"("tunables":[1,2])")).has_value(), "tunables as a list is refused");
        const std::optional<Manifest> listed = parse_manifest(old_layer(R"("tunables":{"Kuribo.cSteps":[4,null,9]})"));
        check(listed && listed->layers.size() == 1u && listed->layers[0].tunables.size() == 2u &&
              listed->layers[0].tunables[0].key == "Kuribo.cSteps[0]" && listed->layers[0].tunables[0].value == 4.0 &&
              listed->layers[0].tunables[1].key == "Kuribo.cSteps[2]" && listed->layers[0].tunables[1].value == 9.0,
              "a list sets its places, a null keeps one");
        check(!parse_manifest(old_layer(R"("tunables":{"Kuribo.cSteps":[4,"x"]})")).has_value(), "text in a list is refused");
        // Player animations: name and file, a rate over 0 up to 100, whole blend frames up to 600.
        const std::optional<Manifest> moves = parse_manifest(old_layer(
            R"("player_animations":[{"name":"GoldSpin","file":"GoldSpin","rate":0.5,"blend_frames":4},{"name":"Jump","file":"MyJump"}])"));
        check(moves && moves->layers.size() == 1u && moves->layers[0].player_animations.size() == 2u &&
              moves->layers[0].player_animations[0].name == "GoldSpin" && moves->layers[0].player_animations[0].rate == 0.5 &&
              moves->layers[0].player_animations[0].blend_frames == 4 && moves->layers[0].player_animations[1].file == "MyJump" &&
              moves->layers[0].player_animations[1].rate == 1.0 && moves->layers[0].player_animations[1].blend_frames == 0,
              "player animations read");
        for (const char* bad : {R"("player_animations":[{"name":"A"}])", R"("player_animations":[{"name":"A","file":"B","rate":0}])",
                                R"("player_animations":[{"name":"A","file":"B","rate":"fast"}])", R"("player_animations":[{"name":"A","file":"B","blend_frames":2.5}])",
                                R"("player_animations":[{"name":"A","file":"B","blend_frames":601}])", R"("player_animations":{"name":"A"})"}) {
            check(!parse_manifest(old_layer(bad)).has_value(), bad);
        }
    }
    {
        // A number option is a range (min, max, step), however many values it holds; nothing lists them.
        const std::optional<Manifest> ranged = parse_manifest(one_form("abc", std::string(R"(,"layers":[],"options":[)") +
            R"({"key":"r1","kind":"number","name":"R","default":1,"min":1,"max":5,"step":1},)" +
            R"({"key":"r2","kind":"number","name":"R","default":1e300,"min":1e300,"max":1e300,"step":1},)" +
            R"({"key":"r3","kind":"number","name":"R","default":1,"min":5,"max":1,"step":1},)" +
            R"({"key":"r4","kind":"number","name":"R","default":0.5,"min":0,"max":1,"step":0.25},)" +
            R"({"key":"port","kind":"number","name":"Port","default":16834,"min":1,"max":65535,"step":1},)" +
            R"({"key":"r6","kind":"number","name":"R","default":7.5,"min":0,"max":1e12,"step":0.5},)" +
            R"({"key":"r7","kind":"number","name":"R","default":0.3,"min":0.1,"max":0.9,"step":0.2}])"));
        check(ranged && ranged->options.size() == 6u, "number options read; one with min above max has no values and is not");
        if (ranged && ranged->options.size() == 6u) {
            const Option& r1 = ranged->options[0];
            check(r1.choices.empty() && r1.min == 1.0 && r1.max == 5.0 && r1.step == 1.0 && r1.fallback == "1", "1 to 5: a range, no choices");
            check(ranged->options[1].fallback == "1e+300" && galaxy::luma::number_stepped(ranged->options[1], "1e+300", 5.0) == "1e+300",
                  "a range of one huge number has one value");
            const Option& r4 = ranged->options[2];
            check(r4.fallback == "0.5" && galaxy::luma::number_stepped(r4, "0.5", -1.0) == "0.25" &&
                      galaxy::luma::number_stepped(r4, "0.5", 9.0) == "1",
                  "fractional steps, kept within the range");
            const Option& port = ranged->options[3];
            check(port.id == "port" && port.choices.empty() && port.fallback == "16834", "a range of 65535 values is kept, default 16834");
            check(galaxy::luma::number_value(port, "16834") == std::optional<std::string>("16834") &&
                      galaxy::luma::number_value(port, "65535") == std::optional<std::string>("65535") &&
                      galaxy::luma::number_value(port, "1") == std::optional<std::string>("1"),
                  "the port's values read back");
            check(!galaxy::luma::number_value(port, "0") && !galaxy::luma::number_value(port, "65536") &&
                      !galaxy::luma::number_value(port, "80.5") && !galaxy::luma::number_value(port, " 80") &&
                      !galaxy::luma::number_value(port, "0x50") && !galaxy::luma::number_value(port, "inf") &&
                      !galaxy::luma::number_value(port, "nan") && !galaxy::luma::number_value(port, "") &&
                      !galaxy::luma::number_value(port, "-") && !galaxy::luma::number_value(port, "+80"),
                  "outside the range, off the steps or not a decimal: not a value");
            check(galaxy::luma::number_stepped(port, "16834", 10000.0) == "26834" && galaxy::luma::number_stepped(port, "65530", 100.0) == "65535" &&
                      galaxy::luma::number_stepped(port, "70000", 1.0) == "16835",
                  "steps from the value, kept within the range; from the default when the text is no value");
            const Option& r6 = ranged->options[4];
            check(r6.fallback == "7.5" && galaxy::luma::number_value(r6, "999999999999.5") == std::optional<std::string>("999999999999.5") &&
                      galaxy::luma::number_stepped(r6, "999999999999.5", 1000.0) == "1000000000000",
                  "two thousand billion values: kept as a range, the text exact");
            const Option& r7 = ranged->options[5];
            check(r7.fallback == "0.3" && galaxy::luma::number_stepped(r7, "0.3", 1.0) == "0.5" && galaxy::luma::number_value(r7, "0.7") == std::optional<std::string>("0.7"),
                  "decimal steps written as a person writes them");
        }
        check(galaxy::luma::number_text(16834.0) == "16834" && galaxy::luma::number_text(0.1) == "0.1" && galaxy::luma::number_text(-0.0) == "0" &&
                  galaxy::luma::number_text(1234567.0) == "1234567" && galaxy::luma::number_text(20000.0) == "20000" && galaxy::luma::number_text(1e300) == "1e+300",
              "numbers as the shortest decimal that reads back");
    }
    {
        // The manifest file is read only when it is a sensible size; with no "layers", layers/base when it is there.
        const std::filesystem::path folder = galaxy::test_temp_path("nebula_luma_test_manifest");
        std::error_code error;
        std::filesystem::remove_all(folder, error);
        std::filesystem::create_directories(folder, error);
        {
            std::ofstream out(folder / "luma.json", std::ios::binary);
            out << one_form("abc", "");
        }
        const std::optional<Manifest> small = read_manifest(folder);
        check(small.has_value() && small->layers.empty(), "a small luma.json is read; no layers without layers/base");
        std::filesystem::create_directories(folder / "layers" / "base", error);
        const std::optional<Manifest> based = read_manifest(folder);
        check(based && based->layers.size() == 1u && based->layers[0].path == "layers/base", "no \"layers\": layers/base");
        {
            std::ofstream out(folder / "luma.json", std::ios::binary | std::ios::trunc);
            out << R"({"format":"1.0","id":"abc","name":"b","version":"1.0.0","game":{"id":"RMG"},"summary":")";
            const std::string filler(17u << 20u, 'x');
            out << filler << R"("})";
        }
        check(!read_manifest(folder).has_value(), "a luma.json past 16 MB is not read");
        std::filesystem::remove_all(folder, error);
    }

    {
        // A message's words (pre_standard text rows): "like" names the game message whose talk a new line takes; it is
        // not a language.
        const std::optional<Manifest> talk = parse_manifest(old_top(
            R"("text":{"MyNpc_001":{"default":"Hi [player]!","fr":"Salut [player] !","like":"AstroGalaxy_Tico034"},"GalaxyName_X":"X"})"));
        check(talk.has_value(), "text with like reads");
        if (talk) {
            check(talk->text.size() == 2u, "two lines");
            check(talk->text_like.size() == 1u && talk->text_like.at("MyNpc_001") == "AstroGalaxy_Tico034", "like read");
            check(talk->text.at("MyNpc_001").languages.size() == 1u && talk->text.at("MyNpc_001").in("fr") == "Salut [player] !", "like is not a language");
            check(talk->text.at("MyNpc_001").in("de") == "Hi [player]!", "the default");
        }
    }
    {
        // Mod text as the game's message text: the game's tags in brackets, as its own messages hold them.
        const auto encoded = [](const char* utf8) {
            std::u16string out(nebula_text::encode(utf8, nullptr, 0), u'\0');
            std::u16string buffer(out.size() + 1u, u'\0');
            nebula_text::encode(utf8, buffer.data(), static_cast<uint32_t>(buffer.size()));
            out.assign(buffer.data(), out.size());
            return out;
        };
        // A tag: 0x1A, length and group (length in the low byte), tag number, parameters.
        check(encoded("A[wait 30]B") == std::u16string({u'A', 0x1A, 8 | (1 << 8), 0, 30, u'B'}), "wait");
        check(encoded("[page]") == std::u16string({0x1A, 6 | (1 << 8), 1}), "page");
        check(encoded("[color 1]x[color 0]") == std::u16string({0x1A, 8 | (255 << 8), 0, 0x100, u'x', 0x1A, 8 | (255 << 8), 0, 0}),
              "colour in the parameter's high byte, as the game's 2359 colour tags");
        check(encoded("[player]") == std::u16string({0x1A, 8 | (5 << 8), 0, 0}), "the player's name");
        check(encoded("[icon 7][LARGE]") == std::u16string({0x1A, 6 | (3 << 8), 7, 0x1A, 6 | (4 << 8), 2}), "icon and size, any case");
        check(encoded("[sound SE_A]") == std::u16string({0x1A, 14 | (2 << 8), 0, u'S', u'E', u'_', u'A'}), "a sound by name");
        check(encoded("[tag 6 5 0 0x1 2]") == std::u16string({0x1A, 12 | (6 << 8), 5, 0, 1, 2}), "any tag");
        check(encoded("[[a] [nope 1] [wait] [wait x] [color 256]") == u"[a] [nope 1] [wait] [wait x] [color 256]", "anything else stays as written");
        check(encoded("[wait 1") == u"[wait 1", "an unclosed bracket stays");
        check(encoded("\xC3\xA9\xF0\x9F\x98\x80") == std::u16string({0xE9, 0xD83D, 0xDE00}), "UTF-8 to UTF-16");
        // The game's one set of UTF-8 rules (nebula_utf8.h, P-320): each bad form is U+FFFD, the byte after it read anew.
        check(encoded("\x80" "A") == std::u16string({0xFFFD, u'A'}), "a stray continuation byte");
        check(encoded("\xE3" "A[page]") == std::u16string({0xFFFD, u'A', 0x1A, 6 | (1 << 8), 1}),
              "a sequence cut short by a byte that does not continue it");
        check(encoded("x\xE3\x81") == std::u16string({u'x', 0xFFFD}), "a sequence cut short by the end");
        check(encoded("\xC0\x80" "\xE0\x80\xAF") == std::u16string({0xFFFD, 0xFFFD}), "longer forms than the code needs");
        check(encoded("\xED\xA0\x80" "\xF4\x90\x80\x80") == std::u16string({0xFFFD, 0xFFFD}),
              "a surrogate's own code and a code past Unicode");
        char16_t small[4];
        check(nebula_text::encode("abcdef", small, 4) == 6u && small[2] == u'c' && small[3] == 0, "cut to its room, with its 0");
    }

    {
        // Dev Mode's manifest reload: luma.json compared by top-level key.
        const char* before = R"({"format":"1.0","id":"dev-mod","name":"A","options":[{"id":"o","kind":"toggle"}],"permissions":[{"name":"net"}],"code":{"platforms":{"windows-x64":true}}})";
        const auto same = changed_keys(before, R"({ "code": {"platforms": {"windows-x64": true}}, "permissions": [{"name": "net"}],
            "options": [{"kind": "toggle", "id": "o"}], "name": "A", "id": "dev-mod", "format": "1.0" })");
        check(same && same->empty(), "changed_keys: spacing and an object's key order do not count");
        const auto live = changed_keys(before, R"({"format":"1.0","id":"dev-mod","name":"B","options":[{"id":"o","kind":"toggle"},{"id":"p","kind":"toggle"}],"permissions":[{"name":"net"}],"code":{"platforms":{"windows-x64":true}}})");
        check(live && *live == std::vector<std::string>{"name", "options"}, "changed_keys: a new name and an added option");
        const auto restart = changed_keys(before, R"({"format":"1.0","id":"dev-mod","name":"A","options":[{"id":"o","kind":"toggle"}],"permissions":[],"needs":[{"id":"other-mod","version":"^1"}]})");
        check(restart && *restart == std::vector<std::string>{"permissions", "needs", "code"},
              "changed_keys: changed and added keys in the new order, then the removed");
        check(!changed_keys(before, "[]") && !changed_keys("{", before), "changed_keys: not an object, nothing");
        check(!key_needs_restart("name") && !key_needs_restart("options") && !key_needs_restart("text") &&
                  key_needs_restart("permissions") && key_needs_restart("needs") && key_needs_restart("code") &&
                  key_needs_restart("layers") && key_needs_restart("pre_standard"),
              "key_needs_restart: words and choices live; permissions, needs, code, layers and the rest at a restart");
    }

    // A key option's defaults by device (format 1.1): a keyboard key, a chord, both, and the older single control.
    {
        const auto keyed = parse_manifest(one_form("keys", R"(,"layers":[],"options":[)"
                                                       R"({"key":"cam","kind":"key","name":"Cam","default":{"keyboard":"key:f5","pad":"minus+plus"}},)"
                                                       R"({"key":"up","kind":"key","name":"Up","default":"key:space"},)"
                                                       R"({"key":"zoom","kind":"key","name":"Zoom","default":"c+z"},)"
                                                       R"({"key":"pad","kind":"key","name":"Pad","default":{"pad":"one"}},)"
                                                       R"({"key":"jump","kind":"key","name":"Jump","default":"a"}])"));
        check(keyed && keyed->keys.size() == 5u, "five key options");
        if (keyed && keyed->keys.size() == 5u) {
            check(keyed->keys[0].keyboard == "key:f5" && keyed->keys[0].pad == "minus+plus" && keyed->keys[0].fallback == "key:f5",
                  "an object default: each device's, the keyboard's read as the option");
            check(keyed->keys[1].keyboard == "key:space" && keyed->keys[1].pad.empty(), "key: is the keyboard's");
            check(keyed->keys[2].keyboard.empty() && keyed->keys[2].pad == "c+z", "a chord is every device's");
            check(keyed->keys[3].keyboard.empty() && keyed->keys[3].pad == "one" && keyed->keys[3].fallback == "one",
                  "an object with the pad's only");
            check(keyed->keys[4].pad == "a" && keyed->keys[4].fallback == "a", "a 1.0 game control reads as before");
        }
    }

    // Format 1.1 is read whole: its name, layers and save_mode, the banner, the description (a file or the text) and
    // captioned pictures. Before, the reader took a 1.1 luma.json as a newer format and read its format and id only.
    {
        const std::string head = R"({"format":"1.1","id":"rich","name":"Rich","version":"1.0.0","summary":"S","authors":["A"],)"
                                 R"("game":{"id":"RMG"},"layers":[{"name":"base"}],"save_mode":"own","banner":"media/banner.webp",)"
                                 R"("pictures":["media/a.png",{"path":"media/b.webp","caption":"The dome at dusk"}],)";
        const auto rich = parse_manifest(head + R"("description":"media/about.md","text":{"EuFrench":{"description":"media/fr.md"}}})");
        check(rich && rich->format_minor == 1u && rich->name.fallback == "Rich" && rich->layers.size() == 1u &&
                  rich->save_mode == SaveMode::Own,
              "a 1.1 luma.json is read whole: name, layers, save_mode");
        check(rich && rich->banner == "media/banner.webp", "1.1: the banner");
        const auto card = parse_manifest(head + R"("credits":[{"name":"Ana","role":"Art"},{"role":"none"},{"name":"Bo","role":"Code"}],)"
                                                R"("categories":["Gameplay","Quality of Life"],"tags":["speedrun","hard"],)"
                                                R"("links":{"home":"https://h.example","source":"https://s.example","issues":"https://i.example"},)"
                                                R"("nebula":">=2.0.0 <3.0.0"})");
        check(card && card->credits.size() == 2u && card->credits[0].name == "Ana" && card->credits[0].role == "Art" &&
                  card->credits[1].name == "Bo" && card->credits[1].role == "Code",
              "1.1: credits, each a name and a role (one with no name is none)");
        check(card && card->categories == std::vector<std::string>{"Gameplay", "Quality of Life"} &&
                  card->tags == std::vector<std::string>{"speedrun", "hard"},
              "1.1: categories and tags");
        check(card && card->homepage == "https://h.example" && card->source == "https://s.example" && card->issues == "https://i.example" &&
                  card->nebula == ">=2.0.0 <3.0.0",
              "links home, source and issues, and the nebula range");
        check(rich && rich->pictures == std::vector<std::string>{"media/a.png", "media/b.webp"} &&
                  rich->captions == std::vector<std::string>{"", "The dome at dusk"},
              "1.1: a picture as a path or {path, caption}");
        check(rich && rich->about_file == "media/about.md" && rich->about.in("fr") == "media/fr.md",
              "1.1: a description file, and each language's");
        const auto inline_text = parse_manifest(head + R"("description":"# Rich\n\nHand-painted **4K**."})");
        check(inline_text && inline_text->about_file.empty() && inline_text->about.fallback == "# Rich\n\nHand-painted **4K**.",
              "1.1: a description written in luma.json is its text");
        const auto outside = parse_manifest(head + R"("description":"media/../../x.md"})");
        check(outside && outside->about_file.empty(), "1.1: a description path leaving the package is no file");
        const auto old = parse_manifest(one_form("old", R"(,"layers":[],"banner":"media/b.png","description":"Old")"));
        check(old && old->banner.empty() && old->about.fallback.empty() && old->description.fallback == "S",
              "1.0: banner and description are not read (description was the summary's old name, L220)");
        check(!is_about_file("media/a.md\nx") && !is_about_file("about.md") && is_about_file("media/docs/about.md"),
              "is_about_file: media/*.md on one line");
    }

    // A mod's id this session: a luma.json id, or a modpack member's "<pack id>+<member id>", each part an id.
    check(valid_session_mod_id("abc") && valid_session_mod_id("qa.showcase+qa.showcase.hud"), "session ids: an id, a member's");
    for (const char* bad : {"ab", "abc+", "+abc", "abc+de", "abc+def+ghi", "abc+DEF", "a/b+abc", "con+abc"}) {
        check(!valid_session_mod_id(bad), bad);
    }

    // A modpack's values for its members' options (pack.json "options"): read by member, each kind's value as the
    // member's form writes a default, and taken as the member's defaults where its option takes them.
    {
        const std::optional<PackManifest> pack = parse_pack_manifest(
            R"({"format":"1.0","id":"test-pack","name":"P","version":"1.0.0","mods":[{"id":"abc","version":"1.0.0"},{"id":"other","version":"1.0.0"}],)"
            R"("options":{"abc":{"lives":"off","hard":false,"label":"Pack","jump":"key:j","steps":0.75,"nope":"x"},"ghost":{"a":"b"}}})");
        check(pack && pack->members.size() == 2u && pack->members[1].options.empty(), "pack options: only the members it names");
        if (pack && pack->members.size() == 2u) {
            const std::vector<std::pair<std::string, std::string>> want = {
                {"lives", "off"}, {"hard", "off"}, {"label", "Pack"}, {"jump", "key:j"}, {"steps", "0.75"}, {"nope", "x"}};
            check(pack->members[0].options == want, "pack options: each value as a default is written");
            std::optional<Manifest> member = parse_manifest(one_form("abc", std::string(R"(,"layers":[],"options":[)") +
                R"({"key":"lives","kind":"choice","name":"L","default":"one","values":["off","one"]},)" +
                R"({"key":"hard","kind":"toggle","name":"H","default":true},)" +
                R"({"key":"label","kind":"text","name":"T","default":"x","max_length":8},)" +
                R"({"key":"jump","kind":"key","name":"J","default":"a"},)" +
                R"({"key":"steps","kind":"number","name":"S","default":0.5,"min":0,"max":1,"step":0.25}])"));
            check(member.has_value() && member->options.size() == 5u && member->keys.size() == 1u, "pack options: the member read");
            if (member && member->options.size() == 5u && member->keys.size() == 1u) {
                apply_pack_options(*member, pack->members[0].options);
                check(member->options[0].fallback == "off" && member->options[1].fallback == "off" && member->options[2].fallback == "Pack" &&
                          member->options[4].fallback == "0.75",
                      "pack options: a choice, a toggle, a text and a number start at the pack's values");
                check(member->options[3].fallback == "key:j" && member->keys[0].keyboard == "key:j" && member->keys[0].pad == "a" &&
                          member->keys[0].fallback == "key:j",
                      "pack options: a key's keyboard default set, its pad default kept");
                apply_pack_options(*member, {{"lives", "two"}, {"hard", "maybe"}, {"label", "far too long"}, {"steps", "0.3"},
                                             {"label", std::string("a\nb")}, {"steps", "2"}});
                check(member->options[0].fallback == "off" && member->options[1].fallback == "off" && member->options[2].fallback == "Pack" &&
                          member->options[4].fallback == "0.75",
                      "pack options: a value its option does not take leaves the default");
            }
        }
    }

    check_option_values();
    check_format_1_2();
    check_color_wheel();

    if (failed == 0) std::puts("luma: all passed");
    return failed == 0 ? 0 : 1;
}
