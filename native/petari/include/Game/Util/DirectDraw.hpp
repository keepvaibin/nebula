#pragma once

#include "Game/Render/TypedDraw.hpp"

#include <nebula_geometry.hpp>
#include <nebula_game_api.h>
#include <NebulaGpu.h>

class GameTexture;

namespace TDDraw {
    void close();
    // Its draw (0 vertex colour, 1 a texture, 2 a texture plus colour 0) and blend modes (0 none, 1 by alpha, 2 added by
    // alpha) as a material: depth off, no culling, colour written and alpha not, passing every alpha (constant 0 for modes
    // 0 and 1, constant 4 after the colour for mode 2); the projection for view mode 1 (the camera's) and 2 (the screen). The
    // site adjusts it and sets its textures and colour; a site that takes another written shader sets it with setShader.
    void setupNative(SiteMaterial* pMaterial, u32 drawMode, u32 blendMode, u8 viewMode);
    // A site under the camera, or the screen for view mode 2.
    TypedDraw site(const SiteMaterial& rMaterial, u8 viewMode);
    void drawLine(TypedDraw&, const Vec3f&, const Vec3f&, u32);
    void drawCircle(TypedDraw&, const Vec3f&, const Vec3f&, f32, u32, u32);
    void drawCircle(TypedDraw&, const Vec3f&, const Vec3f&, const Vec3f&, f32, u32, u32);
    void drawFillCircle(TypedDraw&, const Vec3f&, f32, u32, u32, u32);
    void drawFillCircle(TypedDraw&, const Vec3f&, const Vec3f&, f32, u32, u32);
    void drawFillFan(TypedDraw&, const Vec3f&, const Vec3f&, const Vec3f&, u32, f32, f32, u32);
    // A fan facing the view of the picture drawn, from the view's y at `length` about its z, from `startAngle` to
    // `endAngle` (drawFillFan with MR::getCamZdir and getCamYdir; on the quads' new path the turn is the vertex stage's).
    void drawFillFanFacing(TypedDraw&, const Vec3f& rCenter, f32 length, u32 color, f32 startAngle, f32 endAngle, u32 segments);
    // A fan of `segments` about `rNormal` from `rFirst`, rim point k at the angle `startAngle + k * stepAngle`, its
    // centre and rim colours, coordinates (cos, sin) times `coordScale` at the rim and 0 at the centre: made by the shape
    // program on the quads' new path (R4.1), else written here.
    void drawFan(TypedDraw&, const Vec3f& rCenter, const Vec3f& rNormal, const Vec3f& rFirst, f32 startAngle, f32 stepAngle,
                 u32 segments, u32 centerColor, u32 rimColor, f32 coordScale);
    void drawCylinder(TypedDraw&, const Vec3f&, const Vec3f&, f32, u32, u32, u32);
    void drawSpherePart(TypedDraw&, const Pos3f&, f32, f32, f32, f32, f32, u32, u32, u32);
    void drawSphere(TypedDraw&, const Vec3f&, f32, u32, u32);
    void drawSphere3D(TypedDraw&, Vec3f, f32, u32, u32);
    void drawTexture(TypedDraw&, const Vec2f&, const GameTexture*, const Vec2f&);
    void drawTexture3D(TypedDraw&, const Vec3f&, const Vec3f&, const Vec3f&, f32, f32, GameTexture*, bool, bool);
    void drawFillBox(TypedDraw&, const Vec3f&, const Vec3f&, u32);
    void drawFillBox(TypedDraw&, const Vec2f&, const Vec2f&, u32);
    void drawFillBox3D(TypedDraw&, const Vec3f&, const Vec3f&, const Vec3f&, const Vec3f&, u32);
    // A quad of corners `pCorners` (drawn 0 1 2, 0 2 3) at coordinates (sLeft, tTop), (sRight, tTop), (sRight, tBottom),
    // (sLeft, tBottom), its colour `color`: made by the shape program on the quads' new path, else written here.
    void drawQuad(TypedDraw&, const Vec3f* pCorners, f32 sLeft, f32 tTop, f32 sRight, f32 tBottom, u32 color);
    void cameraInit3D();
    void cameraInit2D();
    void project2D(Vec3f*, const Vec3f&);
    void project2D(Vec2f*, const Vec3f&);
};  // namespace TDDraw
