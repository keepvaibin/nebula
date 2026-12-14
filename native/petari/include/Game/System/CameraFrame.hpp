#pragma once

// A camera's axes kept square and whole (A1.6), on three floats a vector so the rules are tested apart from the game's
// vector types (native/tests/camera_frame_tests.cpp). No C runtime: the module's own builtins.

namespace NebulaCameraFrame {
    inline float dot(const float* a, const float* b) {
        return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
    }

    inline void cross(const float* a, const float* b, float* out) {
        const float x = a[1] * b[2] - a[2] * b[1];
        const float y = a[2] * b[0] - a[0] * b[2];
        const float z = a[0] * b[1] - a[1] * b[0];
        out[0] = x;
        out[1] = y;
        out[2] = z;
    }

    // v at unit length; false (v kept) when it has no length.
    inline bool normalize(float* v) {
        const float l2 = dot(v, v);
        if (!(l2 > 1e-24f)) {
            return false;
        }
        const float inv = 1.0f / __builtin_sqrtf(l2);
        v[0] *= inv;
        v[1] *= inv;
        v[2] *= inv;
        return true;
    }

    // v less its part along unit n, at unit length; false when nothing is left.
    inline bool squareTo(const float* n, const float* v, float* out) {
        const float d = dot(n, v);
        out[0] = v[0] - d * n[0];
        out[1] = v[1] - d * n[1];
        out[2] = v[2] - d * n[2];
        return normalize(out);
    }

    // v turned by the shortest turn that takes unit `from` to unit `to` (Rodrigues about from x to): the parallel
    // transport of a frame's up along its view direction's change. Directions opposite each other have no shortest
    // turn: v is kept.
    inline void carry(const float* from, const float* to, const float* v, float* out) {
        float axis[3];
        cross(from, to, axis);
        const float c = dot(from, to);
        if (c <= -0.999999f) {
            out[0] = v[0];
            out[1] = v[1];
            out[2] = v[2];
            return;
        }
        // R v = v c + (k x v) + k (k . v) / (1 + c), k = from x to (|k| = sin).
        float kv[3];
        cross(axis, v, kv);
        const float s = dot(axis, v) / (1.0f + c);
        out[0] = v[0] * c + kv[0] + axis[0] * s;
        out[1] = v[1] * c + kv[1] + axis[1] * s;
        out[2] = v[2] * c + kv[2] + axis[2] * s;
    }

    // The axes of a camera turned from its own view axis `fromFront` (whose up is `fromUp`) to `front` (unit) by the
    // shortest turn: the frame carried along the turn (parallel transport), so its roll about the view axis is the one it
    // had, however far the turn. `side` = up x front and `up` = front x side, both unit and square to front and each
    // other. False only when nothing stands (fromUp of no length, or along front with front opposite fromFront): the
    // caller keeps its axes. The console instead crossed the wanted up with the new front without normalising the side
    // (a matrix that is no rotation) and switched to the previous frame's up at a cone edge (|up . front| = 0.98): the
    // roll flipped there.
    inline bool carriedAxes(const float* front, const float* fromFront, const float* fromUp, float* side, float* up) {
        float from[3] = {fromFront[0], fromFront[1], fromFront[2]};
        float carried[3] = {fromUp[0], fromUp[1], fromUp[2]};
        if (normalize(from)) {
            carry(from, front, fromUp, carried);
        }
        float u[3];
        if (!squareTo(front, carried, u)) {
            return false;
        }
        cross(u, front, side);
        if (!normalize(side)) {
            return false;
        }
        cross(front, side, up);
        return normalize(up);
    }

    // A1.6, CameraMedianPlanet::makeTargetMtx: the player's frame as a rotation, its up (against gravity, unit) kept, its
    // front squared to it and its side up x front. The console set the target's side, up and front as they came: in a
    // gravity's turn they lean off square, the matrix is no rotation, and its inverse bends the camera's place and its dip
    // limit. A front along the up takes the side's: front = side x up. False when nothing stands (the caller keeps the
    // target's axes).
    inline bool targetAxes(const float* side, const float* up, const float* front, float* outSide, float* outUp, float* outFront) {
        float u[3] = {up[0], up[1], up[2]};
        if (!normalize(u)) {
            return false;
        }
        float f[3];
        if (!squareTo(u, front, f)) {
            float fromSide[3];
            cross(side, u, fromSide);
            if (!squareTo(u, fromSide, f)) {
                return false;
            }
        }
        cross(u, f, outSide);
        for (int i = 0; i < 3; ++i) {
            outUp[i] = u[i];
            outFront[i] = f[i];
        }
        return true;
    }

    // A1.6, CameraLocalUtil::calcSafePose: the up a camera looking along unit `front` takes when it was given `wanted`
    // (any length) and has `fallback` (an up already carried onto this view, unit): the wanted up squared to the view,
    // turning over to the fallback as the wanted up nears the view axis (|wanted . front| from cSafeUpBegin to
    // cSafeUpEnd), and the fallback alone past that or when the wanted up has no length. The console switched from one to
    // the other at 0.98: the roll jumped by the angle between them in one step. False when nothing stands (the caller
    // keeps its up).
    const float cSafeUpBegin = 0.9f;
    const float cSafeUpEnd = 0.98f;
    inline bool safeUp(const float* front, const float* wanted, const float* fallback, float* out) {
        float w[3] = {wanted[0], wanted[1], wanted[2]};
        float back[3];
        const bool haveBack = squareTo(front, fallback, back);
        float blend = 1.0f;
        float square[3] = {0.0f, 0.0f, 0.0f};
        if (normalize(w)) {
            const float d = dot(front, w);
            const float along = d < 0.0f ? -d : d;
            blend = (along - cSafeUpBegin) / (cSafeUpEnd - cSafeUpBegin);
            blend = blend < 0.0f ? 0.0f : blend > 1.0f ? 1.0f : blend;
            if (!squareTo(front, w, square)) {
                blend = 1.0f;
            }
        }
        if (!haveBack) {
            if (blend >= 1.0f) {
                return false;
            }
            blend = 0.0f;
        }
        for (int i = 0; i < 3; ++i) {
            out[i] = square[i] * (1.0f - blend) + (haveBack ? back[i] : 0.0f) * blend;
        }
        if (!normalize(out)) {
            // The two squared ups opposite each other half way: the fallback stands.
            if (!haveBack) {
                return false;
            }
            out[0] = back[0];
            out[1] = back[1];
            out[2] = back[2];
        }
        return true;
    }

    // A1.6, CameraSubjective (the first-person look): the look's pitch and yaw (degrees) and their rates. `stickX`,
    // `stickY`: the stick as the host gives it, the player's deadzone already taken (no second play here: the console's
    // own 0.3 on top of the host's left a third of the stick dead). The rates turn symmetrically (the console's -1..2
    // turned twice as fast one way) and the pitch reaches cLookPitch either way (the console's -45..90 stopped short down
    // and reached the pole up, where the view's up flips).
    const float cLookPitch = 85.0f;
    const float cLookYaw = 80.0f;
    const float cLookRate = 2.0f;
    const float cLookDiv = 10.0f;
    const float cLookSpeed = 3.0f;
    const float cLookFriction = 0.9f;
    inline float lookClamp(float v, float lo, float hi) {
        return v < lo ? lo : v > hi ? hi : v;
    }
    // A1.6, CameraPointer (the look that follows the pointer): the pan's pitch (radians) for the pointer's height `pointY`
    // (-1..1) over `rangeY`, the view tilted by `tilt` on top (with the pan's yaw at 0 the two turn about the same axis and
    // the view's pitch is pan - tilt; a yaw turns the tilt's axis away from the pan's, so the view leans less). The view's
    // pitch is held within cLookPitch either way: the console's default range of 90 degrees with a
    // tilt reached and passed the pole, where the view's up flipped.
    inline float pointerPanPitch(float pointY, float rangeY, float tilt) {
        const float limit = cLookPitch * 3.14159265358979f / 180.0f;
        const float pitch = lookClamp(pointY, -1.0f, 1.0f) * rangeY - tilt;
        return lookClamp(pitch, -limit, limit) + tilt;
    }
    inline void lookStep(float stickX, float stickY, float* pAngle, float* pRate) {
        const float sx = lookClamp(stickX, -1.0f, 1.0f);
        const float sy = lookClamp(stickY, -1.0f, 1.0f);
        pAngle[0] = lookClamp(pAngle[0] + pRate[0] * cLookSpeed, -cLookPitch, cLookPitch);
        pAngle[1] = lookClamp(pAngle[1] + pRate[1] * cLookSpeed, -cLookYaw, cLookYaw);
        pRate[0] = lookClamp(pRate[0] * cLookFriction + sy / cLookDiv, -cLookRate, cLookRate);
        pRate[1] = lookClamp(pRate[1] * cLookFriction - sx / cLookDiv, -cLookRate, cLookRate);
    }

    // A1.6, CameraTwistedPassage: the rail coordinate nearest a point around `nearCoord`, the rail's own nearest. The
    // point is projected on the chord `span` behind (nearCoord - span .. nearCoord); a coordinate within it is the
    // answer, else the chord `span` ahead (nearCoord .. nearCoord + span) is tried the same way, else nearCoord stands.
    // `project(coordA, coordB)` is the point's coordinate on the chord from coordA to coordB, not held to it.
    template < typename Project >
    float nearestRailCoord(float nearCoord, float span, Project project) {
        const float behind = nearCoord - span;
        float coord = project(nearCoord, behind);
        if (coord >= behind && coord <= nearCoord) {
            return coord;
        }
        const float ahead = nearCoord + span;
        coord = project(nearCoord, ahead);
        if (coord >= nearCoord && coord <= ahead) {
            return coord;
        }
        return nearCoord;
    }
    // The picture's near plane on a screen wider than 16:9 (or, below 4:3, taller): pulled in so its corners reach no
    // farther from the view axis than the 16:9 picture's do at `nearZ`, inside the ball the camera is kept out of walls with
    // (CameraViewInterpolator sizes it at ReferenceVolume::cWallBallAspect on every screen, P-256, so where the camera
    // stands never follows the window). Without it a 21:9 or 32:9 picture's near plane corners cut into the wall the
    // camera is held against. The picture only: the rules keep the camera's own near. `across`/`up`: the picture's half
    // angle tangents, `ballAcross`/`ballUp` the 16:9 picture's (ReferenceVolume::pictureTangents).
    inline float pictureNear(float nearZ, float across, float up, float ballAcross, float ballUp) {
        if (!(nearZ > 0.0f)) {
            return nearZ;
        }
        const float reach = across * across + up * up;
        const float ballReach = ballAcross * ballAcross + ballUp * ballUp;
        if (!(reach > ballReach)) {
            return nearZ;
        }
        return nearZ * __builtin_sqrtf(ballReach / reach);
    }
}  // namespace NebulaCameraFrame
