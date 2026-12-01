#pragma once

#include "Game/Render/TypedDraw.hpp"

#include "Game/LiveActor/ShadowDrawer.hpp"

class ShadowSurfaceDrawInit : public NameObj {
public:
    ShadowSurfaceDrawInit(const char*);

    virtual ~ShadowSurfaceDrawInit() override;

    static void initDraw();
    // The surface shadows' material (runtime/src/render/materials/flat_color.hlsl) in `rColor`: blended by alpha,
    // back faces culled, depth tested.
    static void sendColor(const Color8& rColor);
    static const SiteMaterial& material();

    // The rim segments of the circle's fan.
    static const u32 cCircleSegments = 20;
    // The unit shapes the surface shadows draw under their matrix on the shadows' new path (P-181, R4.3), made once
    // with the scene: the circle's fan about its centre in z = 0 (ShadowSurfaceCircle), and the box's three faces for
    // each of its eight arrangements (bit 0 the side, 1 the up, 2 the front axis facing along the normal;
    // ShadowSurfaceBox).
    static const SiteMesh< VertexPC >& circle();
    static const SiteMesh< VertexPC >& box(u32 arrangement);

private:
    SiteMesh< VertexPC > mCircle;
    SiteMesh< VertexPC > mBoxes[8];
};

class ShadowSurfaceDrawer : public ShadowDrawer {
public:
    ShadowSurfaceDrawer(const char*);

    virtual ~ShadowSurfaceDrawer() override;
    // A surface shadow stands where the drop meets the water: that point jumping starts a new object.
    virtual void calcDrawAnchor(Vec3f* pOut) const override;
};

inline ShadowSurfaceDrawer::~ShadowSurfaceDrawer() {
}
