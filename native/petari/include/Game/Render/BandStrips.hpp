#pragma once

#include "Game/Render/TypedDraw.hpp"
#include <nebula_geometry.hpp>

// A band site's strips (FRAME-MODEL 2.12's band sites, R4.2): each corner a point's position, side and front and the
// corner's two numbers, the corner being position + side x + front y. The corners are band records in the site's kept
// mesh (SiteStateMesh< VertexBand >), handed again only when they change and placed by the vertex stage
// (NEBULA_ITEM_BAND).
template < class Band >
class BandStripsOf {
public:
    BandStripsOf(TypedDraw& rDraw, SiteStateMesh< Band >& rKept) : mDraw(rDraw), mKept(rKept), mBand(nullptr) {
        mKept.begin();
    }

    // Room for a strip of `count` corners.
    void strip(u32 count) {
        mBand = mKept.strip(count);
    }

    // A corner with one coordinate pair (VertexBand), or two (VertexBand2).
    void corner(const Vec3f& rPos, const Vec3f& rSide, const Vec3f& rFront, f32 x, f32 y, Rgba8 color, f32 s, f32 t) {
        *mBand++ = {rPos.x, rPos.y, rPos.z, rSide.x, rSide.y, rSide.z, rFront.x, rFront.y, rFront.z, x, y, 1.0f, color, s, t};
    }
    void corner(const Vec3f& rPos, const Vec3f& rSide, const Vec3f& rFront, f32 x, f32 y, Rgba8 color, f32 s0, f32 t0, f32 s1, f32 t1) {
        *mBand++ = {rPos.x, rPos.y, rPos.z, rSide.x, rSide.y, rSide.z, rFront.x, rFront.y, rFront.z, x, y, 1.0f, color, s0, t0, s1, t1};
    }

    // The kept mesh handed when it changed, and drawn.
    void finish() {
        mKept.send();
        mKept.drawBand(mDraw);
    }

private:
    TypedDraw& mDraw;
    SiteStateMesh< Band >& mKept;
    Band* mBand;
};

class BandStrips : public BandStripsOf< VertexBand > {
public:
    using BandStripsOf::BandStripsOf;
};
class BandStrips2 : public BandStripsOf< VertexBand2 > {
public:
    using BandStripsOf::BandStripsOf;
};

// A strip site's own vertices (kind 3, R4.2): written into the site's kept mesh, handed again only when they change.
template < class T >
class KeptStrips {
public:
    KeptStrips(TypedDraw& rDraw, SiteStateMesh< T >& rKept) : mDraw(rDraw), mKept(rKept) {
        mKept.begin();
    }

    // Room for a strip of `count` vertices.
    T* strip(u32 count) {
        return mKept.strip(count);
    }

    // The kept mesh handed when it changed, and drawn.
    void finish() {
        mKept.send();
        mKept.draw(mDraw, 0, 0xFFFFFFFFu);
    }

private:
    TypedDraw& mDraw;
    SiteStateMesh< T >& mKept;
};
