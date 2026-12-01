#pragma once

#include <nebula_geometry.hpp>

/// @brief A long list of points by blocks of cBlock, each with a sphere holding its points, for the first point nearest
/// a place (P-240: the ocean ring's center points). Apart from the ring so a test drives it. `point(i)` gives point i.
struct NearestPointBlocks {
    struct Block {
        Vec3f mCenter;
        f32 mRadius;
    };
    static const s32 cBlock = 16;

    NearestPointBlocks() : mBlocks(nullptr), mNum(0) {
    }

    // No blocks for fewer than four blocks' points: the walk of every point is as fast.
    template < typename Point >
    void init(s32 count, Point point) {
        if (count < 4 * cBlock) {
            return;
        }

        mNum = (count + cBlock - 1) / cBlock;
        mBlocks = new Block[mNum];
        for (s32 b = 0; b < mNum; b++) {
            const s32 first = b * cBlock;
            const s32 last = first + cBlock < count ? first + cBlock : count;
            Vec3f center(0.0f, 0.0f, 0.0f);
            for (s32 i = first; i < last; i++) {
                center.add(point(i));
            }
            center.scale(1.0f / static_cast< f32 >(last - first));
            f32 radius = 0.0f;
            for (s32 i = first; i < last; i++) {
                const f32 dist = point(i).distance(center);
                if (dist > radius) {
                    radius = dist;
                }
            }
            mBlocks[b].mCenter = center;
            // Out by a part in a thousand and a unit: the sphere holds its points whatever the rounding.
            mBlocks[b].mRadius = radius * 1.001f + 1.0f;
        }
    }

    // The first point nearest rPos, as the walk of every point finds it.
    template < typename Point >
    s32 find(s32 count, Point point, const Vec3f& rPos) const {
        s32 nearest = 0;
        f32 nearestDist = point(0).distance(rPos);
        if (mBlocks == nullptr) {
            for (s32 i = 1; i < count; i++) {
                const f32 dist = point(i).distance(rPos);
                if (dist < nearestDist) {
                    nearestDist = dist;
                    nearest = i;
                }
            }
            return nearest;
        }

        // Every point is within some block's far bound; a block whose near bound is past it holds no nearest point. The
        // margin covers the rounding of the distances compared.
        f32 bound = nearestDist;
        for (s32 b = 0; b < mNum; b++) {
            const f32 far = mBlocks[b].mCenter.distance(rPos) + mBlocks[b].mRadius;
            if (far < bound) {
                bound = far;
            }
        }
        const f32 limit = bound * 1.001f + 1.0f;

        for (s32 b = 0; b < mNum; b++) {
            if (mBlocks[b].mCenter.distance(rPos) - mBlocks[b].mRadius > limit) {
                continue;
            }
            const s32 first = b * cBlock;
            const s32 last = first + cBlock < count ? first + cBlock : count;
            for (s32 i = first == 0 ? 1 : first; i < last; i++) {
                const f32 dist = point(i).distance(rPos);
                if (dist < nearestDist) {
                    nearestDist = dist;
                    nearest = i;
                }
            }
        }
        return nearest;
    }

    Block* mBlocks;
    s32 mNum;
};
