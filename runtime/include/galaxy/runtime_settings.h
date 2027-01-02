// Player settings in runtime_settings.ini: input mode, audio gains, text speed, language, Discord status.
#pragma once

#include <filesystem>
#include <optional>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "galaxy/ui/commit_token.h"

namespace galaxy::settings {
struct Descriptor;
}  // namespace galaxy::settings
namespace galaxy::input {
struct ControlsConfig;
}  // namespace galaxy::input

namespace galaxy {

// Auto: keyboard, mouse and every controller are live together and the pointer follows whichever moved
// last. KeyboardMouse and Controller keep only that source.
enum class RuntimeInputMode : std::uint32_t {
    Auto = 0,
    KeyboardMouse = 1,
    Controller = 2,
    RealWiimote = 3,  // a real Wii Remote, pointing at the sensor bar
    Phone = 4,  // the on-screen controls alone (phones and tablets)
    WiimoteMotion = 5,  // a real Wii Remote, pointing by its MotionPlus (docs/using-nebula/using-a-wii-remote.md)
};

// Either real Wii Remote mode: the remote alone is read.
[[nodiscard]] constexpr bool is_wii_remote_mode(RuntimeInputMode mode) noexcept {
    return mode == RuntimeInputMode::RealWiimote || mode == RuntimeInputMode::WiimoteMotion;
}

// The speakers the game plays on (speaker_law.h): Auto the device's report; Mono, Stereo and Encoded (the game's surround
// matrix-encoded for a receiver that decodes it) on the front pair; 3.1, 5.1 and 7.1 where the device has them.
enum class SpeakerChoice : std::uint8_t { Auto, Mono, Stereo, Encoded, Layout31, Layout51, Layout71 };

// The game's sound response (audio_dsp.h DspProfile): Native, every sound at its place, a reverb network and the device's
// own render (the default), or Authored, the console's echo lines and matrix sample for sample. The space Native's reverb takes (audio_dsp.h
// SpaceChoice): Auto from the game's echo lines, or one fixed.
enum class SoundProfile : std::uint8_t { Authored, Native };
enum class SoundSpace : std::uint8_t { Auto, Observatory, Underwater, Cave, OpenSpace };

struct RuntimeAudioSettings {
    float master = 1.0f;
    float music = 1.0f;
    float sfx = 1.0f;
    float voice = 1.0f;
    float ambience = 1.0f;
    // In-engine cutscene sounds (the game's DEMO sound category) and the movies' audio.
    float cutscene = 1.0f;
    // What the game plays on the Wii Remote speaker, mixed into the output; off unless chosen.
    float wiimote_speaker = 0.0f;
    SpeakerChoice speakers = SpeakerChoice::Auto;
    SoundProfile profile = SoundProfile::Native;
    SoundSpace space = SoundSpace::Auto;
    bool headphones = false;  // two channels heard on headphones: Native renders them binaurally

    friend bool operator==(const RuntimeAudioSettings&, const RuntimeAudioSettings&) = default;
};

// The style of the game's button icons: the controller in use (a Wii Remote's for the keyboard and controllers it does
// not know), or one style always.
enum class ButtonIcons : std::uint8_t { Auto, Game, Xbox, Nintendo, PlayStation, Keyboard };

// A language the game plays, named as its language folders name it past their release's two letters: "English" for
// UsEnglish and EuEnglish, "Japanese" for JpJapanese, "Portuguese" for a language pack's EuPortuguese. The data's folders
// make the list (set_game_languages), so a language that content adds is one more name. Empty: Auto, the system's
// language where the data has it, else English, else the first the data has (game_language_resolved).
using GameLanguage = std::string;
// The game's own languages, in the order the settings step through them; a language only content adds follows them, by
// name.
inline constexpr std::string_view kGameLanguages[] = {"English", "German", "French", "Spanish", "Italian", "Dutch", "Japanese"};


// The languages Nebula itself speaks, one for each column of NebulaText.tsv, in the order the LANGUAGE row steps through
// them. The player can choose any the disc's fonts draw (text_language_drawn); which language the story is in is the
// disc's to say (story_language_resolved).
struct TextLanguage {
    std::string_view name;    // the value of RuntimeSettings::language
    std::string_view column;  // the column of NebulaText.tsv
    std::string_view game;    // the game's language it goes with
    std::string_view shown;   // the language's name for itself
};
inline constexpr TextLanguage kTextLanguages[] = {
    {"EnglishUs", "UsEnglish", "English", "English (US)"},
    {"EnglishUk", "EuEnglish", "English", "English (UK)"},
    {"German", "EuGerman", "German", "Deutsch"},
    {"FrenchFrance", "EuFrench", "French", "Fran\xC3\xA7" "ais (France)"},
    {"FrenchCanada", "UsFrench", "French", "Fran\xC3\xA7" "ais (Canada)"},
    {"SpanishSpain", "EuSpanish", "Spanish", "Espa\xC3\xB1" "ol (Espa\xC3\xB1" "a)"},
    {"SpanishLatinAmerica", "UsSpanish", "Spanish", "Espa\xC3\xB1" "ol (Latinoam\xC3\xA9rica)"},
    {"Italian", "EuItalian", "Italian", "Italiano"},
    {"Dutch", "EuDutch", "Dutch", "Nederlands"},
    {"Portuguese", "UsPortuguese", "Portuguese", "Portugu\xC3\xAAs"},
    {"Japanese", "JpJapanese", "Japanese", "\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E"},
    {"Korean", "KrKorean", "Korean", "\xED\x95\x9C\xEA\xB5\xAD\xEC\x96\xB4"},
    {"SimpChinese", "CnSimpChinese", "SimpChinese", "\xE7\xAE\x80\xE4\xBD\x93\xE4\xB8\xAD\xE6\x96\x87"},
    {"TradChinese", "TwTradChinese", "TradChinese", "\xE7\xB9\x81\xE9\xAB\x94\xE4\xB8\xAD\xE6\x96\x87"},
};

// What the game does while its window is not in front (another program is; Windows): goes on, pauses through its own pause menu
// (the pause button's path, so its timers stop), or goes on with its sound silent. A minimised window holds the game in every
// case, as it always has.
enum class FocusLoss : std::uint8_t { KeepRunning = 0, Pause = 1, Mute = 2 };

// The frame counter in the picture's top right corner (NebulaFrameCounter): none, the frame rate, or the frame rate and how
// long each picture took.
enum class ShowFps : std::uint8_t { Off = 0, Rate = 1, RateAndTime = 2 };

// Android: whether the device's sensors move a controller that has no gyroscope. Auto: only one built into the device.
enum class DeviceMotionUse : std::uint8_t { Auto = 0, On = 1, Off = 2 };

// How wide the corner displays (stars, coins, lives, the meters) and the menus' corner buttons spread on a picture wider
// than 16:9: to its edges, or as far as a 16:9 or 21:9 picture's.
enum class HudShape : std::uint8_t { Match = 0, Wide16x9 = 1, Wide21x9 = 2 };

// The sign of the controller's battery in the picture's corner: never, when little is left, or always.
enum class BatterySign : std::uint8_t { Off = 0, Low = 1, Always = 2 };

struct HudSettings {
    HudShape shape = HudShape::Match;
    unsigned margin = 0u;   // further in from the edges, in percent of the picture's height (0 to 15)
    unsigned scale = 100u;  // the corner displays' size in percent (70 to 160)
    BatterySign battery = BatterySign::Low;

    friend bool operator==(const HudSettings&, const HudSettings&) = default;
};

// The colours moved apart for eyes that see fewer of them (render/colour_assist.h), by the kind of sight.
enum class ColourFilter : std::uint8_t { Off = 0, Protanopia = 1, Deuteranopia = 2, Tritanopia = 3 };

struct AccessSettings {
    ColourFilter colour_filter = ColourFilter::Off;
    unsigned colour_strength = 100u;   // percent
    bool comet_badges = false;         // each Prankster Comet's own shape beside its colour
    bool clear_pointer = false;        // the star pointer in two plain colours with a thick edge
    unsigned screen_shake = 100u;      // percent of the game's own; 0 none
    bool reduce_motion = false;        // Nebula's menus fade in and out and turn pages at once, nothing slides
    bool high_contrast = false;        // Nebula's menus in darker inks, every text at least 7:1
    bool no_cutscene_letterbox = false; // hides the top and bottom black bars during in-engine cutscenes
    unsigned subtitle_scale = 100u;    // the dialogue's and captions' letters, percent (80 to 180)
    unsigned subtitle_backing = 0u;    // a dark plate behind them, percent
    bool speaker_names = false;        // who speaks, above what they say
    bool toggle_crouch = false;        // a press crouches, the next one stands up
    bool hold_to_spin = false;         // the spin goes on as long as its button is held
    bool early_spin = false;           // a spin asked for a moment too early is kept until it can start
    bool assist_mode = false;          // Switch-style Assist Mode: 6 max health and standing health regeneration
    bool mono_audio = false;           // both sides play the same sum

    friend bool operator==(const AccessSettings&, const AccessSettings&) = default;
};

struct RuntimeSettings {
    // Auto: whatever is attached and in use.
    RuntimeInputMode input_mode = RuntimeInputMode::Auto;
    RuntimeAudioSettings audio{};
    // Steps of dialogue text revealed per frame: 1 the game's pace, 2 or 3; 4 each page at once (instant).
    unsigned text_speed = 1u;
    // Nebula's own language: one of kTextLanguages, or a language alone ("French": the system's region picks its
    // column); empty: Auto, the system's. Takes effect at the next start.
    GameLanguage language;
    // The language of the story and dialogue, one the game's data has; empty: Auto, the one that fits `language`. Takes
    // effect at the next start.
    GameLanguage story_language;
    // Discord shows what the player is doing (galaxy, star, Power Stars) while Discord runs.
    bool discord_status = false;
    ButtonIcons button_icons = ButtonIcons::Auto;
    // Co-star mode: with two controllers attached, the second plays player 2.
    bool co_star = false;
    // Android: while the controller has no gyroscope of its own, the device's sensors move it (input/device_motion.h).
    DeviceMotionUse device_motion = DeviceMotionUse::Auto;
    // Android, playing by touch: the device's sensors point, tilting it steers (the Star Ball, the ray), and shaking it spins.
    bool phone_gyro_pointer = false;
    float phone_gyro_sensitivity = 1.0f;  // as SchemeTuning::gyro_sensitivity
    bool phone_invert_pointer_x = false;
    bool phone_invert_pointer_y = false;
    bool phone_tilt = true;  // false: the on-screen stick steers
    bool phone_shake = true;
    unsigned phone_shake_sensitivity = 3u;  // 1 (strong shake) .. 5 (light)
    // The menus' text and everything around it, in percent; 0: as large as the screen's size calls for.
    unsigned menu_text_size = 0u;
    // What the game does when its window loses focus (runtime_settings.ini: focus_loss=keep|pause|mute).
    FocusLoss focus_loss = FocusLoss::KeepRunning;
    // The frame counter (runtime_settings.ini: show_fps=off|fps|fps_frame_time).
    ShowFps show_fps = ShowFps::Off;
    // The key that takes a screenshot on a computer, a virtual-key code (F2), 0: none (runtime_settings.ini: screenshot_key,
    // a key's name as the bindings have it, or none).
    std::uint8_t screenshot_key = 0x71u;
    // A mod the player let read the picture or the microphone goes on doing so while the window is minimised
    // (runtime_settings.ini: capture_while_hidden). Off: it reads nothing until the window is back.
    bool capture_while_hidden = false;
    HudSettings hud{};
    AccessSettings access{};

    friend bool operator==(const RuntimeSettings&, const RuntimeSettings&) = default;
};

// The language folders the game's data holds as it is read (the store's, a language pack's and the mods' among them): the
// language setting offers their languages, and a language whose folder is missing starts as Auto does. Until it is
// set, the game's own languages.
void set_game_languages(std::span<const std::string> folders);
// The languages of those folders: the game's own first, in kGameLanguages' order, then the others by name.
[[nodiscard]] std::vector<GameLanguage> game_languages();
// The language a language folder holds ("UsEnglish": "English"); empty for a name that is no language folder (two
// letters of a release, then a capital).
[[nodiscard]] GameLanguage folder_language(std::string_view folder);
[[nodiscard]] bool game_language_available(std::string_view language);
// The language `setting` plays in with this data: itself where the data has it ("FrenchCanada": French); else (and for
// Auto) the system's language where the data has it, else English, else the first the data has.
[[nodiscard]] GameLanguage game_language_resolved(std::string_view setting);
// The language the story and dialogue are in with these two settings: `story` where the data has it, else what fits
// `language`.
[[nodiscard]] GameLanguage story_language_resolved(std::string_view language, std::string_view story);
// A language's name for itself, without a region: "Deutsch"; one with no column (a language pack's) by its name.
[[nodiscard]] constexpr std::string_view language_shown(std::string_view language) noexcept {
    for (const TextLanguage& own : kTextLanguages) {
        if (language == own.game || language == own.name) return own.shown.substr(0, own.shown.find(" ("));
    }
    return language;
}
// The folder the game reads `language` from for the release `game_id` names (its fourth letter): the release's own
// (UsFrench for RMGE01), else the Americas', Europe's, Japan's or Korea's, else any the data has; with no folder of it
// known, the release's own name.
[[nodiscard]] std::string game_language_folder(std::string_view game_id, std::string_view language);

// What a system's locale name says: "zh-Hant-TW", "fr_CA.UTF-8", "es-419". The language as the game names it (empty: none it
// names); Chinese by its script, and by its region when it names no script. The region, as capitals or digits; empty when
// it names none.
struct SystemLanguage {
    GameLanguage language;
    std::string region;
};
[[nodiscard]] SystemLanguage read_locale(std::string_view locale);

// The column of NebulaText.tsv (a language folder's spelling) that `language` reads in for a system of `region` (two
// letters, "CA"): a language of kTextLanguages its own; "English" Europe's in Britain, Ireland, Australia, New Zealand and
// South Africa, "French" Canada's in Canada, "Spanish" Spain's in Spain, "Chinese" Traditional in Taiwan, Hong Kong and
// Macau. Empty for a language the table has no column for.
[[nodiscard]] std::string_view host_text_column(std::string_view language, std::string_view region) noexcept;
// Whether the game's fonts draw Nebula's text in `language` with this data. Nebula's text is drawn with the disc's own
// fonts only, and every release's message font holds the Latin letters, the kana and the kanji Nebula's Japanese uses
// (tools/disc_font_metrics.py checks the table against it); Korean and Chinese are drawn only where the data has the
// language (its release's font, or a language pack's in the font's place). Before the data is read, the game's own
// languages.
[[nodiscard]] bool text_language_drawn(const TextLanguage& language);
// The column Nebula's texts are in with this `language` setting; Auto, a language with no column or one the game's fonts
// do not draw (text_language_drawn): the system's, else English.
[[nodiscard]] std::string_view text_column(std::string_view language);
// The column of this session: the setting's when the game first asks (at boot), then fixed with the game's language. The
// host's own texts (its windows, menus, dialogs, setup) and the game's menus both use it; before the game has asked, the
// setting's.
[[nodiscard]] std::string text_column_for_boot();
[[nodiscard]] std::string host_text_language();

// The language the game runs in this session: the setting when the game first asks (at boot), then
// fixed, so a change made while playing never mixes two languages.
[[nodiscard]] GameLanguage game_language_for_boot();
// Whether the game has asked yet, and if so, its language.
[[nodiscard]] bool running_game_language(GameLanguage& language);
// Whether the next start would speak or play another language than this session does.
[[nodiscard]] bool language_restart_pending(const RuntimeSettings& settings);
// "auto", or the language's name in lower case, its words apart ("english", "simp_chinese") (runtime_settings.ini).
[[nodiscard]] std::string game_language_key(std::string_view language);
// "auto", "game", "xbox", "nintendo", "playstation" or "keyboard" (runtime_settings.ini; "wii" is read as "game").
[[nodiscard]] const char* button_icons_key(ButtonIcons icons) noexcept;
// "auto", "mono", "stereo", "encoded", "3.1", "5.1" or "7.1" (runtime_settings.ini audio_speakers).
[[nodiscard]] const char* speaker_choice_key(SpeakerChoice choice) noexcept;
// "authored" or "native" (runtime_settings.ini audio_profile).
[[nodiscard]] const char* sound_profile_key(SoundProfile profile) noexcept;
// "auto", "observatory", "underwater", "cave" or "open_space" (runtime_settings.ini audio_space).
[[nodiscard]] const char* sound_space_key(SoundSpace space) noexcept;
// "keep", "pause" or "mute" (runtime_settings.ini).
[[nodiscard]] const char* focus_loss_key(FocusLoss focus_loss) noexcept;
// "off", "fps" or "fps_frame_time" (runtime_settings.ini).
[[nodiscard]] const char* show_fps_key(ShowFps show_fps) noexcept;

// The host sets this while the window is in the background with FocusLoss::Mute: the game's sound is silent (master gain 0,
// ramped as any gain change) until it is cleared. Any thread; not a setting, never saved. The mixer reads background_muted()
// where it reads the master gain (native_audio.cpp).
void set_background_muted(bool muted) noexcept;
[[nodiscard]] bool background_muted() noexcept;

// The generation changes only when the input mode changes, so device queues can reject reports acquired
// under an older source.
struct RuntimeInputModeState {
    RuntimeInputMode mode = RuntimeInputMode::KeyboardMouse;
    std::uint64_t generation = 1u;
};

// The chosen input mode has nothing to play with: Controller with no controller, Wii Remote with no remote, Auto with
// nothing at all. Keyboard and mouse never reports it.
[[nodiscard]] constexpr bool input_missing(RuntimeInputMode mode, bool controller, bool wii_remote,
                                           bool keyboard_or_mouse) noexcept {
    switch (mode) {
    case RuntimeInputMode::Controller: return !controller;
    case RuntimeInputMode::RealWiimote:
    case RuntimeInputMode::WiimoteMotion: return !wii_remote;
    case RuntimeInputMode::Auto: return !controller && !wii_remote && !keyboard_or_mouse;
    case RuntimeInputMode::Phone:
    case RuntimeInputMode::KeyboardMouse: break;
    }
    return false;
}

[[nodiscard]] RuntimeSettings get_runtime_settings();
// What the sound's thread takes of them each frame: never waits for a lock or the heap.
struct SoundSettings {
    RuntimeAudioSettings audio;
    bool mono_audio = false;
};
[[nodiscard]] SoundSettings get_sound_settings() noexcept;
[[nodiscard]] RuntimeInputModeState get_runtime_input_mode_state();
// The settings as Apply or the start's file sets them: only the settings transaction and the start's loader can make the
// token (galaxy/ui/commit_token.h).
void set_runtime_settings(const RuntimeSettings& settings, const ui::CommitToken&);
// The engine's own writes, from the files galaxy/ui/commit_token.h names.
void set_runtime_settings(const RuntimeSettings& settings, ui::EngineCaller = NEBULA_ENGINE_CALLER);
// runtime_settings.ini's settings in the order the file has them (galaxy/ui/settings_keys.inc, SETTING_RUNTIME), of a
// RuntimeSettings. The controls' own lines (tune., bind., modbind.) are input_bindings.h's and mod_actions.h's.
[[nodiscard]] std::span<const settings::Descriptor> runtime_descriptors();
// runtime_settings.ini's text for these settings and controls. `mod_bindings`: the mods' own lines
// (input::mod_actions::format_settings).
[[nodiscard]] std::string runtime_settings_text(const RuntimeSettings& settings, const input::ControlsConfig& controls,
                                                std::string_view mod_bindings);
// The same for an Apply: the file's input mode stays what it names while the player has not changed it here (a file edited
// while the game runs; see save_runtime_settings_to_file), and what was written is noted once it is.
[[nodiscard]] std::string runtime_settings_text_to_apply(const RuntimeSettings& settings, const input::ControlsConfig& controls,
                                                         std::string_view mod_bindings);
void note_runtime_settings_written(const RuntimeSettings& settings);
[[nodiscard]] std::filesystem::path runtime_settings_file() noexcept;
// Missing files keep the defaults. Invalid explicit paths throw before any setting is published. A file that cannot
// be read now (another program holds it, the drive answers with an error) publishes nothing and is written by nobody
// until it has been read (read_held_runtime_settings). Gains use the C numeric locale and complete finite tokens.
// A malformed value keeps its prior or default gain.
void load_runtime_settings_from_file();
// A settings file that could not be read at its load: read here, and once it can be, its settings are taken and saves
// work again (save_runtime_settings_to_file and the menu's Apply ask first). False: it still cannot be read.
bool read_held_runtime_settings();
// Returns false on an invalid explicit path or a failed write; a bad override never redirects the save to
// the normal settings file.
[[nodiscard]] bool save_runtime_settings_to_file();
// While an input mode waits to be kept (the settings menu's question), every save writes `before`, the one that worked:
// a game ended meanwhile starts with it. nullopt: nothing waits.
void hold_unconfirmed_input_mode(std::optional<RuntimeInputMode> before);
// The folder of the settings file (--settings, else Nebula's data folder); empty when unknown.
[[nodiscard]] std::filesystem::path runtime_settings_folder() noexcept;

[[nodiscard]] const char* runtime_input_mode_name(RuntimeInputMode mode);

}  // namespace galaxy
