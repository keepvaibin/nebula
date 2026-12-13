// Player settings in runtime_settings.ini: input mode, audio gains, text speed, language, Discord status.
#pragma once

#include <filesystem>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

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

// The game's sound response (audio_dsp.h DspProfile): Authored, the console's echo lines and matrix sample for sample (the
// default), or Native, the reverb network and the device's own render. The space Native's reverb takes (audio_dsp.h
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
    SoundProfile profile = SoundProfile::Authored;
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

// What the game does while its window is not in front (another program is; Windows): goes on, pauses through its own pause menu
// (the pause button's path, so its timers stop), or goes on with its sound silent. A minimised window holds the game in every
// case, as it always has.
enum class FocusLoss : std::uint8_t { KeepRunning = 0, Pause = 1, Mute = 2 };

// The frame counter in the picture's top right corner (NebulaFrameCounter): none, the frame rate, or the frame rate and how
// long each picture took.
enum class ShowFps : std::uint8_t { Off = 0, Rate = 1, RateAndTime = 2 };

struct RuntimeSettings {
    // Auto: whatever is attached and in use.
    RuntimeInputMode input_mode = RuntimeInputMode::Auto;
    RuntimeAudioSettings audio{};
    // Steps of dialogue text revealed per frame: 1 the game's pace, 2 or 3; 4 each page at once (instant).
    unsigned text_speed = 1u;
    // Takes effect at the next start; empty: Auto.
    GameLanguage language;
    // Discord shows what the player is doing (galaxy, star, Power Stars) while Discord runs.
    bool discord_status = true;
    ButtonIcons button_icons = ButtonIcons::Auto;
    // Co-star mode: with two controllers attached, the second plays player 2.
    bool co_star = false;
    // The menus' text and everything around it, in percent; 0: as large as the screen's size calls for.
    unsigned menu_text_size = 0u;
    // What the game does when its window loses focus (runtime_settings.ini: focus_loss=keep|pause|mute).
    FocusLoss focus_loss = FocusLoss::KeepRunning;
    // The frame counter (runtime_settings.ini: show_fps=off|fps|fps_frame_time).
    ShowFps show_fps = ShowFps::Off;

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
// The language `setting` plays in with this data: itself where the data has it; else (and for Auto) the system's
// language where the data has it, else English, else the first the data has.
[[nodiscard]] GameLanguage game_language_resolved(std::string_view setting);
// The folder the game reads `language` from for the release `game_id` names (its fourth letter): the release's own
// (UsFrench for RMGE01), else the Americas', Europe's, Japan's or Korea's, else any the data has; with no folder of it
// known, the release's own name.
[[nodiscard]] std::string game_language_folder(std::string_view game_id, std::string_view language);

// The column of NebulaText.tsv (a language folder's spelling) that `language` reads in for a system of `region` (two
// letters, "CA"): French is Canada's in Canada, Spanish Spain's in Spain, Chinese Traditional in Taiwan, Hong Kong and
// Macau. Empty for a language the table has no column for.
[[nodiscard]] std::string_view host_text_column(std::string_view language, std::string_view region) noexcept;
// The column the host's own texts (its windows, menus, dialogs, setup) use: the language the game runs in once it has
// asked, else the setting; Auto, or a language with no column, the system's; else English (P-106).
[[nodiscard]] std::string host_text_language();

// The language the game runs in this session: the setting when the game first asks (at boot), then
// fixed, so a change made while playing never mixes two languages.
[[nodiscard]] GameLanguage game_language_for_boot();
// Whether the game has asked yet, and if so, its language.
[[nodiscard]] bool running_game_language(GameLanguage& language);
// "auto", or the language's name in lower case ("english", "portuguese") (runtime_settings.ini).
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
[[nodiscard]] RuntimeInputModeState get_runtime_input_mode_state();
void set_runtime_settings(const RuntimeSettings& settings);
// Missing files keep the defaults. Invalid explicit paths and read failures throw before any setting is
// published. Gains use the C numeric locale and complete finite tokens. A malformed value keeps its prior
// or default gain.
void load_runtime_settings_from_file();
// Returns false on an invalid explicit path or a failed write; a bad override never redirects the save to
// the normal settings file.
[[nodiscard]] bool save_runtime_settings_to_file();
// The folder of the settings file (--settings, else Nebula's data folder); empty when unknown.
[[nodiscard]] std::filesystem::path runtime_settings_folder() noexcept;

[[nodiscard]] const char* runtime_input_mode_name(RuntimeInputMode mode);

}  // namespace galaxy
