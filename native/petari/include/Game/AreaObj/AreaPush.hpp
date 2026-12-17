#pragma once

#include "Game/Player/MarioAccess.hpp"
#include "Game/System/LumaPlayer.hpp"
#include "Game/Util/PlayerUtil.hpp"
#include <nebula_geometry.hpp>

// What CollisionArea and FollowCollisionArea do with the player that touches their box: out of it by its nearest side.
namespace AreaPush {
    // After a hitCheck that hit.
    template < class Area >
    void push(const Area& rArea, const Vec3f& rPos, f32 radius, const Vec3f& rHitPos, const Vec3f& rHitNormal) {
        Vec3f push;
        if (rArea.mOutsideAxisCount == 0) {
            push = rHitNormal;
            push.setLength(radius + rArea.mInsideDepth);
        } else {
            push = rPos - rHitPos;
            push.setLength(radius);
            const Vec3f contact(rHitPos + push);
            push = contact - rPos;
        }

        if (push.dot(rHitNormal) > 0.0f) {
            MR::pushPlayerFromArea(push);
        }
    }

    // A mod's extra players. The area's one collision quad stands before the scene's player; while he is clear of the
    // area it stands before the first of them that is not.
    template < class Area >
    void extraPlayers(Area& rArea, bool isQuadFree) {
        for (u32 i = 0; i < luma::player::count(); i++) {
            const MarioAccess::ActingPlayer acting(luma::player::at(i));
            if (rArea.mTeresaType == -1 && MR::isPlayerTeresaDisappear()) {
                continue;
            }
            const Vec3f pos(*MR::getPlayerCenterPos());
            const f32 radius = rArea.mHitRadius == 0 ? MR::getPlayerHitRadius() : static_cast< f32 >(rArea.mHitRadius);
            Vec3f hitPos;
            Vec3f hitNormal;
            if (!rArea.hitCheck(pos, radius, &hitPos, &hitNormal, isQuadFree)) {
                continue;
            }
            isQuadFree = false;
            if (rArea.mPushType == -1) {
                push(rArea, pos, radius, hitPos, hitNormal);
            }
        }
    }
}  // namespace AreaPush
