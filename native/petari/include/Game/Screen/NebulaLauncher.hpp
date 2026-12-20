#pragma once

// Launcher mode's home screen (the host's NEBULA_HOME_MENU_LAUNCHER_*): Play, Settings, Benchmark, Quit, and an update's notice.
// The host keeps it (its keys and controllers' buttons) and serves its view as the HOME Menu's while that is closed; the
// settings menu's screen draws it as it draws the HOME Menu (NebulaSettingsMenu); the boot's title waits on it (BootScene), then goes on after Play. Off, nothing here runs but
// the one request at the hold's first frame.
namespace NebulaLauncher {
    // The title's hold, its first frame: the host opens the home screen when launcher mode is on.
    void open();
    // The title's press: the update the start's check found, its notice alone over the title (once a session). True when
    // it shows; update() then runs each frame until isHolding() ends (Later) or the game leaves (Update).
    bool openNotice();
    // Each frame of the hold: the sounds of what changed, and the choice (Quit leaves the game as the HOME Menu's does).
    void update();
    // The title waits: the home screen shows, or the game is leaving from it.
    bool isHolding();
    // The notice's texts (0 the update's version, 1 its notes) into `pText` as UTF-16, at most `capacity` units with the end;
    // the length.
    s32 readText(u32 which, char16_t* pText, s32 capacity);
    // Each frame no reset runs, past the boot: once when the host asks the game back to its title (the benchmark in the
    // running game; GameSystemRestartProcess), how that reset begins.
    enum Reset {
        Reset_None,
        Reset_Fade,   // the picture fades out first
        Reset_Black,  // from black: the host has the picture black already
    };
    Reset takeReset();
    // That reset's saves are read.
    void resetDone();
};  // namespace NebulaLauncher
