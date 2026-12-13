#include "galaxy/portable.h"
#include "galaxy/runtime_settings.h"
#include "galaxy/atomic_file.h"
#include "galaxy/benchmark.h"
#include "galaxy/input_bindings.h"
#include "galaxy/input/mod_actions.h"
#include "galaxy/launch_args.h"
#include "galaxy/platform_paths.h"
#include "galaxy/c_locale_number.h"
#include "galaxy/wiimote_link.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cctype>
#include <clocale>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iomanip>
#include <limits>
#include <locale>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>

#if defined(_WIN32)
#include "galaxy/windows_api.h"
#pragma comment(lib, "Shell32.lib")
#endif

namespace galaxy {

namespace {

RuntimeSettings s_settings{};
std::uint64_t s_input_mode_generation = 1u;
std::shared_mutex s_settings_lock;

RuntimeSettings sanitize_settings(RuntimeSettings settings) {
    switch (settings.input_mode) {
    case RuntimeInputMode::Auto:
    case RuntimeInputMode::KeyboardMouse:
    case RuntimeInputMode::Controller:
    case RuntimeInputMode::RealWiimote:
    case RuntimeInputMode::Phone:
    case RuntimeInputMode::WiimoteMotion:
        break;
    default:
        settings.input_mode = RuntimeInputMode::KeyboardMouse;
        break;
    }
    settings.menu_text_size = settings.menu_text_size == 0u ? 0u : std::clamp(settings.menu_text_size, 70u, 200u);
    const auto sanitize_gain = [](float gain) {
        return std::isfinite(gain) ? std::clamp(gain, 0.0f, 4.0f) : 1.0f;
    };
    settings.audio.master = sanitize_gain(settings.audio.master);
    settings.audio.music = sanitize_gain(settings.audio.music);
    settings.audio.sfx = sanitize_gain(settings.audio.sfx);
    settings.audio.voice = sanitize_gain(settings.audio.voice);
    settings.audio.ambience = sanitize_gain(settings.audio.ambience);
    settings.audio.cutscene = sanitize_gain(settings.audio.cutscene);
    settings.audio.wiimote_speaker = std::isfinite(settings.audio.wiimote_speaker)
        ? std::clamp(settings.audio.wiimote_speaker, 0.0f, 4.0f)
        : 0.0f;
    settings.text_speed = std::clamp(settings.text_speed, 1u, 4u);
    // A name is letters only, as a language folder's; anything else is Auto.
    if (std::any_of(settings.language.begin(), settings.language.end(),
                    [](char c) { return !std::isalpha(static_cast<unsigned char>(c)); })) {
        settings.language.clear();
    }
    return settings;
}

float parse_gain(const char* value, float fallback) {
    if (galaxy::c_numeric_locale() == nullptr) {
        throw std::runtime_error("cannot create runtime settings numeric locale");
    }
    char* end = nullptr;
    errno = 0;
    const float parsed = galaxy::strtof_c(value, &end);
    if (end == value || errno == ERANGE || !std::isfinite(parsed)) {
        return fallback;
    }
    while (*end == ' ' || *end == '\t' || *end == '\r' || *end == '\n') {
        ++end;
    }
    if (*end != '\0') {
        return fallback;
    }
    return std::clamp(parsed, 0.0f, 4.0f);
}

RuntimeInputMode parse_input_mode(
    const char* value,
    RuntimeInputMode fallback) {
    std::string text(value);
    std::transform(
        text.begin(),
        text.end(),
        text.begin(),
        [](unsigned char ch) {
            return static_cast<char>(std::tolower(ch));
        });
    if (text == "auto") {
        return RuntimeInputMode::Auto;
    }
    if (text == "controller" || text == "xinput" || text == "gamepad" ||
        text == "switch" || text == "switch_pro") {
        return RuntimeInputMode::Controller;
    }
    if (text == "keyboard" || text == "keyboard_mouse" ||
        text == "keyboard-mouse" || text == "kbm" || text == "mouse") {
        return RuntimeInputMode::KeyboardMouse;
    }
    if (text == "phone") {
        return RuntimeInputMode::Phone;
    }
    if (text == "wiimote" || text == "wii_remote" || text == "wii-remote" ||
        text == "real_wiimote" || text == "real-wiimote") {
        // Without a link to a remote on this platform (wiimote_link.h) the mode is not offered: the fallback (P-087).
        return galaxy::host::wiimote_link::kBuilt ? RuntimeInputMode::RealWiimote : fallback;
    }
    if (text == "wiimote_motion" || text == "wiimote-motion") {
        return galaxy::host::wiimote_link::kBuilt ? RuntimeInputMode::WiimoteMotion : fallback;
    }
    return fallback;
}

std::string_view trim(std::string_view text) {
    const std::size_t begin = text.find_first_not_of(" \t\r\n");
    if (begin == std::string_view::npos) {
        return {};
    }
    const std::size_t end = text.find_last_not_of(" \t\r\n");
    return text.substr(begin, end - begin + 1u);
}

void apply_kv(RuntimeSettings& settings, const char* key, const char* value) {
    if (std::strcmp(key, "input_mode") == 0) {
        settings.input_mode = parse_input_mode(value, settings.input_mode);
    } else if (std::strcmp(key, "audio_master_gain") == 0) {
        settings.audio.master = parse_gain(value, settings.audio.master);
    } else if (std::strcmp(key, "audio_music_gain") == 0) {
        settings.audio.music = parse_gain(value, settings.audio.music);
    } else if (std::strcmp(key, "audio_sfx_gain") == 0) {
        settings.audio.sfx = parse_gain(value, settings.audio.sfx);
    } else if (std::strcmp(key, "audio_voice_gain") == 0) {
        settings.audio.voice = parse_gain(value, settings.audio.voice);
    } else if (std::strcmp(key, "audio_ambience_gain") == 0) {
        settings.audio.ambience = parse_gain(value, settings.audio.ambience);
    } else if (std::strcmp(key, "audio_cutscene_gain") == 0) {
        settings.audio.cutscene = parse_gain(value, settings.audio.cutscene);
    } else if (std::strcmp(key, "co_star") == 0) {
        settings.co_star = std::strcmp(value, "true") == 0 || std::strcmp(value, "1") == 0;
    } else if (std::strcmp(key, "audio_wiimote_speaker_gain") == 0) {
        settings.audio.wiimote_speaker = parse_gain(value, settings.audio.wiimote_speaker);
    } else if (std::strcmp(key, "text_speed") == 0) {
        if (value[0] >= '1' && value[0] <= '4' && value[1] == '\0') {
            settings.text_speed = static_cast<unsigned>(value[0] - '0');
        }
    } else if (std::strcmp(key, "discord_status") == 0) {
        settings.discord_status = value[0] != '0';
    } else if (std::strcmp(key, "focus_loss") == 0) {
        for (unsigned i = 0; i <= static_cast<unsigned>(FocusLoss::Mute); ++i) {
            if (::galaxy::text_iequal(value, focus_loss_key(static_cast<FocusLoss>(i)))) {
                settings.focus_loss = static_cast<FocusLoss>(i);
            }
        }
    } else if (std::strcmp(key, "show_fps") == 0) {
        for (unsigned i = 0; i <= static_cast<unsigned>(ShowFps::RateAndTime); ++i) {
            if (::galaxy::text_iequal(value, show_fps_key(static_cast<ShowFps>(i)))) {
                settings.show_fps = static_cast<ShowFps>(i);
            }
        }
    } else if (std::strcmp(key, "menu_text_size") == 0) {
        settings.menu_text_size = static_cast<unsigned>(std::strtoul(value, nullptr, 10));
    } else if (std::strcmp(key, "audio_speakers") == 0) {
        for (unsigned i = 0; i <= static_cast<unsigned>(SpeakerChoice::Layout71); ++i) {
            if (::galaxy::text_iequal(value, speaker_choice_key(static_cast<SpeakerChoice>(i)))) {
                settings.audio.speakers = static_cast<SpeakerChoice>(i);
            }
        }
    } else if (std::strcmp(key, "audio_profile") == 0) {
        for (unsigned i = 0; i <= static_cast<unsigned>(SoundProfile::Native); ++i) {
            if (::galaxy::text_iequal(value, sound_profile_key(static_cast<SoundProfile>(i)))) {
                settings.audio.profile = static_cast<SoundProfile>(i);
            }
        }
    } else if (std::strcmp(key, "audio_space") == 0) {
        for (unsigned i = 0; i <= static_cast<unsigned>(SoundSpace::OpenSpace); ++i) {
            if (::galaxy::text_iequal(value, sound_space_key(static_cast<SoundSpace>(i)))) {
                settings.audio.space = static_cast<SoundSpace>(i);
            }
        }
    } else if (std::strcmp(key, "audio_headphones") == 0) {
        settings.audio.headphones = std::strcmp(value, "1") == 0;
    } else if (std::strcmp(key, "audio_sound_output") == 0) {
        // The setting before Speakers, read and never written: mono stays Mono, surround (matrix-encoded on two channels)
        // is Encoded stereo; stereo, every file's default, carries no choice and is Auto.
        if (::galaxy::text_iequal(value, "mono")) {
            settings.audio.speakers = SpeakerChoice::Mono;
        } else if (::galaxy::text_iequal(value, "surround")) {
            settings.audio.speakers = SpeakerChoice::Encoded;
        } else if (::galaxy::text_iequal(value, "stereo")) {
            settings.audio.speakers = SpeakerChoice::Auto;
        }
    } else if (std::strcmp(key, "button_icons") == 0) {
        for (unsigned i = 0; i <= static_cast<unsigned>(ButtonIcons::Keyboard); ++i) {
            if (::galaxy::text_iequal(value, button_icons_key(static_cast<ButtonIcons>(i)))) {
                settings.button_icons = static_cast<ButtonIcons>(i);
            }
        }
        // Files of earlier builds name the game's own icons "wii"; the next save writes "game".
        if (::galaxy::text_iequal(value, "wii")) settings.button_icons = ButtonIcons::Game;
    } else if (std::strcmp(key, "language") == 0) {
        // "auto", or a language's name in any case ("english", "Portuguese"): kept as its folders spell it.
        std::string name(value);
        for (std::size_t i = 0; i < name.size(); ++i) {
            const auto c = static_cast<unsigned char>(name[i]);
            name[i] = static_cast<char>(i == 0u ? std::toupper(c) : std::tolower(c));
        }
        settings.language = ::galaxy::text_iequal(value, "auto") ? GameLanguage{} : name;
    }
}

std::filesystem::path settings_path() {
    const std::filesystem::path& named = launch_args().settings;
    const std::filesystem::path folder = named.empty() ? nebula_data_directory() : named;
    if (folder.empty()) {
        return folder;
    }
    return folder / "runtime_settings.ini";
}

// A file of an older controls version carries that version's defaults: those bindings move to the
// current defaults. Choices that differ from the old defaults stay.
void migrate_settings_file(input::ControlsConfig& controls, unsigned version) {
    if (version >= input::kControlsVersion) {
        return;
    }
    const unsigned changed = input::migrate_legacy_controls(controls, version);
    std::fprintf(stderr, "[settings] controls version %u -> %u: %u defaults updated\n", version, input::kControlsVersion, changed);
}

// A settings file the game cannot read (an overlong line, a NUL byte) is renamed to "<name>.unreadable", replacing an
// older one, so the start goes on with defaults and the player's file stays on disk.
void set_aside_unreadable_settings(const std::filesystem::path& path) {
    std::filesystem::path aside = path;
    aside += ".unreadable";
    std::error_code error;
    std::filesystem::remove(aside, error);
    error.clear();
    std::filesystem::rename(path, aside, error);
    if (error) {
        std::fprintf(stderr, "[settings] the settings file is unreadable and could not be set aside (%s); using defaults\n",
                     error.message().c_str());
    } else {
        std::fprintf(stderr, "[settings] the settings file has an overlong line or a NUL byte; kept as .unreadable, using defaults\n");
    }
}

void parse_settings_file(RuntimeSettings& settings, input::ControlsConfig& controls) {
    const std::filesystem::path path = settings_path();
    if (path.empty()) {
        return;
    }
    unsigned controls_version = 0u;

    FILE* file = open_path(path, "rb");
    const int open_error = file != nullptr ? 0 : errno;
    std::unique_ptr<FILE, decltype(&std::fclose)> owned_file(file, &std::fclose);
    if (open_error != 0 || file == nullptr) {
        if (open_error == ENOENT) {
            return;
        }
        throw std::runtime_error("cannot open runtime settings file");
    }

    std::string line;
    bool first_line = true;
    bool unreadable = false;
    for (;;) {
        line.clear();
        int character = 0;
        while ((character = std::fgetc(file)) != EOF && character != '\n') {
            if (character == 0 || line.size() >= 4096u) {
                unreadable = true;
                break;
            }
            line.push_back(static_cast<char>(character));
        }
        if (unreadable) {
            break;
        }
        if (std::ferror(file) != 0) {
            throw std::runtime_error("cannot read runtime settings file");
        }
        if (character == EOF && line.empty()) {
            break;
        }
        std::string_view record(line);
        if (first_line && record.starts_with("\xEF\xBB\xBF")) {
            record.remove_prefix(3u);
        }
        first_line = false;
        const std::size_t equals = record.find('=');
        if (equals == std::string_view::npos) {
            continue;
        }
        const std::string_view key = trim(record.substr(0u, equals));
        if (key.empty() || key.front() == '#' || key.front() == ';') {
            continue;
        }
        const std::string key_text(key);
        const std::string value_text(trim(record.substr(equals + 1u)));
        if (key_text == "controls_version") {
            controls_version = static_cast<unsigned>(std::strtoul(value_text.c_str(), nullptr, 10));
        } else if (!input::mod_actions::apply_setting(key_text, value_text) &&
                   !input::apply_controls_setting(controls, key_text, value_text)) {
            apply_kv(settings, key_text.c_str(), value_text.c_str());
        }
    }
    if (unreadable) {
        owned_file.reset();
        set_aside_unreadable_settings(path);
        settings = RuntimeSettings{};
        controls = input::default_controls_config();
        return;
    }
#if defined(__ANDROID__)
    if (controls_version < input::kControlsVersion && settings.input_mode == RuntimeInputMode::KeyboardMouse) {
        settings.input_mode = RuntimeInputMode::Auto;
    }
#endif
    migrate_settings_file(controls, controls_version);
}

}  // namespace

std::filesystem::path runtime_settings_folder() noexcept {
    try {
        return settings_path().parent_path();
    } catch (...) {
        return {};
    }
}

RuntimeSettings get_runtime_settings() {
    s_settings_lock.lock_shared();
    const RuntimeSettings copy = s_settings;
    s_settings_lock.unlock_shared();
    return copy;
}

namespace {
// The language the game runs in this session once it asks (s_language_lock).
std::mutex s_language_lock;
bool s_running_asked = false;
GameLanguage s_running_language;
// The data's language folders (set_game_languages); none until set: the game's own languages then.
std::vector<std::string> s_language_folders;
bool s_language_folders_set = false;

// A language's name past a folder's release ("UsEnglish": "English").
bool same_name(std::string_view a, std::string_view b) noexcept {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
               return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
           });
}

// The system's language as a game language (empty: none the game names).
GameLanguage system_language() {
#if defined(_WIN32)
    switch (PRIMARYLANGID(GetUserDefaultUILanguage())) {
    case LANG_JAPANESE: return "Japanese";
    case LANG_ENGLISH: return "English";
    case LANG_GERMAN: return "German";
    case LANG_FRENCH: return "French";
    case LANG_SPANISH: return "Spanish";
    case LANG_ITALIAN: return "Italian";
    case LANG_DUTCH: return "Dutch";
    case LANG_PORTUGUESE: return "Portuguese";
    case LANG_KOREAN: return "Korean";
    case LANG_CHINESE: return "Chinese";
    case LANG_RUSSIAN: return "Russian";
    case LANG_POLISH: return "Polish";
    default: return {};
    }
#else
    // POSIX locales ("de_DE.UTF-8"): LC_ALL, LC_MESSAGES, then LANG.
    const char* locale = nullptr;
    for (const char* name : {"LC_ALL", "LC_MESSAGES", "LANG"}) {
        locale = std::getenv(name);
        if (locale != nullptr && locale[0] != '\0') break;
    }
    if (locale == nullptr) return {};
    const std::string_view code(locale, std::min<std::size_t>(std::strlen(locale), 2u));
    static constexpr std::pair<std::string_view, std::string_view> kCodes[] = {
        {"ja", "Japanese"}, {"en", "English"},    {"de", "German"}, {"fr", "French"},  {"es", "Spanish"}, {"it", "Italian"},
        {"nl", "Dutch"},    {"pt", "Portuguese"}, {"ko", "Korean"}, {"zh", "Chinese"}, {"ru", "Russian"}, {"pl", "Polish"}};
    for (const auto& [prefix, language] : kCodes) {
        if (code == prefix) return GameLanguage(language);
    }
    return {};
#endif
}

// The system's region as two capitals ("CA" of fr-CA, fr_CA.UTF-8); empty when it names none.
std::string system_region() {
    std::string locale;
#if defined(_WIN32)
    // The first of the user's display languages, by name ("fr-CA").
    ULONG count = 0;
    ULONG size = 0;
    if (GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &count, nullptr, &size) && size > 0) {
        std::wstring names(size, L'\0');
        if (GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &count, names.data(), &size)) {
            for (const wchar_t* c = names.c_str(); *c != L'\0'; ++c) locale.push_back(*c < 0x80 ? static_cast<char>(*c) : '?');
        }
    }
#else
    for (const char* name : {"LC_ALL", "LC_MESSAGES", "LANG"}) {
        const char* value = std::getenv(name);
        if (value != nullptr && value[0] != '\0') {
            locale = value;
            break;
        }
    }
#endif
    locale = locale.substr(0, locale.find_first_of(".@"));
    // The last part of two letters: zh-Hant-TW, fr_CA.
    std::size_t end = locale.size();
    while (end > 0u) {
        const std::size_t start = locale.find_last_of("-_", end - 1u);
        const std::size_t begin = start == std::string::npos ? 0u : start + 1u;
        if (start != std::string::npos && end - begin == 2u && std::isalpha(static_cast<unsigned char>(locale[begin])) &&
            std::isalpha(static_cast<unsigned char>(locale[begin + 1u]))) {
            return {static_cast<char>(std::toupper(static_cast<unsigned char>(locale[begin]))),
                    static_cast<char>(std::toupper(static_cast<unsigned char>(locale[begin + 1u])))};
        }
        if (start == std::string::npos) break;
        end = start;
    }
    return {};
}
}  // namespace

std::string_view host_text_column(std::string_view language, std::string_view region) noexcept {
    const auto is = [language](std::string_view name) { return same_name(language, name); };
    if (is("English")) return "UsEnglish";
    if (is("Japanese")) return "JpJapanese";
    if (is("German")) return "EuGerman";
    if (is("French")) return region == "CA" ? "UsFrench" : "EuFrench";
    if (is("Spanish")) return region == "ES" ? "EuSpanish" : "UsSpanish";
    if (is("Italian")) return "EuItalian";
    if (is("Dutch")) return "EuDutch";
    if (is("Portuguese")) return "UsPortuguese";
    if (is("Korean")) return "KrKorean";
    if (is("SimpChinese")) return "CnSimpChinese";
    if (is("TradChinese")) return "TwTradChinese";
    if (is("Chinese")) return region == "TW" || region == "HK" || region == "MO" ? "TwTradChinese" : "CnSimpChinese";
    return {};
}

std::string host_text_language() {
    GameLanguage language;
    if (!running_game_language(language)) language = get_runtime_settings().language;
    const std::string region = system_region();
    std::string_view column = host_text_column(language, region);
    if (column.empty()) column = host_text_column(system_language(), region);
    return std::string(column.empty() ? std::string_view("UsEnglish") : column);
}

GameLanguage folder_language(std::string_view folder) {
    if (folder.size() < 3u || !std::isupper(static_cast<unsigned char>(folder[0])) ||
        !std::islower(static_cast<unsigned char>(folder[1])) || !std::isupper(static_cast<unsigned char>(folder[2]))) {
        return {};
    }
    const std::string_view name = folder.substr(2);
    if (std::any_of(name.begin(), name.end(), [](char c) { return !std::isalpha(static_cast<unsigned char>(c)); })) return {};
    return GameLanguage(name);
}

void set_game_languages(std::span<const std::string> folders) {
    std::vector<std::string> kept;
    for (const std::string& folder : folders) {
        if (!folder_language(folder).empty() && std::find(kept.begin(), kept.end(), folder) == kept.end()) kept.push_back(folder);
    }
    const std::lock_guard lock(s_language_lock);
    s_language_folders = std::move(kept);
    s_language_folders_set = true;
}

std::vector<GameLanguage> game_languages() {
    std::vector<GameLanguage> out;
    std::vector<GameLanguage> added;
    {
        const std::lock_guard lock(s_language_lock);
        if (!s_language_folders_set) return {std::begin(kGameLanguages), std::end(kGameLanguages)};
        for (const std::string& folder : s_language_folders) {
            GameLanguage name = folder_language(folder);
            const bool own = std::any_of(std::begin(kGameLanguages), std::end(kGameLanguages),
                                         [&name](std::string_view language) { return same_name(language, name); });
            if (!own && std::none_of(added.begin(), added.end(), [&name](const GameLanguage& a) { return same_name(a, name); })) {
                added.push_back(std::move(name));
            }
        }
    }
    for (const std::string_view language : kGameLanguages) {
        if (game_language_available(language)) out.emplace_back(language);
    }
    std::sort(added.begin(), added.end());
    out.insert(out.end(), added.begin(), added.end());
    // No language folder (data with none known): English, the game's own fallback.
    if (out.empty()) out.emplace_back("English");
    return out;
}

bool game_language_available(std::string_view language) {
    if (language.empty()) return false;
    const std::lock_guard lock(s_language_lock);
    if (!s_language_folders_set) {
        return std::any_of(std::begin(kGameLanguages), std::end(kGameLanguages),
                           [language](std::string_view own) { return same_name(own, language); });
    }
    return std::any_of(s_language_folders.begin(), s_language_folders.end(),
                       [language](const std::string& folder) { return same_name(folder_language(folder), language); });
}

GameLanguage game_language_resolved(std::string_view setting) {
    const auto spelled = [](std::string_view language) {
        for (const GameLanguage& name : game_languages()) {
            if (same_name(name, language)) return name;
        }
        return GameLanguage(language);
    };
    if (game_language_available(setting)) return spelled(setting);
    if (const GameLanguage system = system_language(); game_language_available(system)) return spelled(system);
    if (game_language_available("English")) return "English";
    const std::vector<GameLanguage> languages = game_languages();
    return languages.empty() ? GameLanguage("English") : languages.front();
}

std::string game_language_folder(std::string_view game_id, std::string_view language) {
    // The release's own two letters: the Americas, Europe, Japan or Korea.
    const char release = game_id.size() >= 4u ? game_id[3] : 'E';
    const std::string_view own = release == 'P' ? "Eu" : release == 'J' ? "Jp" : release == 'K' ? "Kr" : "Us";
    std::vector<std::string> folders;
    {
        const std::lock_guard lock(s_language_lock);
        folders = s_language_folders;
    }
    for (const std::string_view prefix : {own, std::string_view("Us"), std::string_view("Eu"), std::string_view("Jp"),
                                          std::string_view("Kr")}) {
        for (const std::string& folder : folders) {
            if (folder.compare(0, 2, prefix) == 0 && same_name(folder_language(folder), language)) return folder;
        }
    }
    for (const std::string& folder : folders) {
        if (same_name(folder_language(folder), language)) return folder;
    }
    // No folder of it known (before the data is read): the game's own releases' folders as they ship.
    const auto is = [language](std::string_view name) { return same_name(language, name); };
    if (is("Japanese")) return "JpJapanese";
    if (is("Korean")) return "KrKorean";
    if (is("German") || is("Italian") || is("Dutch")) return "Eu" + std::string(language);
    if (release == 'J' && is("English")) return "UsEnglish";
    if (release == 'J') return "Eu" + std::string(language);
    return std::string(own) + std::string(language);
}

GameLanguage game_language_for_boot() {
    {
        const std::lock_guard lock(s_language_lock);
        if (s_running_asked) return s_running_language;
    }
    GameLanguage chosen = game_language_resolved(get_runtime_settings().language);
    const std::lock_guard lock(s_language_lock);
    if (!s_running_asked) {
        s_running_language = std::move(chosen);
        s_running_asked = true;
    }
    return s_running_language;
}

bool running_game_language(GameLanguage& language) {
    const std::lock_guard lock(s_language_lock);
    if (!s_running_asked) return false;
    language = s_running_language;
    return true;
}

const char* speaker_choice_key(SpeakerChoice choice) noexcept {
    switch (choice) {
    case SpeakerChoice::Mono: return "mono";
    case SpeakerChoice::Stereo: return "stereo";
    case SpeakerChoice::Encoded: return "encoded";
    case SpeakerChoice::Layout31: return "3.1";
    case SpeakerChoice::Layout51: return "5.1";
    case SpeakerChoice::Layout71: return "7.1";
    default: return "auto";
    }
}

const char* sound_profile_key(SoundProfile profile) noexcept {
    return profile == SoundProfile::Native ? "native" : "authored";
}

const char* sound_space_key(SoundSpace space) noexcept {
    static constexpr const char* kKeys[] = {"auto", "observatory", "underwater", "cave", "open_space"};
    return kKeys[std::min<std::size_t>(static_cast<std::size_t>(space), std::size(kKeys) - 1u)];
}

const char* button_icons_key(ButtonIcons icons) noexcept {
    static constexpr const char* kKeys[] = {"auto", "game", "xbox", "nintendo", "playstation", "keyboard"};
    return kKeys[std::min<std::size_t>(static_cast<std::size_t>(icons), std::size(kKeys) - 1u)];
}

const char* focus_loss_key(FocusLoss focus_loss) noexcept {
    static constexpr const char* kKeys[] = {"keep", "pause", "mute"};
    return kKeys[std::min<std::size_t>(static_cast<std::size_t>(focus_loss), std::size(kKeys) - 1u)];
}

const char* show_fps_key(ShowFps show_fps) noexcept {
    static constexpr const char* kKeys[] = {"off", "fps", "fps_frame_time"};
    return kKeys[std::min<std::size_t>(static_cast<std::size_t>(show_fps), std::size(kKeys) - 1u)];
}

namespace {
std::atomic<bool> s_background_muted{false};
}  // namespace

void set_background_muted(bool muted) noexcept {
    s_background_muted.store(muted, std::memory_order_relaxed);
}

bool background_muted() noexcept {
    return s_background_muted.load(std::memory_order_relaxed);
}

std::string game_language_key(std::string_view language) {
    if (language.empty()) return "auto";
    std::string key(language);
    for (char& c : key) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return key;
}

RuntimeInputModeState get_runtime_input_mode_state() {
    s_settings_lock.lock_shared();
    const RuntimeInputModeState copy{
        s_settings.input_mode,
        s_input_mode_generation,
    };
    s_settings_lock.unlock_shared();
    return copy;
}

void set_runtime_settings(const RuntimeSettings& settings) {
    const RuntimeSettings sanitized = sanitize_settings(settings);
    s_settings_lock.lock();
    if (s_settings.input_mode != sanitized.input_mode) {
        if (s_input_mode_generation ==
            std::numeric_limits<std::uint64_t>::max()) {
            s_settings_lock.unlock();
            throw std::overflow_error(
                "runtime input-mode generation overflow");
        }
        ++s_input_mode_generation;
    }
    s_settings = sanitized;
    s_settings_lock.unlock();
}

namespace {

// A running session never changes its input source because the file changed: a real Wii Remote, or a
// controller that is not connected, would fail it. The source the file names (Nebula Settings may have saved
// a new one) is written back by the game's saves unless the game changed its own source since the file was
// last read or written. Guarded by s_settings_lock.
RuntimeInputMode s_file_input_mode = RuntimeInputMode::KeyboardMouse;
RuntimeInputMode s_input_mode_at_sync = RuntimeInputMode::KeyboardMouse;

void record_input_mode_sync(RuntimeInputMode file_mode, RuntimeInputMode live_mode) {
    s_settings_lock.lock();
    s_file_input_mode = file_mode;
    s_input_mode_at_sync = live_mode;
    s_settings_lock.unlock();
}

}  // namespace

void load_runtime_settings_from_file() {
    RuntimeSettings settings{};
    input::ControlsConfig controls = input::default_controls_config();
    parse_settings_file(settings, controls);
    const RuntimeInputMode file_mode = sanitize_settings(settings).input_mode;
    set_runtime_settings(settings);
    input::set_controls_config(controls);
    record_input_mode_sync(file_mode, get_runtime_settings().input_mode);
}

bool save_runtime_settings_to_file() {
    if (galaxy::bench::running()) {
        return false;  // a benchmark's settings are its own, never the player's file
    }
    try {
        const RuntimeSettings settings = get_runtime_settings();
        const std::filesystem::path path = settings_path();
        if (path.empty()) {
            return false;
        }
        s_settings_lock.lock_shared();
        const RuntimeInputMode input_mode =
            settings.input_mode == s_input_mode_at_sync ? s_file_input_mode : settings.input_mode;
        s_settings_lock.unlock_shared();

        std::ostringstream contents;
        contents.imbue(std::locale::classic());
        contents << "input_mode=" << runtime_input_mode_name(input_mode)
                 << '\n'
                 << "controls_version=" << input::kControlsVersion << '\n'
                 << std::setprecision(std::numeric_limits<float>::max_digits10)
                 << "audio_master_gain=" << settings.audio.master << '\n'
                 << "audio_music_gain=" << settings.audio.music << '\n'
                 << "audio_sfx_gain=" << settings.audio.sfx << '\n'
                 << "audio_voice_gain=" << settings.audio.voice << '\n'
                 << "audio_ambience_gain=" << settings.audio.ambience << '\n'
                 << "audio_cutscene_gain=" << settings.audio.cutscene << '\n'
                 << "audio_wiimote_speaker_gain=" << settings.audio.wiimote_speaker << '\n'
                 << "audio_speakers=" << speaker_choice_key(settings.audio.speakers) << '\n'
                 << "audio_profile=" << sound_profile_key(settings.audio.profile) << '\n'
                 << "audio_space=" << sound_space_key(settings.audio.space) << '\n'
                 << "audio_headphones=" << (settings.audio.headphones ? 1 : 0) << '\n'
                 << "text_speed=" << settings.text_speed << '\n'
                 << "language=" << game_language_key(settings.language) << '\n'
                 << "discord_status=" << (settings.discord_status ? 1 : 0) << '\n'
                 << "button_icons=" << button_icons_key(settings.button_icons) << '\n'
                 << "menu_text_size=" << settings.menu_text_size << '\n'
                 << "focus_loss=" << focus_loss_key(settings.focus_loss) << '\n'
                 << "show_fps=" << show_fps_key(settings.show_fps) << '\n'
                 << "co_star=" << (settings.co_star ? 1 : 0) << '\n'
                 << input::format_controls_settings(input::get_controls_config())
                 << input::mod_actions::format_settings();
        if (!contents) {
            return false;
        }
        if (!io::write_file_atomically(path, contents.str())) {
            return false;
        }
        record_input_mode_sync(input_mode, settings.input_mode);
        return true;
    } catch (...) {
        return false;
    }
}

const char* runtime_input_mode_name(RuntimeInputMode mode) {
    switch (mode) {
    case RuntimeInputMode::KeyboardMouse:
        return "keyboard_mouse";
    case RuntimeInputMode::Controller:
        return "controller";
    case RuntimeInputMode::RealWiimote:
        return "real_wiimote";
    case RuntimeInputMode::WiimoteMotion:
        return "wiimote_motion";
    case RuntimeInputMode::Phone:
        return "phone";
    case RuntimeInputMode::Auto:
    default:
        return "auto";
    }
}

}  // namespace galaxy
