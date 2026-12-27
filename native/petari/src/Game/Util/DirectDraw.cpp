#include "Game/Render/Material.hpp"
#include "Game/Util/DirectDraw.hpp"
#include "Game/Render/TypedDraw.hpp"
#include "Game/Render/FrameList.hpp"
#include "Game/Util/CameraUtil.hpp"
#include "Game/Util/DrawUtil.hpp"
#include "Game/Util/MathUtil.hpp"
#include "Game/Util/MemoryUtil.hpp"
#include "Game/Util/ModelUtil.hpp"
#include "Game/Util/MtxUtil.hpp"
#include "Game/Util/ScreenUtil.hpp"
#include "Game/Util/SystemUtil.hpp"
#include "math_types.hpp"
#include "Game/Render/GameTexture.hpp"

namespace {
    NebulaShapeInstance shapeOf(u32 kind) {
        NebulaShapeInstance shape;
        memset(&shape, 0, sizeof(shape));
        shape.kind = kind;
        return shape;
    }

    void put(f32* pOut, const Vec3f& rValue) {
        pOut[0] = rValue.x;
        pOut[1] = rValue.y;
        pOut[2] = rValue.z;
    }

    // A fan's rim from its first point `rFirst` turned about `rNormal`: its part along the normal and the two axes the
    // turn mixes (NebulaMtxRotAxisRad's: first cos + (normal x first) sin + normal (normal . first)(1 - cos)).
    void fanAxes(NebulaShapeInstance* pShape, const Vec3f& rNormal, const Vec3f& rFirst) {
        Vec3f normal(rNormal);
        MR::normalizeOrZero(&normal);
        const Vec3f along(normal * normal.dot(rFirst));
        Vec3f turned;
        turned.cross(normal, rFirst);
        put(pShape->a, rFirst - along);
        put(pShape->b, turned);
        put(pShape->c, along);
    }
}  // namespace

namespace TDDraw {
    void close() {
        MR::loadProjectionMtx();
        MR::loadViewMtx();
    }

    void setupNative(SiteMaterial* pMaterial, u32 drawMode, u32 blendMode, u8 viewMode) {
        if (viewMode == 1) {
            MR::loadProjectionMtx();
        } else if (viewMode == 2) {
            cameraInit2D();
        }
        static const NebulaShaderId cShaders[3] = {NEBULA_SHADER_VERTEX_COLOR, NEBULA_SHADER_DD_TEXTURE, NEBULA_SHADER_DD_TEXTURE_COLOR};
        static const SiteMaterial::Blend cBlends[3] = {SiteMaterial::BLEND_OPAQUE, SiteMaterial::BLEND_ALPHA, SiteMaterial::BLEND_ADD_ALPHA};
        pMaterial->init(cShaders[drawMode], cBlends[blendMode], NEBULA_COMPARE_ALWAYS, false, NEBULA_CULL_NONE);
        pMaterial->mState.color_write = 1;
        pMaterial->mState.alpha_write = 0;
        pMaterial->mState.line_width = 1.0f;
        // The alpha reference opens the shader's constants: mode 2 has its colour before it (dd_texture_color.hlsl), modes 0 and
        // 1 declare nothing else (vertex_color.hlsl, dd_texture.hlsl).
        pMaterial->constants[drawMode == 2 ? 4 : 0] = -1.0f;
    }

    TypedDraw site(const SiteMaterial& rMaterial, u8 viewMode) {
        if (viewMode == 2) {
            Mtx mtx;
            NebulaMtxTrans(mtx, -MR::getScreenWidth() / 2.0f, MR::getScreenHeight() / 2.0f, 0.0f);
            mtx[1][1] = -1.0f;
            return TypedDraw::eyeSpace(rMaterial, mtx);
        }
        return TypedDraw(rMaterial, nullptr, TypedDraw::cGameCamera);
    }

    void drawLine(TypedDraw& rDraw, const Vec3f& rStart, const Vec3f& rEnd, u32 color) {
        // The segment's two ends as the shape program's line, widened there (R4.5).
        NebulaShapeInstance shape = shapeOf(NEBULA_SHAPE_LINE);
        put(shape.origin, rStart);
        put(shape.a, rEnd);
        shape.color0 = color;
        shape.color1 = color;
        rDraw.drawShapes(&shape, 1, 6);
    }

    void drawCircle(TypedDraw& rDraw, const Vec3f& rCenter, const Vec3f& rNormal, f32 radius, u32 color, u32 segments) {
        Vec3f axis;

        if (rNormal.x != 0.0f) {
            axis.set< f32 >(rNormal.y, -rNormal.x, 0.0f);
        } else {
            axis.set< f32 >(0.0f, -rNormal.z, rNormal.y);
        }

        MR::normalizeOrZero(&axis);
        drawCircle(rDraw, rCenter, rNormal, axis, radius, color, segments);
    }

    void drawCircle(TypedDraw& rDraw, const Vec3f& rCenter, const Vec3f& rNormal, const Vec3f& rAxis, f32 radius, u32 color, u32 segments) {
        Vec3f axis(rAxis);
        Mtx rotation;
        NebulaMtxRotAxisRad(rotation, rNormal, 6.2831855f / segments);

        // A line shape a segment between rim points turned as the strip's (R4.5), one draw.
        NebulaShapeInstance* pShapes = Frame::alloc< NebulaShapeInstance >(segments);
        Vec3f previous(rCenter + axis * radius);
        for (u32 i = 0; i < segments; i++) {
            NebulaMtxMultVec(rotation, axis, axis);
            const Vec3f point(rCenter + axis * radius);
            pShapes[i] = shapeOf(NEBULA_SHAPE_LINE);
            put(pShapes[i].origin, previous);
            put(pShapes[i].a, point);
            pShapes[i].color0 = color;
            pShapes[i].color1 = color;
            previous = point;
        }
        rDraw.drawShapes(pShapes, segments, 6);
    }

    void drawFillCircle(TypedDraw& rDraw, const Vec3f& rCenter, f32 radius, u32 centerColor, u32 edgeColor, u32 segments) {
        // Rim point i at (-radius cos, radius sin) of 2 pi i / segments about the centre, in its plane z.
        NebulaShapeInstance shape = shapeOf(NEBULA_SHAPE_FAN);
        put(shape.origin, rCenter);
        shape.a[0] = -radius;
        shape.b[1] = radius;
        shape.color0 = centerColor;
        shape.color1 = edgeColor;
        shape.d[1] = 2.0f * FloatUtil::PI() / static_cast< f32 >(segments);
        rDraw.drawShape(shape, segments * 3);
    }

    void drawFillCircle(TypedDraw& rDraw, const Vec3f& rCenter, const Vec3f& rNormal, f32 radius, u32 color, u32 segments) {
        Vec3f axis;
        if (rNormal.x != 0.0f) {
            axis.set< f32 >(rNormal.y, -rNormal.x, 0.0f);
        } else {
            axis.set< f32 >(0.0f, -rNormal.z, rNormal.y);
        }

        MR::normalizeOrZero(&axis);
        drawFan(rDraw, rCenter, rNormal, axis * radius, 0.0f, 6.2831855f / segments, segments, color, color, 0.0f);
    }

    void drawFillFan(TypedDraw& rDraw, const Vec3f& rCenter, const Vec3f& rNormal, const Vec3f& rAxis, u32 color, f32 startAngle, f32 endAngle, u32 segments) {
        drawFan(rDraw, rCenter, rNormal, rAxis, startAngle, (endAngle - startAngle) / (segments), segments, color, color, 0.0f);
    }

    void drawFillFanFacing(TypedDraw& rDraw, const Vec3f& rCenter, f32 length, u32 color, f32 startAngle, f32 endAngle, u32 segments) {
        NebulaShapeInstance shape = shapeOf(NEBULA_SHAPE_FAN | NEBULA_SHAPE_FACING_Y);
        put(shape.origin, rCenter);
        shape.color0 = color;
        shape.color1 = color;
        shape.d[0] = startAngle;
        shape.d[1] = (endAngle - startAngle) / (segments);
        shape.d[2] = length;
        rDraw.drawShape(shape, segments * 3);
    }

    void drawFan(TypedDraw& rDraw, const Vec3f& rCenter, const Vec3f& rNormal, const Vec3f& rFirst, f32 startAngle, f32 stepAngle,
                 u32 segments, u32 centerColor, u32 rimColor, f32 coordScale) {
        NebulaShapeInstance shape = shapeOf(NEBULA_SHAPE_FAN);
        put(shape.origin, rCenter);
        fanAxes(&shape, rNormal, rFirst);
        shape.color0 = centerColor;
        shape.color1 = rimColor;
        shape.d[0] = startAngle;
        shape.d[1] = stepAngle;
        shape.e[0] = coordScale;
        rDraw.drawShape(shape, segments * 3);
    }

    void drawCylinder(TypedDraw& rDraw, const Vec3f& rBase, const Vec3f& rHeight, f32 radius, u32 baseColor, u32 topColor, u32 segments) {
        Vec3f axis;

        if (rHeight.x != 0.0f) {
            axis.set< f32 >(rHeight.y, -rHeight.x, 0.0f);
        } else {
            axis.set< f32 >(0.0f, -rHeight.z, rHeight.y);
        }

        if (MR::isNearZero(axis)) {
            return;
        }

        MR::normalizeOrZero(&axis);
        // The base's and the top's rim, the axis turned about the height by 2 pi / segments a step.
        NebulaShapeInstance shape = shapeOf(NEBULA_SHAPE_CYLINDER);
        put(shape.origin, rBase);
        fanAxes(&shape, rHeight, axis * radius);
        put(shape.c, rHeight);
        shape.color0 = baseColor;
        shape.color1 = topColor;
        shape.d[1] = TWO_PI / segments;
        rDraw.drawShape(shape, segments * 6);
    }

    void drawSpherePart(TypedDraw& rDraw, const Pos3f& rMtx, f32 radius, f32 startAzimuth, f32 endAzimuth, f32 startPolar, f32 endPolar, u32 color,
                        u32 azimuthSegments, u32 polarSegments) {
        Vec3f side;
        side.set< f32 >(rMtx(0, 0), rMtx(1, 0), rMtx(2, 0));
        Vec3f up;
        up.set< f32 >(rMtx(0, 1), rMtx(1, 1), rMtx(2, 1));
        Vec3f front;
        front.set< f32 >(rMtx(0, 2), rMtx(1, 2), rMtx(2, 2));
        Vec3f center;
        rMtx.getTrans(center);
        // A strip per azimuth segment, each of polar segments + 1 steps about the front axis.
        NebulaShapeInstance shape = shapeOf(NEBULA_SHAPE_SPHERE);
        put(shape.origin, center);
        put(shape.a, side);
        put(shape.b, up);
        put(shape.c, front);
        shape.color0 = color;
        shape.count = azimuthSegments;
        shape.count2 = polarSegments;
        shape.d[0] = radius;
        shape.d[1] = startAzimuth;
        shape.d[2] = endAzimuth;
        shape.e[0] = startPolar;
        shape.e[1] = endPolar;
        rDraw.drawShape(shape, azimuthSegments * polarSegments * 6);
    }

    void drawSphere(TypedDraw& rDraw, const Vec3f& rCenter, f32 radius, u32 color, u32 segments) {
        // A disc facing the view of the picture drawn (drawFillCircle about MR::getCamZdir, turned in the vertex stage).
        NebulaShapeInstance shape = shapeOf(NEBULA_SHAPE_FAN | NEBULA_SHAPE_FACING_AXIS);
        put(shape.origin, rCenter);
        shape.color0 = color;
        shape.color1 = color;
        shape.d[1] = 6.2831855f / segments;
        shape.d[2] = radius;
        rDraw.drawShape(shape, segments * 3);
    }

    void drawSphere3D(TypedDraw& rDraw, Vec3f center, f32 radius, u32 color, u32 segments) {
        Pos3f mtx;
        mtx.identity();
        mtx.setTrans(center);
        drawSpherePart(rDraw, mtx, radius, 0.0f, TWO_PI, 0.0f, PI, color, segments, segments);
    }

    // `pTexture` is not read: the texture drawn is the one the site's material held when the site last took it (TypedDraw's
    // constructor or setMaterial). tools/check_vertex_stages.py refuses a material changed since.
    void drawTexture(TypedDraw& rDraw, const Vec2f& rPosition, const GameTexture* /*pTexture*/, const Vec2f& rSize) {
        // The shape program's quad (R4.6, kind 2): its place and size in numbers.
        NebulaShapeInstance shape = shapeOf(NEBULA_SHAPE_QUAD);
        put(shape.origin, Vec3f(rPosition.x, rPosition.y, 0.0f));
        put(shape.a, Vec3f(rPosition.x + rSize.x, rPosition.y, 0.0f));
        put(shape.b, Vec3f(rPosition.x + rSize.x, rPosition.y + rSize.y, 0.0f));
        put(shape.c, Vec3f(rPosition.x, rPosition.y + rSize.y, 0.0f));
        shape.color0 = 0xFFFFFFFFu;
        shape.e[0] = 0.0f;
        shape.e[1] = 0.0f;
        shape.e[2] = 1.0f;
        shape.e[3] = 1.0f;
        rDraw.drawShape(shape, 6);
    }

    void drawTexture3D(TypedDraw& rDraw, const Vec3f& rCenter, const Vec3f& rNormal, const Vec3f& rUp, f32 width, f32 height, GameTexture* /*pTexture*/, bool flipX,
                       bool flipY) {
        Vec3f p3;
        Vec3f p2;
        Vec3f p1;
        Vec3f p0;
        Vec3f right;
        Vec3f up;

        right.cross(rNormal, rUp);
        MR::normalizeOrZero(&right);
        up.cross(right, rNormal);
        MR::normalizeOrZero(&up);
        p0 = rCenter - right * height + up * width;
        p1 = rCenter + right * height + up * width;
        p2 = rCenter + right * height - up * width;
        p3 = rCenter - right * height - up * width;

        f32 left = flipX ? 1.0f : 0.0f;
        f32 rightTex = flipX ? 0.0f : 1.0f;
        f32 top = flipY ? 1.0f : 0.0f;
        f32 bottom = flipY ? 0.0f : 1.0f;
        NebulaShapeInstance shape = shapeOf(NEBULA_SHAPE_QUAD);
        put(shape.origin, p0);
        put(shape.a, p1);
        put(shape.b, p2);
        put(shape.c, p3);
        shape.color0 = 0xFFFFFFFFu;  // white, as drawTexture's
        shape.e[0] = left;
        shape.e[1] = top;
        shape.e[2] = rightTex;
        shape.e[3] = bottom;
        rDraw.drawShape(shape, 6);
    }

    void drawFillBox(TypedDraw& rDraw, const Vec3f& rMin, const Vec3f& rMax, u32 color) {
        NebulaShapeInstance shape = shapeOf(NEBULA_SHAPE_QUAD);
        put(shape.origin, rMin);
        put(shape.a, Vec3f(rMax.x, rMin.y, rMin.z));
        put(shape.b, rMax);
        put(shape.c, Vec3f(rMin.x, rMax.y, rMax.z));
        shape.color0 = color;
        rDraw.drawShape(shape, 6);
    }

    void drawFillBox(TypedDraw& rDraw, const Vec2f& rMin, const Vec2f& rMax, u32 color) {
        // The shape program's quad (R4.6, kind 2) in the box's colour.
        NebulaShapeInstance shape = shapeOf(NEBULA_SHAPE_QUAD);
        put(shape.origin, Vec3f(rMin.x, rMin.y, 0.0f));
        put(shape.a, Vec3f(rMax.x, rMin.y, 0.0f));
        put(shape.b, Vec3f(rMax.x, rMax.y, 0.0f));
        put(shape.c, Vec3f(rMin.x, rMax.y, 0.0f));
        shape.color0 = color;
        rDraw.drawShape(shape, 6);
    }

    void drawQuad(TypedDraw& rDraw, const Vec3f* pCorners, f32 sLeft, f32 tTop, f32 sRight, f32 tBottom, u32 color) {
        NebulaShapeInstance shape = shapeOf(NEBULA_SHAPE_QUAD);
        put(shape.origin, pCorners[0]);
        put(shape.a, pCorners[1]);
        put(shape.b, pCorners[2]);
        put(shape.c, pCorners[3]);
        shape.color0 = color;
        shape.e[0] = sLeft;
        shape.e[1] = tTop;
        shape.e[2] = sRight;
        shape.e[3] = tBottom;
        rDraw.drawShape(shape, 6);
    }

    void drawFillBox3D(TypedDraw& rDraw, const Vec3f& rCenter, const Vec3f& rHeight, const Vec3f& rSide, const Vec3f& rFront, u32 color) {
        // The six faces from the same sums as below, in the same order (shape_instances.hlsl).
        NebulaShapeInstance shape = shapeOf(NEBULA_SHAPE_BOX);
        put(shape.origin, rCenter);
        put(shape.a, rHeight);
        put(shape.b, rSide);
        put(shape.c, rFront);
        shape.color0 = color;
        rDraw.drawShape(shape, 36);
    }

    void cameraInit3D() {
        MR::loadProjectionMtx();
    }

    void cameraInit2D() {
        const Vec3f camLoc(MR::getScreenWidth() / 2.0f, MR::getScreenHeight() / 2.0f, -30.0f);
        const Vec3f objPt(MR::getScreenWidth() / 2.0f, MR::getScreenHeight() / 2.0f, 0.0f);
        const Vec3f up(0, -10, 0);

        f32 width, nearZ, farZ, height;
        nearZ = 0.0f;
        farZ = 1.0f;
        width = MR::getScreenWidth() / 2;
        height = MR::getScreenHeight() / 2;
        Mtx44 projection;
        NebulaMtxOrtho(projection, height, -height, -width, width, nearZ, -farZ);
        MR::useOrthographic(projection);
        MR::setDefaultViewportAndScissor();
    }

    void project2D(Vec3f* pDest, const Vec3f& rPosition) {
        // The point in the camera's view, the camera's projection in the host's depth terms (1 at the near plane, 0 at
        // the far one), then the viewport of the view draws take now (left, top, width, height, near, far).
        const Frame::View camera = MR::cameraView();
        const f32* viewport = camera.mViewport;
        const f32 (*rProjection)[4] = camera.mProjection;
        const Pos3f& rView = MR::getCameraViewMtx();
        const f32 eyeX = rView.mMtx[0][0] * rPosition.x + rView.mMtx[0][1] * rPosition.y + rView.mMtx[0][2] * rPosition.z + rView.mMtx[0][3];
        const f32 eyeY = rView.mMtx[1][0] * rPosition.x + rView.mMtx[1][1] * rPosition.y + rView.mMtx[1][2] * rPosition.z + rView.mMtx[1][3];
        const f32 eyeZ = rView.mMtx[2][0] * rPosition.x + rView.mMtx[2][1] * rPosition.y + rView.mMtx[2][2] * rPosition.z + rView.mMtx[2][3];
        const f32 clipX = eyeX * rProjection[0][0] + eyeZ * rProjection[0][2];
        const f32 clipY = eyeY * rProjection[1][1] + eyeZ * rProjection[1][2];
        const f32 clipZ = eyeZ * rProjection[2][2] + rProjection[2][3];
        const f32 invW = 1.0f / -eyeZ;
        pDest->x = (clipX * viewport[2] / 2 * invW + viewport[0] + viewport[2] / 2) * MR::getScreenWidth();
        pDest->y = (-clipY * viewport[3] / 2 * invW + viewport[1] + viewport[3] / 2) * MR::getScreenHeight();
        pDest->z = viewport[5] - clipZ * (viewport[5] - viewport[4]) * invW;
    }

    void project2D(Vec2f* pDest, const Vec3f& rPosition) {
        Vec3f screen;
        project2D(&screen, rPosition);
        pDest->x = screen.x;
        pDest->y = screen.y;
    }

};  // namespace TDDraw

