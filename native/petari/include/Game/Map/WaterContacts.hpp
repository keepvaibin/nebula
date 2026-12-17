#pragma once

#include <nebula_frame_list.h>
#include <nebula_types.h>

// The bodies that move through the stage's water, for the traced water's ripples (NebulaWaterContact, RB-04 GAME-009).
namespace WaterContacts {
    // Each world step (WaterAreaHolder::movement, in every stage with water): the live actors whose body (binder, else
    // first sensor) reaches both into and out of the water, nearest to the camera first, handed to the next frame list
    // (Frame::setWaterContacts).
    void gather();
    // The stage ends: no body is kept for the next.
    void clear();
};  // namespace WaterContacts
