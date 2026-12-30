// SPDX-License-Identifier: GPL-3.0-only
// The big bubble's material (Game/MapObj/BigBubbleDrawer.cpp): its environment map is looked up by the surface's normal in
// eye space. The surface sends world normals, so the matrix the drawer records must hold the camera's turn: without it a
// bubble seen along any way but the world's -Z read the map's opaque rim over its whole face and was nearly solid white
// (runtime/src/render/materials/big_bubble.hlsl).
#include "Game/MapObj/BigBubbleDrawer.hpp"
#include "Game/Render/GameTexture.hpp"
#include "Game/Render/TypedDraw.hpp"
#include "Game/Util/CameraUtil.hpp"
#include "Game/Util/ObjUtil.hpp"

#include <math.h>
#include <stdio.h>

namespace {
    Pos3f sView;
}

const Pos3f& MR::getCameraViewMtx() {
    return sView;
}
void MR::loadProjectionMtx() {
}
const ResTIMG* MR::loadTexFromArc(const char*, const char*) {
    return nullptr;
}
void GameTexture::set(const ResTIMG*) {
}
GameTexture::~GameTexture() {
}
void SiteMaterial::init(NebulaShaderId, Blend, u8, bool, u8) {
}
void SiteMaterial::setColor(u32, u8, u8, u8, u8) {
}
void SiteMaterial::setTexture(u32, const GameTexture*) {
}

int main() {
    int failures = 0;
    static BigBubbleDrawer drawer;  // what it makes is the scene's, never freed: still held at the end
    for (int step = 0; step < 8; step++) {
        const f32 angle = static_cast< f32 >(step) * 0.78539816f;
        sView.identity();
        sView.mMtx[0][0] = cosf(angle);
        sView.mMtx[0][2] = -sinf(angle);
        sView.mMtx[2][0] = sinf(angle);
        sView.mMtx[2][2] = cosf(angle);
        sView.mMtx[0][3] = 300.0f;  // the camera's place is no part of a normal's way
        sView.mMtx[2][3] = -900.0f;
        drawer.setUpDraw();
        // The world normal that faces this camera, through the recorded rows as material_vertex takes it (w = 1).
        const f32 normal[4] = {sView.mMtx[2][0], sView.mMtx[2][1], sView.mMtx[2][2], 1.0f};
        f32 st[3] = {};
        for (int row = 0; row < 3; row++) {
            for (int column = 0; column < 4; column++) {
                st[row] += BigBubbleDrawer::material().constants[8 + row * 4 + column] * normal[column];
            }
        }
        // A face seen head on reads the map's middle: (0, 0, 1) in eye space, offset by (1, 1, 1.5).
        const f32 s = st[0] / st[2], t = st[1] / st[2];
        if (fabsf(s - 0.4f) > 0.001f || fabsf(t - 0.4f) > 0.001f) {
            printf("FAIL a camera turned %d degrees reads the bubble's map at %.3f %.3f, not 0.4 0.4\n", step * 45, s, t);
            failures++;
        }
    }
    if (failures == 0) {
        printf("big bubble draw: all passed\n");
    }
    return failures == 0 ? 0 : 1;
}
