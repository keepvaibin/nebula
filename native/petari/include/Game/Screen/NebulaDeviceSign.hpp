#pragma once

// The sign in the screen's top left corner while a mod hears the microphone or sees the camera: the mod's own name and
// which of the two, a line for each, in the player's language (NebulaHostServices::device_sign). It is drawn after the
// mods' last point (LUMA_DRAW_PRESENT), so no mod can draw over it, and whatever else the screen shows.
namespace NebulaDeviceSign {
    void draw();  // GameSystem::draw, right after luma::draw::point(LUMA_DRAW_PRESENT)
    // Why the headset could not be used (svc.xr), at the top's middle for as long as the host gives it. GameSystem::draw,
    // over the settings menu and whatever else the screen shows.
    void drawNotice();
}  // namespace NebulaDeviceSign
