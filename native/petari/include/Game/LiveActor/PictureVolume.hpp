#pragma once

#include <math.h>
#include <nebula_geometry.hpp>

/// @brief What the player's own screen shows in one step: the camera's place and axes, the picture's size on this window
/// (ReferenceVolume::pictureTangents at the window's shape) and its near and far planes. Asked only by a rule that waits
/// to change a thing while nobody sees it (MR::isOutOfPicture). What runs, and what the game does because it sees a
/// thing, ask ClippingJudge's one volume of every screen instead (P-243).
struct PictureVolume {
    PictureVolume()
        : mEye(0.0f, 0.0f, 0.0f), mSide(1.0f, 0.0f, 0.0f), mUp(0.0f, 1.0f, 0.0f), mFront(0.0f, 0.0f, 1.0f), mTanAcross(1.0f), mTanUp(1.0f),
          mNear(1.0f), mFar(1.0f) {
    }

    // `rCamera`: world from camera, its Z the look; the tangents of the picture's half angles.
    void make(const Pos3f& rCamera, f32 tanAcross, f32 tanUp, f32 nearZ, f32 farZ) {
        rCamera.getTrans(mEye);
        rCamera.getXDir(mSide);
        rCamera.getYDir(mUp);
        rCamera.getZDir(mFront);
        mTanAcross = tanAcross;
        mTanUp = tanUp;
        mNear = nearZ;
        mFar = farZ;
    }

    // No part of the ball is in the picture.
    bool isOutside(const Vec3f& rPos, f32 radius) const {
        Vec3f to;
        to.sub(rPos, mEye);
        const f32 ahead = to.dot(mFront);
        if (ahead + radius < mNear || ahead - radius > mFar) {
            return true;
        }
        return fabsf(to.dot(mSide)) - ahead * mTanAcross > radius * sqrtf(1.0f + mTanAcross * mTanAcross) ||
               fabsf(to.dot(mUp)) - ahead * mTanUp > radius * sqrtf(1.0f + mTanUp * mTanUp);
    }

    Vec3f mEye;
    Vec3f mSide;
    Vec3f mUp;
    Vec3f mFront;
    f32 mTanAcross;
    f32 mTanUp;
    f32 mNear;
    f32 mFar;
};
