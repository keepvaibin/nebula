#include "galaxy/runtime_settings.h"
#include "galaxy/launch_args.h"
#include "galaxy/test_temp.h"
#include "galaxy/input_bindings.h"
#include "galaxy/wiimote_link.h"

#if defined(_WIN32)
#include "galaxy/windows_api.h"
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <cstdlib>
#include <clocale>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

// The run's --settings folder for one scope.
class ScopedSettingsFolder {
public:
    explicit ScopedSettingsFolder(const std::filesystem::path& folder) : old_(galaxy::g_launch_args.settings) {
        galaxy::g_launch_args.settings = folder;
    }
    ~ScopedSettingsFolder() { galaxy::g_launch_args.settings = old_; }
    ScopedSettingsFolder(const ScopedSettingsFolder&) = delete;
    ScopedSettingsFolder& operator=(const ScopedSettingsFolder&) = delete;

private:
    std::filesystem::path old_;
};

#if defined(_WIN32)
class ScopedNumericLocale {
public:
    ScopedNumericLocale() : old_thread_mode_(_configthreadlocale(_ENABLE_PER_THREAD_LOCALE)) {
        if (old_thread_mode_ == -1) {
            throw std::runtime_error("cannot isolate test numeric locale");
        }
        try {
            const char* previous = std::setlocale(LC_NUMERIC, nullptr);
            if (previous == nullptr) {
                throw std::runtime_error("cannot snapshot test numeric locale");
            }
            old_value_ = previous;
        } catch (...) {
            (void)_configthreadlocale(old_thread_mode_);
            throw;
        }
    }
    ~ScopedNumericLocale() {
        (void)std::setlocale(LC_NUMERIC, old_value_.c_str());
        (void)_configthreadlocale(old_thread_mode_);
    }
    ScopedNumericLocale(const ScopedNumericLocale&) = delete;
    ScopedNumericLocale& operator=(const ScopedNumericLocale&) = delete;
private:
    int old_thread_mode_;
    std::string old_value_;
#else
// The test runs on one thread: the process's numeric locale is kept and put back.
class ScopedNumericLocale {
public:
    ScopedNumericLocale() {
        const char* previous = std::setlocale(LC_NUMERIC, nullptr);
        if (previous == nullptr) {
            throw std::runtime_error("cannot snapshot test numeric locale");
        }
        old_value_ = previous;
    }
    ~ScopedNumericLocale() { (void)std::setlocale(LC_NUMERIC, old_value_.c_str()); }
    ScopedNumericLocale(const ScopedNumericLocale&) = delete;
    ScopedNumericLocale& operator=(const ScopedNumericLocale&) = delete;
private:
    std::string old_value_;
#endif
};

bool expect(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAILED: " << message << '\n';
    }
    return condition;
}

void write_text(const std::filesystem::path& path, std::string_view text) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file.write(text.data(), static_cast<std::streamsize>(text.size()));
    if (!file) {
        throw std::runtime_error("cannot write settings fixture");
    }
}

// A line after the file's: read last, so it wins over the same key earlier (or is ignored when it is not valid).
void append_text(const std::filesystem::path& path, std::string_view text) {
    std::ofstream file(path, std::ios::binary | std::ios::app);
    file.write(text.data(), static_cast<std::streamsize>(text.size()));
    if (!file) {
        throw std::runtime_error("cannot append to settings fixture");
    }
}

std::string read_text(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    return {
        std::istreambuf_iterator<char>(file),
        std::istreambuf_iterator<char>()};
}

}  // namespace

int main() {
    bool passed = true;

    const std::filesystem::path root = galaxy::test_temp_path("galaxy_runtime_settings_tests");
    std::filesystem::remove_all(root);  // left by an earlier run that had this process id
    const std::filesystem::path settings_path = root / "runtime_settings.ini";
    if (!std::filesystem::create_directory(root)) {
        std::cerr << "FAILED: fixture directory was not newly created\n";
        return 1;
    }
    const ScopedSettingsFolder settings_folder(root);

    std::filesystem::remove(settings_path);
    galaxy::load_runtime_settings_from_file();
    passed &= expect(
        galaxy::get_runtime_settings().input_mode ==
            galaxy::RuntimeInputMode::Auto,
        "missing settings default to Auto");
    static_assert(!galaxy::input_missing(galaxy::RuntimeInputMode::Phone, false, false, false));
    write_text(settings_path, "input_mode=phone\nmenu_text_size=130\ncontrols_version=2\n");
    galaxy::load_runtime_settings_from_file();
    passed &= expect(galaxy::get_runtime_settings().input_mode == galaxy::RuntimeInputMode::Phone, "file input_mode=phone loads");
    passed &= expect(galaxy::get_runtime_settings().menu_text_size == 130u, "the menu's text size loads");
    write_text(settings_path, "menu_text_size=5000\ncontrols_version=2\n");
    galaxy::load_runtime_settings_from_file();
    passed &= expect(galaxy::get_runtime_settings().menu_text_size == 200u, "a menu text size past the end is held at it");
    passed &= expect(galaxy::get_runtime_settings().device_motion == galaxy::DeviceMotionUse::Auto,
                     "a settings file without device motion means Auto: only a built-in controller");
    write_text(settings_path, "device_motion_with_controller=1\ncontrols_version=2\n");
    galaxy::load_runtime_settings_from_file();
    passed &= expect(galaxy::get_runtime_settings().device_motion == galaxy::DeviceMotionUse::On, "device_motion_with_controller=1 loads");
    passed &= expect(galaxy::save_runtime_settings_to_file(), "device motion saves");
    {
        std::ifstream saved(settings_path, std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(saved)), std::istreambuf_iterator<char>());
        passed &= expect(text.find("device_motion_with_controller=1\n") != std::string::npos, "and is kept in the file");
    }
    passed &= expect(galaxy::RuntimeSettings{}.device_motion == galaxy::DeviceMotionUse::Auto, "device motion is Auto by default");
    write_text(settings_path, "device_motion_with_controller=0\ncontrols_version=2\n");
    galaxy::load_runtime_settings_from_file();
    passed &= expect(galaxy::get_runtime_settings().device_motion == galaxy::DeviceMotionUse::Off, "a player's Off stays Off");
    write_text(settings_path, "menu_text_size=200\ncontrols_version=2\n");
    galaxy::load_runtime_settings_from_file();
    passed &= expect(galaxy::get_runtime_settings().focus_loss == galaxy::FocusLoss::KeepRunning, "focus loss keeps running by default");
    write_text(settings_path, "focus_loss=pause\ncontrols_version=2\n");
    galaxy::load_runtime_settings_from_file();
    passed &= expect(galaxy::get_runtime_settings().focus_loss == galaxy::FocusLoss::Pause, "focus_loss=pause loads");
    write_text(settings_path, "focus_loss=MUTE\ncontrols_version=2\n");
    galaxy::load_runtime_settings_from_file();
    passed &= expect(galaxy::get_runtime_settings().focus_loss == galaxy::FocusLoss::Mute, "focus_loss=mute loads, whatever the case");
    write_text(settings_path, "focus_loss=sideways\ncontrols_version=2\n");
    galaxy::load_runtime_settings_from_file();
    passed &= expect(galaxy::get_runtime_settings().focus_loss == galaxy::FocusLoss::KeepRunning, "an unknown focus_loss is the default");
    passed &= expect(std::string(galaxy::focus_loss_key(galaxy::FocusLoss::KeepRunning)) == "keep", "focus_loss key");
    passed &= expect(galaxy::get_runtime_settings().show_fps == galaxy::ShowFps::Off, "the frame counter is off by default");
    write_text(settings_path, "show_fps=fps_frame_time\ncontrols_version=2\n");
    galaxy::load_runtime_settings_from_file();
    passed &= expect(galaxy::get_runtime_settings().show_fps == galaxy::ShowFps::RateAndTime, "show_fps=fps_frame_time loads");
    write_text(settings_path, "show_fps=FPS\ncontrols_version=2\n");
    galaxy::load_runtime_settings_from_file();
    passed &= expect(galaxy::get_runtime_settings().show_fps == galaxy::ShowFps::Rate, "show_fps=fps loads, whatever the case");
    write_text(settings_path, "show_fps=always\ncontrols_version=2\n");
    galaxy::load_runtime_settings_from_file();
    passed &= expect(galaxy::get_runtime_settings().show_fps == galaxy::ShowFps::Off, "an unknown show_fps is off");
    passed &= expect(std::string(galaxy::show_fps_key(galaxy::ShowFps::Off)) == "off" &&
                         std::string(galaxy::show_fps_key(galaxy::ShowFps::Rate)) == "fps" &&
                         std::string(galaxy::show_fps_key(galaxy::ShowFps::RateAndTime)) == "fps_frame_time",
                     "show_fps keys");
    // The screenshot key: F2 for a file from before the setting, a key's name as the bindings have it, or none.
    passed &= expect(galaxy::get_runtime_settings().screenshot_key == 0x71u, "a file without screenshot_key is F2");
    const auto screenshot_key_of = [&](const char* text) {
        write_text(settings_path, std::string("screenshot_key=") + text + "\ncontrols_version=2\n");
        galaxy::load_runtime_settings_from_file();
        return static_cast<unsigned>(galaxy::get_runtime_settings().screenshot_key);
    };
    passed &= expect(screenshot_key_of("F12") == 0x7Bu, "screenshot_key=F12 loads");
    passed &= expect(screenshot_key_of("p") == 0x50u, "a letter loads, whatever the case");
    passed &= expect(screenshot_key_of("none") == 0u && screenshot_key_of("NONE") == 0u, "screenshot_key=none is no key");
    passed &= expect(screenshot_key_of("Sideways") == 0x71u, "an unknown screenshot_key is F2");
    passed &= expect(screenshot_key_of("Escape") == 0x71u && screenshot_key_of("LCtrl") == 0x71u && screenshot_key_of("F1") == 0x71u,
                     "a key that cannot take pictures is F2");
    for (const auto& [key, line] : std::initializer_list<std::pair<unsigned, const char*>>{
             {0x7Bu, "screenshot_key=F12"}, {0u, "screenshot_key=none"}, {0x71u, "screenshot_key=F2"}}) {
        galaxy::RuntimeSettings chosen = galaxy::get_runtime_settings();
        chosen.screenshot_key = static_cast<std::uint8_t>(key);
        galaxy::set_runtime_settings(chosen);
        passed &= expect(galaxy::save_runtime_settings_to_file() && read_text(settings_path).find(line) != std::string::npos,
                         (std::string("saved as ") + line).c_str());
        galaxy::load_runtime_settings_from_file();
        passed &= expect(galaxy::get_runtime_settings().screenshot_key == key, (std::string("and read again: ") + line).c_str());
    }
    galaxy::set_background_muted(true);
    passed &= expect(galaxy::background_muted(), "background mute set");
    galaxy::set_background_muted(false);
    passed &= expect(!galaxy::background_muted(), "background mute cleared");
    using Mode = galaxy::RuntimeInputMode;
    static_assert(!galaxy::input_missing(Mode::KeyboardMouse, false, false, false));
    static_assert(galaxy::input_missing(Mode::Controller, false, true, true));
    static_assert(!galaxy::input_missing(Mode::Controller, true, false, false));
    static_assert(galaxy::input_missing(Mode::RealWiimote, true, false, true));
    static_assert(!galaxy::input_missing(Mode::RealWiimote, false, true, false));
    static_assert(galaxy::input_missing(Mode::Auto, false, false, false));
    static_assert(!galaxy::input_missing(Mode::Auto, true, false, false));
    static_assert(!galaxy::input_missing(Mode::Auto, false, true, false));
    static_assert(!galaxy::input_missing(Mode::Auto, false, false, true));

    write_text(settings_path, "input_mode=auto\ncontrols_version=2\n");
    galaxy::load_runtime_settings_from_file();
    passed &= expect(
        galaxy::get_runtime_settings().input_mode ==
            galaxy::RuntimeInputMode::Auto,
        "file input_mode=auto loads");

    write_text(settings_path, "input_mode=keyboard_mouse\n");
    galaxy::load_runtime_settings_from_file();
    passed &= expect(
        galaxy::get_runtime_settings().input_mode ==
            galaxy::RuntimeInputMode::KeyboardMouse,
        "a version-1 file keeps keyboard_mouse");

    write_text(settings_path, "input_mode=keyboard_mouse\ncontrols_version=2\n");
    galaxy::load_runtime_settings_from_file();
    passed &= expect(
        galaxy::get_runtime_settings().input_mode ==
            galaxy::RuntimeInputMode::KeyboardMouse,
        "a version-2 file keeps a chosen keyboard_mouse override");

    write_text(settings_path, "input_mode=controller\n");
    append_text(settings_path, "input_mode=auto\n");
    galaxy::load_runtime_settings_from_file();
    passed &= expect(
        galaxy::get_runtime_settings().input_mode ==
            galaxy::RuntimeInputMode::Auto,
        "a later input_mode=auto replaces the mode before it");

    append_text(settings_path, "input_mode=keyboard_mouse\n");
    galaxy::load_runtime_settings_from_file();
    passed &= expect(
        galaxy::get_runtime_settings().input_mode ==
            galaxy::RuntimeInputMode::KeyboardMouse,
        "input_mode=keyboard_mouse is accepted");

    append_text(settings_path, "input_mode=controller\n");
    galaxy::load_runtime_settings_from_file();
    passed &= expect(
        galaxy::get_runtime_settings().input_mode ==
            galaxy::RuntimeInputMode::Controller,
        "input_mode=controller is accepted");

    // A choice still asked about (row 887): every write keeps the mode before it, until the question is answered.
    {
        galaxy::RuntimeSettings asked = galaxy::get_runtime_settings();
        asked.input_mode = galaxy::RuntimeInputMode::KeyboardMouse;
        const auto written = [&asked](std::string_view line) {
            return galaxy::runtime_settings_text_to_apply(asked, galaxy::input::ControlsConfig{}, "").find(line) !=
                   std::string::npos;
        };
        galaxy::hold_unconfirmed_input_mode(galaxy::RuntimeInputMode::Controller);
        passed &= expect(written("input_mode=controller\n"), "an input mode still asked about is not written");
        galaxy::note_runtime_settings_written(asked);
        passed &= expect(written("input_mode=controller\n"), "nor after a write that happened meanwhile");
        galaxy::hold_unconfirmed_input_mode(std::nullopt);
        passed &= expect(written("input_mode=keyboard_mouse\n"), "kept, the choice is written");
    }

    // Without a link to a remote (wiimote_link.h: macOS, Linux, iOS) a Wii Remote mode reads as the mode before it.
    constexpr bool kRemote = galaxy::host::wiimote_link::kBuilt;
    append_text(settings_path, "input_mode=wiimote\n");
    galaxy::load_runtime_settings_from_file();
    passed &= expect(
        galaxy::get_runtime_settings().input_mode ==
            (kRemote ? galaxy::RuntimeInputMode::RealWiimote : galaxy::RuntimeInputMode::Controller),
        "input_mode=wiimote selects the real Wii Remote source where a link is built");
    passed &= expect(
        std::string(galaxy::runtime_input_mode_name(
            galaxy::RuntimeInputMode::RealWiimote)) == "real_wiimote",
        "RuntimeInputMode::RealWiimote serializes as real_wiimote");

    write_text(settings_path, "input_mode=real_wiimote\n");
    galaxy::load_runtime_settings_from_file();
    passed &= expect(
        (galaxy::get_runtime_settings().input_mode == galaxy::RuntimeInputMode::RealWiimote) == kRemote,
        "file input_mode=real_wiimote round-trips back to RealWiimote where a link is built");

    write_text(settings_path, "input_mode=wiimote_motion\n");
    galaxy::load_runtime_settings_from_file();
    passed &= expect(
        (galaxy::get_runtime_settings().input_mode == galaxy::RuntimeInputMode::WiimoteMotion) == kRemote &&
            std::string(galaxy::runtime_input_mode_name(galaxy::RuntimeInputMode::WiimoteMotion)) == "wiimote_motion",
        "file input_mode=wiimote_motion round-trips back to WiimoteMotion where a link is built");

    galaxy::RuntimeSettings settings{};
    settings.input_mode = galaxy::RuntimeInputMode::Auto;
    galaxy::set_runtime_settings(settings);
    passed &= expect(
        galaxy::get_runtime_settings().input_mode ==
            galaxy::RuntimeInputMode::Auto,
        "direct RuntimeSettings writes keep auto");
    passed &= expect(
        std::string(galaxy::runtime_input_mode_name(
            galaxy::RuntimeInputMode::Auto)) == "auto",
        "RuntimeInputMode::Auto serializes as auto");

    const galaxy::RuntimeInputModeState generation_origin =
        galaxy::get_runtime_input_mode_state();
    galaxy::RuntimeSettings audio_only = galaxy::get_runtime_settings();
    audio_only.audio.master = 0.5f;
    galaxy::set_runtime_settings(audio_only);
    const galaxy::RuntimeInputModeState after_audio_only =
        galaxy::get_runtime_input_mode_state();
    passed &= expect(
        after_audio_only.mode == generation_origin.mode &&
            after_audio_only.generation == generation_origin.generation,
        "unrelated audio settings preserve the input-mode generation");

    write_text(
        settings_path,
        "input_mode=keyboard_mouse\n"
        "audio_master_gain=0.900\n"
        "audio_music_gain=0.800\n"
        "audio_sfx_gain=0.700\n"
        "audio_voice_gain=0.600\n"
        "audio_ambience_gain=0.500\n");
    galaxy::load_runtime_settings_from_file();
    const galaxy::RuntimeAudioSettings loaded_audio =
        galaxy::get_runtime_settings().audio;
    passed &= expect(
        loaded_audio.master == 0.9f && loaded_audio.music == 0.8f &&
            loaded_audio.sfx == 0.7f && loaded_audio.voice == 0.6f &&
            loaded_audio.ambience == 0.5f,
        "all five persisted audio gains load independently");
    passed &= expect(
        loaded_audio.wiimote_speaker == 0.0f,
        "a settings file without the Wiimote sounds key keeps them off");

    append_text(settings_path, "audio_ambience_gain=0.250\n");
    galaxy::load_runtime_settings_from_file();
    passed &= expect(
        galaxy::get_runtime_settings().audio.ambience == 0.25f,
        "the ambience gain is independent from SFX");

    write_text(settings_path, "audio_wiimote_speaker_gain=0.750\n");
    galaxy::load_runtime_settings_from_file();
    passed &= expect(
        galaxy::get_runtime_settings().audio.wiimote_speaker == 0.75f &&
            galaxy::get_runtime_settings().audio.master == 1.0f,
        "the Wiimote sounds gain loads on its own");
    append_text(settings_path, "audio_wiimote_speaker_gain=0.5\n");
    galaxy::load_runtime_settings_from_file();
    passed &= expect(
        galaxy::get_runtime_settings().audio.wiimote_speaker == 0.5f,
        "a later Wiimote sounds gain replaces the one before it");
    passed &= expect(
        galaxy::save_runtime_settings_to_file() &&
            read_text(settings_path).find("audio_wiimote_speaker_gain=0.5") != std::string::npos,
        "the Wiimote sounds gain is saved with the other audio settings");

    // The sound profile (audio_dsp.h): Native, Auto and speakers by default; each choice written reads back; an unknown
    // word leaves the default.
    write_text(settings_path, "audio_master_gain=1\n");
    galaxy::load_runtime_settings_from_file();
    passed &= expect(galaxy::get_runtime_settings().audio.profile == galaxy::SoundProfile::Native &&
                         galaxy::get_runtime_settings().audio.space == galaxy::SoundSpace::Auto &&
                         !galaxy::get_runtime_settings().audio.headphones,
                     "the sound profile is Native, its space Auto, on speakers, by default");
    write_text(settings_path, "audio_profile=authored\naudio_space=open_space\naudio_headphones=1\n");
    galaxy::load_runtime_settings_from_file();
    passed &= expect(galaxy::get_runtime_settings().audio.profile == galaxy::SoundProfile::Authored &&
                         galaxy::get_runtime_settings().audio.space == galaxy::SoundSpace::OpenSpace &&
                         galaxy::get_runtime_settings().audio.headphones,
                     "the Authored profile, a fixed space and headphones read from the file");
    {
        const bool saved = galaxy::save_runtime_settings_to_file();
        const std::string written = read_text(settings_path);
        passed &= expect(saved && written.find("audio_profile=authored\n") != std::string::npos &&
                             written.find("audio_space=open_space\n") != std::string::npos &&
                             written.find("audio_headphones=1\n") != std::string::npos,
                         "the sound profile, space and headphones are written back");
    }
    write_text(settings_path, "audio_profile=loud\naudio_space=hall\n");
    galaxy::load_runtime_settings_from_file();
    passed &= expect(galaxy::get_runtime_settings().audio.profile == galaxy::SoundProfile::Native &&
                         galaxy::get_runtime_settings().audio.space == galaxy::SoundSpace::Auto,
                     "an unknown profile or space word leaves the default");

    // A newer build's settings, of any kind, stay in the file this build writes; the last of two is the one kept.
    write_text(settings_path, "video_hologram=1\naudio_master_gain=0.5\nvideo_hologram=on, twice\nbind.hoverpad.jump=pad:south\n# a note\n");
    galaxy::load_runtime_settings_from_file();
    {
        const bool saved = galaxy::save_runtime_settings_to_file();
        const std::string written = read_text(settings_path);
        passed &= expect(saved && written.find("\nvideo_hologram=on, twice\n") != std::string::npos &&
                             written.find("video_hologram=1") == std::string::npos &&
                             written.find("\nbind.hoverpad.jump=pad:south\n") != std::string::npos &&
                             written.find("audio_master_gain=0.5") != std::string::npos,
                         "settings this build does not know are written back");
        passed &= expect(galaxy::get_sound_settings().audio == galaxy::get_runtime_settings().audio,
                         "the sound thread's copy is the settings'");
    }
    write_text(settings_path, "audio_master_gain=1\n");
    galaxy::load_runtime_settings_from_file();
    {
        const bool saved = galaxy::save_runtime_settings_to_file();
        passed &= expect(saved && read_text(settings_path).find("hologram") == std::string::npos,
                         "a file without them brings none back");
    }

    // Speakers (the surround law, test 11): the old audio_sound_output is read once into audio_speakers and never
    // written again; a stored choice reads back.
    struct OldOutput {
        const char* file;
        galaxy::SpeakerChoice speakers;
        const char* written;
    };
    const OldOutput old_outputs[] = {
        {"audio_sound_output=mono\n", galaxy::SpeakerChoice::Mono, "audio_speakers=mono\n"},
        {"audio_sound_output=surround\n", galaxy::SpeakerChoice::Encoded, "audio_speakers=encoded\n"},
        {"audio_sound_output=stereo\n", galaxy::SpeakerChoice::Auto, "audio_speakers=auto\n"},
        {"audio_master_gain=1\n", galaxy::SpeakerChoice::Auto, "audio_speakers=auto\n"},
    };
    for (const OldOutput& old : old_outputs) {
        write_text(settings_path, old.file);
        galaxy::load_runtime_settings_from_file();
        passed &= expect(galaxy::get_runtime_settings().audio.speakers == old.speakers,
                         "an old sound output (or none) gives its Speakers value");
        const bool saved = galaxy::save_runtime_settings_to_file();
        const std::string written = read_text(settings_path);
        passed &= expect(saved && written.find(old.written) != std::string::npos &&
                             written.find("audio_sound_output") == std::string::npos,
                         "the file then written has audio_speakers and no audio_sound_output");
    }
    const galaxy::SpeakerChoice stored[] = {galaxy::SpeakerChoice::Auto,     galaxy::SpeakerChoice::Mono,
                                            galaxy::SpeakerChoice::Stereo,   galaxy::SpeakerChoice::Encoded,
                                            galaxy::SpeakerChoice::Layout31, galaxy::SpeakerChoice::Layout51,
                                            galaxy::SpeakerChoice::Layout71};
    for (const galaxy::SpeakerChoice choice : stored) {
        galaxy::RuntimeSettings chosen = galaxy::get_runtime_settings();
        chosen.audio.speakers = choice;
        galaxy::set_runtime_settings(chosen);
        passed &= expect(galaxy::save_runtime_settings_to_file(), "the speakers choice is saved");
        galaxy::set_runtime_settings(galaxy::RuntimeSettings{});
        galaxy::load_runtime_settings_from_file();
        passed &= expect(galaxy::get_runtime_settings().audio.speakers == choice, "a stored speakers choice reads back");
    }

    galaxy::RuntimeSettings invalid_audio = galaxy::get_runtime_settings();
    invalid_audio.audio.master = -1.0f;
    invalid_audio.audio.music = 2.0f;
    invalid_audio.audio.sfx = std::numeric_limits<float>::quiet_NaN();
    galaxy::set_runtime_settings(invalid_audio);
    const galaxy::RuntimeAudioSettings sanitized_audio =
        galaxy::get_runtime_settings().audio;
    passed &= expect(
        sanitized_audio.master == 0.0f && sanitized_audio.music == 2.0f &&
            sanitized_audio.sfx == 1.0f,
        "direct audio-setting writes clamp or repair invalid gains");

    galaxy::RuntimeSettings controller_settings = audio_only;
    const galaxy::RuntimeInputModeState before_controller = galaxy::get_runtime_input_mode_state();
    controller_settings.input_mode = galaxy::RuntimeInputMode::Controller;
    galaxy::set_runtime_settings(controller_settings);
    const galaxy::RuntimeInputModeState after_controller =
        galaxy::get_runtime_input_mode_state();
    passed &= expect(
        after_controller.mode == galaxy::RuntimeInputMode::Controller &&
            after_controller.generation == before_controller.generation + 1u &&
            galaxy::get_runtime_settings().input_mode == after_controller.mode,
        "actual input-mode change advances one coherent generation");

    controller_settings.audio.voice = 0.25f;
    galaxy::set_runtime_settings(controller_settings);
    const galaxy::RuntimeInputModeState after_same_controller =
        galaxy::get_runtime_input_mode_state();
    passed &= expect(
        after_same_controller.mode == galaxy::RuntimeInputMode::Controller &&
            after_same_controller.generation == after_controller.generation,
        "same-mode settings write does not advance the input generation");

    controller_settings.input_mode = galaxy::RuntimeInputMode::Auto;
    galaxy::set_runtime_settings(controller_settings);
    const galaxy::RuntimeInputModeState after_sanitized_auto =
        galaxy::get_runtime_input_mode_state();
    passed &= expect(
        after_sanitized_auto.mode == galaxy::RuntimeInputMode::Auto &&
            after_sanitized_auto.generation == after_controller.generation + 1u &&
            galaxy::get_runtime_settings().input_mode ==
                after_sanitized_auto.mode,
        "auto transition advances exactly one coherent generation");

    write_text(settings_path, "sentinel=old\n");
#if defined(_WIN32)
    HANDLE locked = CreateFileW(
        settings_path.c_str(),
        GENERIC_READ,
        FILE_SHARE_READ,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    passed &= expect(
        locked != INVALID_HANDLE_VALUE,
        "runtime settings destination can be locked for failure injection");
    passed &= expect(
        !galaxy::save_runtime_settings_to_file() &&
            read_text(settings_path) == "sentinel=old\n",
        "runtime settings replace failure preserves the complete old file");
    if (locked != INVALID_HANDLE_VALUE) {
        (void)CloseHandle(locked);
    }
#else
    // A folder that cannot be written to: the new file cannot be made beside the old one (root may write anyway).
    if (geteuid() != 0) {
        const std::string folder = settings_path.parent_path().string();
        passed &= expect(chmod(folder.c_str(), 0555) == 0, "the settings folder can be made read-only");
        passed &= expect(
            !galaxy::save_runtime_settings_to_file() &&
                read_text(settings_path) == "sentinel=old\n",
            "runtime settings replace failure preserves the complete old file");
        (void)chmod(folder.c_str(), 0755);
    } else {
        std::cout << "SKIP: a read-only folder does not stop root\n";
    }
#endif
    passed &= expect(
        galaxy::save_runtime_settings_to_file() &&
            read_text(settings_path).find("input_mode=auto") !=
                std::string::npos &&
            read_text(settings_path).find("controls_version=" + std::to_string(galaxy::input::kControlsVersion)) !=
                std::string::npos &&
            read_text(settings_path).find("audio_ambience_gain=") !=
                std::string::npos,
        "runtime settings atomically replace the destination with ambience persistence after recovery");
    std::size_t temp_count = 0u;
    for (const auto& entry : std::filesystem::directory_iterator(root)) {
        if (entry.path().filename().wstring().find(L".tmp.") !=
            std::wstring::npos) {
            ++temp_count;
        }
    }
    passed &= expect(
        temp_count == 0u,
        "runtime settings leave no sibling temporary after failure/recovery");

    for (const char* invalid : {"0.25junk", "1e999", "1e-999", "nan", "inf", "0,5"}) {
        write_text(settings_path, "audio_master_gain=0.75\n");
        append_text(settings_path, std::string("audio_master_gain=") + invalid + "\n");
        galaxy::load_runtime_settings_from_file();
        passed &= expect(
            galaxy::get_runtime_settings().audio.master == 0.75f,
            "malformed/range-error gain preserves the valid file value");
    }
    for (const char* valid : {"+0.5", "0x1p-1", "5e-1", " .5 "}) {
        append_text(settings_path, std::string("audio_master_gain=") + valid + "\n");
        galaxy::load_runtime_settings_from_file();
        passed &= expect(
            galaxy::get_runtime_settings().audio.master == 0.5f,
            "complete C-locale decimal/hex/exponent/sign gain is accepted");
    }

    {
        const ScopedNumericLocale locale_scope;
        bool comma_locale = false;
        for (const char* candidate : {"de-DE", "German_Germany.1252", "fr-FR", "de_DE.UTF-8", "fr_FR.UTF-8", "de_DE"}) {
            if (std::setlocale(LC_NUMERIC, candidate) != nullptr) {
                comma_locale = true;
                break;
            }
        }
        if (comma_locale) {
            write_text(settings_path, "audio_master_gain=0.900\n");
            galaxy::load_runtime_settings_from_file();
            passed &= expect(
                galaxy::get_runtime_settings().audio.master == 0.9f,
                "saved decimal gain is independent of the current comma numeric locale");
        } else {
            std::cout << "SKIP: comma numeric locale unavailable\n";
        }
    }

    write_text(settings_path, "\xEF\xBB\xBF" "audio_master_gain=0.625");
    galaxy::load_runtime_settings_from_file();
    passed &= expect(
        galaxy::get_runtime_settings().audio.master == 0.625f,
        "UTF-8 BOM and a final complete record without newline are accepted");

    write_text(
        settings_path,
        "#" + std::string(510u, 'x') +
            "audio_master_gain=0\ninput_mode=controller\n");
    galaxy::load_runtime_settings_from_file();
    passed &= expect(
        galaxy::get_runtime_settings().audio.master == 1.0f &&
            galaxy::get_runtime_settings().input_mode == galaxy::RuntimeInputMode::Controller,
        "a long comment is one record, not an injected continuation setting");

    // A file with a NUL byte or a line over 4096 bytes is set aside as "<name>.unreadable" and the start goes on with
    // defaults: nothing from before the bad line is published, and the player's file stays on disk.
    std::filesystem::path aside = settings_path;
    aside += ".unreadable";
    const auto before_unreadable = galaxy::get_runtime_input_mode_state();
    std::string corrupt = "input_mode=real_wiimote\naudio_master_gain=0.25";
    corrupt.push_back('\0');
    corrupt += "\n";
    write_text(settings_path, corrupt);
    bool corrupt_loaded = true;
    try {
        galaxy::load_runtime_settings_from_file();
    } catch (const std::exception&) {
        corrupt_loaded = false;
    }
    const auto after_unreadable = galaxy::get_runtime_input_mode_state();
    passed &= expect(
        corrupt_loaded && after_unreadable.mode == galaxy::RuntimeInputMode::Auto &&
            after_unreadable.generation == before_unreadable.generation + 1u &&
            galaxy::get_runtime_settings().audio.master == 1.0f,
        "a settings file with a NUL byte gives the defaults, not a partly parsed source");
    passed &= expect(
        !std::filesystem::exists(settings_path) && read_text(aside) == corrupt,
        "the unreadable file is kept as .unreadable");

    const std::string overlong = "input_mode=real_wiimote\n" + std::string(4097u, '#');
    write_text(settings_path, overlong);
    bool overlong_loaded = true;
    try {
        galaxy::load_runtime_settings_from_file();
    } catch (const std::exception&) {
        overlong_loaded = false;
    }
    passed &= expect(
        overlong_loaded && galaxy::get_runtime_input_mode_state().mode == galaxy::RuntimeInputMode::Auto &&
            galaxy::get_runtime_input_mode_state().generation == after_unreadable.generation &&
            !std::filesystem::exists(settings_path) && read_text(aside) == overlong,
        "an overlong line gives the defaults and replaces the older .unreadable file");

    // A mode every platform takes: a real Wii Remote is read only where its link is built.
    write_text(settings_path, "input_mode=controller\n");
#if defined(_WIN32)
    HANDLE unreadable = CreateFileW(
        settings_path.c_str(), GENERIC_READ, 0u, nullptr, OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL, nullptr);
    passed &= expect(unreadable != INVALID_HANDLE_VALUE, "settings read failure fixture is locked");
    const bool fixture = unreadable != INVALID_HANDLE_VALUE;
#else
    // A file that cannot be opened for reading (root reads it anyway).
    const bool fixture = geteuid() != 0 && chmod(settings_path.string().c_str(), 0) == 0;
    if (!fixture) {
        std::cout << "SKIP: an unreadable file cannot be made here\n";
    }
#endif
    if (fixture) {
        // A file another program holds: the game goes on with what it has, and writes nothing over the file.
        bool load_threw = false;
        try {
            galaxy::load_runtime_settings_from_file();
        } catch (const std::exception&) {
            load_threw = true;
        }
        const bool saved_while_held = galaxy::save_runtime_settings_to_file();
#if defined(_WIN32)
        (void)CloseHandle(unreadable);
#else
        (void)chmod(settings_path.string().c_str(), 0644);
#endif
        passed &= expect(
            !load_threw && !saved_while_held && read_text(settings_path) == "input_mode=controller\n" &&
                galaxy::get_runtime_input_mode_state().generation == after_unreadable.generation,
            "a held settings file does not stop the game, keeps the prior settings and is not written");
        // Once it can be read, the player's settings are taken and saves work again.
        passed &= expect(
            galaxy::save_runtime_settings_to_file() &&
                galaxy::get_runtime_input_mode_state().mode == galaxy::RuntimeInputMode::Controller &&
                read_text(settings_path).find("input_mode=controller") != std::string::npos,
            "a settings file let go is read before the next save, and keeps the player's choice");
        galaxy::load_runtime_settings_from_file();
    }

    const auto before_invalid = galaxy::get_runtime_input_mode_state();
    galaxy::RuntimeSettings invalid_mode = galaxy::get_runtime_settings();
    invalid_mode.input_mode = static_cast<galaxy::RuntimeInputMode>(99u);
    galaxy::set_runtime_settings(invalid_mode);
    const auto sanitized_mode = galaxy::get_runtime_input_mode_state();
    passed &= expect(
        sanitized_mode.mode == galaxy::RuntimeInputMode::KeyboardMouse &&
            sanitized_mode.generation == before_invalid.generation + 1u,
        "invalid direct input mode becomes one coherent keyboard and mouse transition");
    galaxy::set_runtime_settings(invalid_mode);
    passed &= expect(
        galaxy::get_runtime_input_mode_state().generation == sanitized_mode.generation,
        "repeated invalid direct mode does not invent more transitions");

    galaxy::RuntimeSettings fractional = galaxy::get_runtime_settings();
    fractional.audio.master = 0.0004f;
    fractional.audio.music = 0.12345679f;
    galaxy::set_runtime_settings(fractional);
    if (galaxy::save_runtime_settings_to_file()) {
        galaxy::load_runtime_settings_from_file();
        passed &= expect(
            galaxy::get_runtime_settings().audio.master == fractional.audio.master &&
                galaxy::get_runtime_settings().audio.music == fractional.audio.music,
            "finite direct gains round-trip without three-decimal truncation");
    } else {
        passed &= expect(false, "fractional settings fixture saves");
    }

    {
        const auto unicode_folder = root / std::filesystem::path(u8"\u6e38\u620f");
        std::filesystem::create_directories(unicode_folder);
        const auto unicode_path = unicode_folder / "runtime_settings.ini";
        write_text(unicode_path, "audio_master_gain=0.375\n");
        const ScopedSettingsFolder unicode_settings(unicode_folder);
        galaxy::load_runtime_settings_from_file();
        passed &= expect(
            galaxy::get_runtime_settings().audio.master == 0.375f &&
                galaxy::save_runtime_settings_to_file() && std::filesystem::exists(unicode_path),
            "a Unicode settings folder keeps the actual destination");
    }

    {
        // No fixed path length: a folder past the old 260-character limit is a path like any other (two names, each
        // under the 255 characters a name may have on every file system).
        const ScopedSettingsFolder long_settings(root / std::string(150u, 'x') / std::string(150u, 'y'));
        bool long_override_read = true;
        try {
            galaxy::load_runtime_settings_from_file();
        } catch (const std::exception&) {
            long_override_read = false;
        }
        passed &= expect(long_override_read, "a settings path past 260 characters is read");
    }

    {
        write_text(settings_path, "input_mode=controller\n");
        galaxy::load_runtime_settings_from_file();
        galaxy::RuntimeSettings changed = galaxy::get_runtime_settings();
        changed.input_mode = galaxy::RuntimeInputMode::Auto;
        galaxy::set_runtime_settings(changed);
        passed &= expect(galaxy::save_runtime_settings_to_file() &&
                read_text(settings_path).find("input_mode=auto\n") != std::string::npos,
            "an input source chosen in the game is saved");
    }

    write_text(settings_path, "text_speed=3\n");
    galaxy::load_runtime_settings_from_file();
    passed &= expect(galaxy::get_runtime_settings().text_speed == 3u, "text speed 3x loads");
    write_text(settings_path, "text_speed=4\n");
    galaxy::load_runtime_settings_from_file();
    passed &= expect(galaxy::get_runtime_settings().text_speed == 4u, "instant text loads");
    write_text(settings_path, "text_speed=9\n");
    galaxy::load_runtime_settings_from_file();
    passed &= expect(galaxy::get_runtime_settings().text_speed == 1u, "an unknown text speed keeps the game's pace");
    append_text(settings_path, "text_speed=2\n");
    galaxy::load_runtime_settings_from_file();
    passed &= expect(galaxy::get_runtime_settings().text_speed == 2u, "a later text speed replaces the one before it");
    passed &= expect(
        galaxy::save_runtime_settings_to_file() &&
            read_text(settings_path).find("text_speed=2") != std::string::npos,
        "text speed is saved with the other settings");

    using galaxy::ButtonIcons;
    write_text(settings_path, "button_icons=playstation\n");
    galaxy::load_runtime_settings_from_file();
    passed &= expect(galaxy::get_runtime_settings().button_icons == ButtonIcons::PlayStation, "PlayStation icons load");
    write_text(settings_path, "button_icons=wii\n");
    galaxy::load_runtime_settings_from_file();
    passed &= expect(galaxy::get_runtime_settings().button_icons == ButtonIcons::Game, "the old key 'wii' loads as the game's icons");
    write_text(settings_path, "button_icons=sega\n");
    galaxy::load_runtime_settings_from_file();
    passed &= expect(galaxy::get_runtime_settings().button_icons == ButtonIcons::Auto, "an unknown icon style is Auto");
    {
        galaxy::RuntimeSettings chosen = galaxy::get_runtime_settings();
        chosen.button_icons = ButtonIcons::Nintendo;
        galaxy::set_runtime_settings(chosen);
    }
    passed &= expect(
        galaxy::save_runtime_settings_to_file() &&
            read_text(settings_path).find("button_icons=nintendo") != std::string::npos,
        "the icon style is saved with the other settings");

    using galaxy::GameLanguage;
    write_text(settings_path, "language=french\n");
    galaxy::load_runtime_settings_from_file();
    passed &= expect(galaxy::get_runtime_settings().language == "French", "French loads");
    write_text(settings_path, "language=SPANISH\n");
    galaxy::load_runtime_settings_from_file();
    passed &= expect(galaxy::get_runtime_settings().language == "Spanish", "a language name in any case loads");
    write_text(settings_path, "language=german\n");
    galaxy::load_runtime_settings_from_file();
    passed &= expect(galaxy::get_runtime_settings().language == "German", "German loads");
    // P-234: a language is a name, so one only content adds is kept as chosen (it plays as Auto while no folder has it).
    write_text(settings_path, "language=portuguese\n");
    galaxy::load_runtime_settings_from_file();
    passed &= expect(galaxy::get_runtime_settings().language == "Portuguese", "a language only content adds loads by name");
    write_text(settings_path, "language=k1ingon\n");
    galaxy::load_runtime_settings_from_file();
    passed &= expect(galaxy::get_runtime_settings().language.empty(), "a name no folder could have is Auto");
    write_text(settings_path, "text_speed=2\n");
    galaxy::load_runtime_settings_from_file();
    passed &= expect(galaxy::get_runtime_settings().language.empty(), "no language set is Auto");
    append_text(settings_path, "language=french\n");
    galaxy::load_runtime_settings_from_file();
    passed &= expect(galaxy::get_runtime_settings().language == "French", "a language after other keys loads");
    passed &= expect(
        galaxy::save_runtime_settings_to_file() &&
            read_text(settings_path).find("language=french") != std::string::npos,
        "language is saved with the other settings");
    galaxy::RuntimeSettings odd = galaxy::get_runtime_settings();
    odd.language = "Fr3nch";
    galaxy::set_runtime_settings(odd);
    passed &= expect(galaxy::get_runtime_settings().language.empty(), "a name no folder could have is replaced by Auto");

    // The game's first question fixes the language for the session.
    GameLanguage running{};
    passed &= expect(!galaxy::running_game_language(running), "no language is fixed before the game asks");
    galaxy::RuntimeSettings spanish = galaxy::get_runtime_settings();
    spanish.language = "Spanish";
    galaxy::set_runtime_settings(spanish);
    passed &= expect(galaxy::game_language_for_boot() == "Spanish", "the game starts in the chosen language");
    galaxy::RuntimeSettings french = galaxy::get_runtime_settings();
    french.language = "French";
    galaxy::set_runtime_settings(french);
    passed &= expect(galaxy::language_restart_pending(french) && !galaxy::language_restart_pending(spanish), "which waits for a restart");
    {
        galaxy::RuntimeSettings other = spanish;
        other.language = "Korean";
        other.story_language = "Spanish";
        passed &= expect(galaxy::language_restart_pending(other), "the menus' language alone waits for one too");
        passed &= expect(galaxy::text_column_for_boot() == galaxy::host_text_language() &&
                             galaxy::text_column_for_boot().ends_with("Spanish"),
                         "the session keeps its column");
    }
    passed &= expect(galaxy::game_language_for_boot() == "Spanish" && galaxy::running_game_language(running) &&
                         running == "Spanish" && galaxy::get_runtime_settings().language == "French",
                     "a change while playing is saved but the session keeps its language");

    // Each release offers its own languages; a language it has not plays as Auto does.
    const std::string europe[] = {"EuEnglish", "EuGerman", "EuFrench", "EuSpanish", "EuItalian", "HomeButton2"};
    galaxy::set_game_languages(europe);
    passed &= expect(galaxy::game_language_available("German") && galaxy::game_language_available("Italian") &&
                         !galaxy::game_language_available("Dutch") && !galaxy::game_language_available("Japanese") &&
                         !galaxy::game_language_available("") && !galaxy::game_language_available("Button"),
                     "Europe's release offers its five languages");
    passed &= expect(galaxy::game_languages() == std::vector<GameLanguage>{"English", "German", "French", "Spanish", "Italian"},
                     "the settings offer them in the game's order");
    passed &= expect(galaxy::game_language_resolved("Italian") == "Italian", "a language the game has plays as chosen");
    passed &= expect(galaxy::game_language_available(galaxy::game_language_resolved("Dutch")) &&
                         galaxy::game_language_resolved("Dutch") == galaxy::game_language_resolved(""),
                     "a language the game lacks plays as Auto does, in one the game has");
    passed &= expect(galaxy::game_language_folder("RMGP01", "French") == "EuFrench" &&
                         galaxy::game_language_folder("RMGP01", "English") == "EuEnglish",
                     "Europe's release reads its own folders");
    const std::string japan[] = {"JpJapanese"};
    galaxy::set_game_languages(japan);
    passed &= expect(galaxy::game_language_resolved("") == "Japanese" && galaxy::game_language_resolved("English") == "Japanese",
                     "Japan's release plays in Japanese whatever is chosen");
    const std::string usa[] = {"UsEnglish", "UsFrench", "UsSpanish"};
    galaxy::set_game_languages(usa);
    passed &= expect(galaxy::game_language_resolved("French") == "French" &&
                         galaxy::game_language_available(galaxy::game_language_resolved("German")),
                     "North America's release plays its languages, and German as Auto does");
    passed &= expect(galaxy::game_language_folder("RMGE01", "English") == "UsEnglish" &&
                         galaxy::game_language_folder("RMGE01", "Spanish") == "UsSpanish",
                     "North America's release reads its own folders");

    // P-106: the host's own texts read the column of the language, in the system's region where the table has two.
    passed &= expect(galaxy::host_text_column("English", "GB") == "EuEnglish" && galaxy::host_text_column("English", "IN") == "UsEnglish" &&
                         galaxy::host_text_column("english", "US") == "UsEnglish" && galaxy::host_text_column("german", "AT") == "EuGerman" &&
                         galaxy::host_text_column("Japanese", "") == "JpJapanese",
                     "a language the host table has: its column");
    passed &= expect(galaxy::host_text_column("French", "CA") == "UsFrench" && galaxy::host_text_column("French", "FR") == "EuFrench" &&
                         galaxy::host_text_column("Spanish", "ES") == "EuSpanish" &&
                         galaxy::host_text_column("Spanish", "MX") == "UsSpanish",
                     "French and Spanish in the system's region");
    passed &= expect(galaxy::host_text_column("Chinese", "TW") == "TwTradChinese" &&
                         galaxy::host_text_column("Chinese", "HK") == "TwTradChinese" &&
                         galaxy::host_text_column("Chinese", "CN") == "CnSimpChinese" &&
                         galaxy::host_text_column("TradChinese", "CN") == "TwTradChinese",
                     "Chinese: Traditional where it is written so, or chosen so");
    passed &= expect(galaxy::host_text_column("Russian", "RU").empty() && galaxy::host_text_column("", "US").empty(),
                     "no column: none (the system's language, then English)");
    {
        const std::string column = galaxy::host_text_language();
        passed &= expect(std::any_of(std::begin(galaxy::kTextLanguages), std::end(galaxy::kTextLanguages),
                                     [&column](const galaxy::TextLanguage& language) { return language.column == column; }),
                         "the host's language is always one of the table's columns");
    }
    {
        // The systems' names: the script first, then the region.
        struct Case {
            std::string_view locale, language, region, column;
        };
        static constexpr Case kCases[] = {
            {"zh-Hant", "TradChinese", "", "TwTradChinese"},        {"zh-Hans", "SimpChinese", "", "CnSimpChinese"},
            {"zh-Hant-TW", "TradChinese", "TW", "TwTradChinese"},   {"zh-Hant-CN", "TradChinese", "CN", "TwTradChinese"},
            {"zh-Hans-HK", "SimpChinese", "HK", "CnSimpChinese"},   {"zh_TW.UTF-8", "TradChinese", "TW", "TwTradChinese"},
            {"zh-HK", "TradChinese", "HK", "TwTradChinese"},        {"zh_CN.GB18030", "SimpChinese", "CN", "CnSimpChinese"},
            {"zh", "SimpChinese", "", "CnSimpChinese"},             {"zh-CHT", "TradChinese", "", "TwTradChinese"},
            {"yue-Hant-HK", "TradChinese", "HK", "TwTradChinese"},  {"fr-CA", "French", "CA", "UsFrench"},
            {"fr_BE@euro", "French", "BE", "EuFrench"},             {"es-419", "Spanish", "419", "UsSpanish"},
            {"es-ES", "Spanish", "ES", "EuSpanish"},                {"en_GB.UTF-8", "English", "GB", "EuEnglish"},
            {"pt-BR", "Portuguese", "BR", "UsPortuguese"},          {"ko-KR", "Korean", "KR", "KrKorean"},
            {"ja", "Japanese", "", "JpJapanese"},                   {"uz-Latn-UZ", "", "UZ", ""},
            {"ru-RU", "Russian", "RU", ""},                         {"C.UTF-8", "", "", ""},
            {"POSIX", "", "", ""},                                  {"", "", "", ""},
        };
        for (const Case& one : kCases) {
            const galaxy::SystemLanguage read = galaxy::read_locale(one.locale);
            passed &= expect(read.language == one.language && read.region == one.region &&
                                 galaxy::host_text_column(read.language, read.region) == one.column,
                             std::string("the system's \"").append(one.locale).append("\" is ").append(one.column).c_str());
        }
    }
    {
        // All 14 can be chosen with each disc, are saved, and come back: the menus in that column where the disc's fonts
        // draw it (Korean and Chinese only with data that has them), the story in what the disc has.
        const std::vector<std::vector<std::string>> discs = {{"UsEnglish", "UsFrench", "UsSpanish"},
                                                             {"EuEnglish", "EuFrench", "EuGerman", "EuItalian", "EuSpanish"},
                                                             {"JpJapanese"}, {"KrKorean"}};
        for (const std::vector<std::string>& disc : discs) {
            galaxy::set_game_languages(disc);
            for (const galaxy::TextLanguage& language : galaxy::kTextLanguages) {
                galaxy::RuntimeSettings chosen = galaxy::get_runtime_settings();
                chosen.language = language.name;
                chosen.story_language.clear();
                galaxy::set_runtime_settings(chosen);
                passed &= expect(galaxy::save_runtime_settings_to_file(), "the language is written");
                galaxy::set_runtime_settings(galaxy::RuntimeSettings{});
                galaxy::load_runtime_settings_from_file();
                const galaxy::RuntimeSettings back = galaxy::get_runtime_settings();
                const std::string name(language.name);
                passed &= expect(back.language == language.name && back.story_language.empty(), (name + " comes back").c_str());
                const bool own_script = language.game == "Korean" || language.game == "SimpChinese" || language.game == "TradChinese";
                const bool drawn = !own_script || (disc[0] == "KrKorean" && language.game == "Korean");
                passed &= expect(galaxy::text_language_drawn(language) == drawn, (name + ": drawn where the disc's fonts have it").c_str());
                passed &= expect(galaxy::text_column(back.language) == (drawn ? language.column : galaxy::text_column("")),
                                 (name + ": its own column where it is drawn, else Auto's").c_str());
                const GameLanguage story = galaxy::story_language_resolved(back.language, back.story_language);
                const char* const release = disc[0][0] == 'E' ? "RMGP01" : disc[0][0] == 'J' ? "RMGJ01" : disc[0][0] == 'K' ? "RMGK01" : "RMGE01";
                const std::string folder = galaxy::game_language_folder(release, story);
                passed &= expect(std::find(disc.begin(), disc.end(), folder) != disc.end(), (name + ": the story from a folder the disc has").c_str());
                passed &= expect(!galaxy::game_language_available(language.game) || story == language.game,
                                 (name + ": the story in it where the disc has it").c_str());
            }
        }
        galaxy::set_game_languages(discs[1]);
        passed &= expect(galaxy::story_language_resolved("Korean", "German") == "German" &&
                             galaxy::story_language_resolved("German", "Korean") == "German" &&
                             galaxy::story_language_resolved("FrenchCanada", "") == "French",
                         "the story's own choice where the disc has it, else the one that fits the menus");
        galaxy::set_game_languages(std::vector<std::string>{"EuEnglish", "CnChinese"});
        passed &= expect(galaxy::story_language_resolved("TradChinese", "") == "Chinese", "a pack's one Chinese serves both scripts");
        passed &= expect(galaxy::text_column("TradChinese") == "TwTradChinese" && galaxy::text_column("SimpChinese") == "CnSimpChinese",
                         "and its font draws Nebula's text in both");
        write_text(settings_path, "language=simp_chinese\nstory_language=english\n");
        galaxy::load_runtime_settings_from_file();
        passed &= expect(galaxy::get_runtime_settings().language == "SimpChinese" && galaxy::get_runtime_settings().story_language == "English",
                         "the two languages load by name");
        write_text(settings_path, "language=tradchinese\nstory_language=_\n");
        galaxy::load_runtime_settings_from_file();
        passed &= expect(galaxy::get_runtime_settings().language == "TradChinese" && galaxy::get_runtime_settings().story_language.empty(),
                         "a name as one word loads; a name of no letters does not");
        galaxy::set_runtime_settings(galaxy::RuntimeSettings{});
    }

    // P-234: a language a pack or mod adds is one more name in the list, read from its own folder; a release's own
    // folder of a language goes before another release's.
    const std::string added[] = {"UsEnglish", "UsFrench", "EuPortuguese", "EuEnglish", "KrKorean"};
    galaxy::set_game_languages(added);
    passed &= expect(galaxy::game_languages() == std::vector<GameLanguage>{"English", "French", "Korean", "Portuguese"},
                     "the game's languages, then the added ones by name");
    passed &= expect(galaxy::game_language_resolved("Portuguese") == "Portuguese" &&
                         galaxy::game_language_resolved("portuguese") == "Portuguese",
                     "an added language plays as chosen, spelled as its folder");
    passed &= expect(galaxy::game_language_folder("RMGE01", "Portuguese") == "EuPortuguese" &&
                         galaxy::game_language_folder("RMGE01", "English") == "UsEnglish" &&
                         galaxy::game_language_folder("RMGP01", "English") == "EuEnglish" &&
                         galaxy::game_language_folder("RMGJ01", "Korean") == "KrKorean",
                     "each language from its folder, the release's own first");
    passed &= expect(galaxy::folder_language("EuPortuguese") == "Portuguese" && galaxy::folder_language("HomeButton2").empty() &&
                         galaxy::folder_language("Us").empty(),
                     "a language folder names its language; other folders none");
    write_text(settings_path, "language=auto\n");
    galaxy::load_runtime_settings_from_file();
    passed &= expect(galaxy::save_runtime_settings_to_file() &&
                         read_text(settings_path).find("language=auto") != std::string::npos,
                     "Auto is saved as auto");

    std::filesystem::remove_all(root);

    if (!passed) {
        return 1;
    }
    std::cout << "Runtime settings tests passed\n";
    return 0;
}
