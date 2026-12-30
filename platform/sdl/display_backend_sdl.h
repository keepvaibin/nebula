// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// svc.display's windows on Linux (display_backend_sdl.cpp): what the host's event pump tells them.

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_video.h>

namespace galaxy::sdl {

// Every event of the pump, on SDL's thread, before the game window's own handling; `game` is the game's window. True:
// the event is not the game window's (it is an output window's, or one whose window has gone, or the game window's loss
// of focus to an output window), and the pump's own handling passes it over. Keyboard events are never taken: keys go
// on to the game while an output window has the focus.
[[nodiscard]] bool display_event(const SDL_Event& event, SDL_Window* game) noexcept;

}  // namespace galaxy::sdl
