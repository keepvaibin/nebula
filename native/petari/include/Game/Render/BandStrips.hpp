#pragma once

#include "Game/Render/TypedDraw.hpp"
#include "Game/Render/FrameList.hpp"
#include <nebula_geometry.hpp>

// A band site's strips (FRAME-MODEL 2.12's band sites, R4.2): each corner a point's position, side and front and the
// corner's two numbers, the corner being position + side x + front y. On the strips' new path the corners are band records
// in the site's kept mesh (SiteStateMesh< VertexBand >), handed again only when they change and placed by the vertex
// stage (NEBULA_ITEM_BAND); on the old path they are summed here, in the same order, as written vertices.
template < class Band, class Old >
class BandStripsOf {
public:
    BandStripsOf(TypedDraw& rDraw, SiteStateMesh< Band >& rKept)
        : mDraw(rDraw), mKept(Frame::paths().of(RenderPath::Group_SiteStrips) == RenderPath::Path_New ? &rKept : nullptr),
          mBand(nullptr), mOld(nullptr) {
        if (mKept != nullptr) {
            mKept->begin();
        }
    }

    // Room for a strip of `count` corners.
    void strip(u32 count) {
        if (mKept != nullptr) {
            mBand = mKept->strip(count);
        } else {
            mOld = mDraw.vertices< Old >(NEBULA_PRIMITIVE_TRIANGLE_STRIP, count);
        }
    }

    // A corner with one coordinate pair (VertexBand), or two (VertexBand2).
    void corner(const Vec3f& rPos, const Vec3f& rSide, const Vec3f& rFront, f32 x, f32 y, Rgba8 color, f32 s, f32 t) {
        if (mKept != nullptr) {
            *mBand++ = {rPos.x, rPos.y, rPos.z, rSide.x, rSide.y, rSide.z, rFront.x, rFront.y, rFront.z, x, y, 1.0f, color, s, t};
        } else {
            *mOld++ = {rPos.x + rSide.x * x + rFront.x * y, rPos.y + rSide.y * x + rFront.y * y, rPos.z + rSide.z * x + rFront.z * y, color, s, t};
        }
    }
    void corner(const Vec3f& rPos, const Vec3f& rSide, const Vec3f& rFront, f32 x, f32 y, Rgba8 color, f32 s0, f32 t0, f32 s1, f32 t1) {
        if (mKept != nullptr) {
            *mBand++ = {rPos.x, rPos.y, rPos.z, rSide.x, rSide.y, rSide.z, rFront.x, rFront.y, rFront.z, x, y, 1.0f, color, s0, t0, s1, t1};
        } else {
            *mOld++ = {rPos.x + rSide.x * x + rFront.x * y, rPos.y + rSide.y * x + rFront.y * y, rPos.z + rSide.z * x + rFront.z * y, color,
                       s0, t0, s1, t1};
        }
    }

    // The new path: the kept mesh handed when it changed, and drawn.
    void finish() {
        if (mKept != nullptr) {
            mKept->send();
            mKept->drawBand(mDraw);
        }
    }

private:
    TypedDraw& mDraw;
    SiteStateMesh< Band >* mKept;
    Band* mBand;
    Old* mOld;
};

class BandStrips : public BandStripsOf< VertexBand, VertexPCT > {
public:
    using BandStripsOf::BandStripsOf;
};
class BandStrips2 : public BandStripsOf< VertexBand2, VertexPCT2 > {
public:
    using BandStripsOf::BandStripsOf;
};

// A strip site's own vertices (kind 3, R4.2): on the strips' new path written into the site's kept mesh, handed again
// only when they change; on the old path into the ring as before.
template < class T >
class KeptStrips {
public:
    KeptStrips(TypedDraw& rDraw, SiteStateMesh< T >& rKept)
        : mDraw(rDraw), mKept(Frame::paths().of(RenderPath::Group_SiteStrips) == RenderPath::Path_New ? &rKept : nullptr) {
        if (mKept != nullptr) {
            mKept->begin();
        }
    }

    // Room for a strip of `count` vertices.
    T* strip(u32 count) {
        return mKept != nullptr ? mKept->strip(count) : mDraw.template vertices< T >(NEBULA_PRIMITIVE_TRIANGLE_STRIP, count);
    }

    // The new path: the kept mesh handed when it changed, and drawn.
    void finish() {
        if (mKept != nullptr) {
            mKept->send();
            mKept->draw(mDraw, 0, 0xFFFFFFFFu);
        }
    }

private:
    TypedDraw& mDraw;
    SiteStateMesh< T >* mKept;
};
