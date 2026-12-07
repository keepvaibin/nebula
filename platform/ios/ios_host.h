// SPDX-License-Identifier: GPL-3.0-only
// The iPhone and iPad host's own pieces beside SDL's (platform/ios/ios_host.mm): what SDL's UIKit backend does not
// do for the game. Built into the iOS program only (platform/apple/metal.cmake); called from the SDL host on the main
// thread (SDL's thread there).
#pragma once

#include <string>

namespace galaxy::ios {

// The orientations the window may take, as SDL_HINT_ORIENTATIONS names them, set before SDL makes the window: every
// one on an iPad (portrait, upside down, both landscapes), and on an iPhone both landscapes and portrait (SDL leaves
// out upside down on a phone, for answering calls). The game fills any of these shapes (display_aspect.h: Hor+ wider
// than 16:9, Vert+ narrower than 4:3).
void set_orientations() noexcept;

// After SDL made the window (an SDL_Window*): the test orientation NEBULA_IOS_ORIENTATION names, if any.
void window_made(void* sdl_window) noexcept;

// The first start (ios_setup.mm), as a Mac's (apple_host.h ensure_game_data): with no game.pak at --pak that this
// version reads, one is taken from Nebula's folder in the Files app, or made from a disc image found there or chosen in
// the document picker. False: there was no screen to ask on. After launch_arguments, on the main thread.
[[nodiscard]] bool ensure_game_data(int argc, char** argv);
// The game's data at `pak` opens as the game opens it (its store version, its index, a release the game plays).
[[nodiscard]] bool game_data_opens(const std::string& pak);

}  // namespace galaxy::ios
