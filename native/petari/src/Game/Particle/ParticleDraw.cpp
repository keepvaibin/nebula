#include "Game/Particle/ParticleDraw.hpp"
#include "Game/Particle/EmitterCore.hpp"
#include "Game/Particle/ParticleCore.hpp"
#include "Game/Particle/ParticleResources.hpp"
#include "Game/Particle/ParticleShape.hpp"
#include "Game/Particle/ParticleList.hpp"
#include "Game/Render/FrameList.hpp"
#include "Game/Render/TypedDraw.hpp"
#include "Game/System/NebulaFrameClock.hpp"
#include "Game/Util/MathUtil.hpp"
#include <nebula_math.h>
#include <string.h>

// What the emitters draw, as runs of one material: every particle a shape (NebulaParticleShape) in the frame's instance
// rows, built by the vertex stage from the camera of the picture drawn. Everything a particle changes rides on it; a new
// image, size or material ends the run.
namespace {
    // The shapes' coordinates: the corner's own, two rows of the shape's animation, or the emitter's projection.
    enum { TexMtx_None, TexMtx_Rows, TexMtx_Projection };

    // The particles' run of a writer of lists (G3.6: each its own, Frame::local).
    struct DrawState {
        // What the corners that follow are drawn as (points, lines or a stripe's strip).
        u8 mBatchPrimitive = NEBULA_PRIMITIVE_POINTS;
        // The shapes' run: the first of the frame's instance rows, how many shapes, and the vertices each draws (6 a quad,
        // 12 two); a stripe's run is one shape more than it draws (the last joins none).
        u32 mRunFirst = 0;
        u32 mRunCount = 0;
        u32 mRunVertices = 6;
        bool mRunStripe = false;
        u32 mSource = 0;
        Mtx mCamera;
        // The particle being drawn; whether this is its first draw of the game frame.
        ParticleCore* mParticle = nullptr;
        bool mFresh = false;
        u32 mTexMtxMode = TexMtx_None;
        // The image in place 0 (a particle's animation changes it; repeats do not end the run).
        s32 mBatchImage = -1;
        // The animation frame of the coordinates that follow; a point's or line's size in lines of the 456-line picture.
        f32 mCoordFrame = 0.0f;
        f32 mShapeSize = 0.0f;
        // A line's or stripe's first corner, waiting for its second.
        f32 mPendingNow[3];
        f32 mPendingBefore[3];
    };

    DrawState& drawerState() {
        return Frame::local< DrawState >(Frame::Local_ParticleDraw);
    }

    // A move beyond this in one game frame is a jump, not motion: nothing draws the way between.
    const f32 cJumpSquared = 2000.0f * 2000.0f;

    bool jumped(const f32* pFrom, f32 x, f32 y, f32 z) {
        const f32 dx = x - pFrom[0];
        const f32 dy = y - pFrom[1];
        const f32 dz = z - pFrom[2];
        return dx * dx + dy * dy + dz * dz > cJumpSquared;
    }

    // The particle's first write of a game frame. It continues from the game frame before only if it wrote then: what it
    // wrote becomes its place a frame ago. A particle that was reached and skipped (invisible, no direction) wrote
    // nothing, so a frame it sat out starts it over at its new place instead of at an older one.
    void startFrame(ParticleCore* pParticle) {
        DrawState& rLocal = drawerState();
        rLocal.mFresh = false;
        const u32 frame = NebulaFrameClock::count();
        pParticle->mDrawnContinues = pParticle->mDrawnFrame + 1 == frame;
        pParticle->mDrawnFrame = frame;
        if (pParticle->mDrawnContinues) {
            memcpy(pParticle->mDrawnBefore, pParticle->mDrawnNow, sizeof(pParticle->mDrawnBefore));
        }
    }

    // Place `index` (0-3) of the particle: kept with where it was a game frame ago, which starts over at a jump or
    // after a frame it was not drawn in.
    void keep(u32 index, f32 x, f32 y, f32 z, f32*& rpNow, f32*& rpBefore) {
        DrawState& rLocal = drawerState();
        if (rLocal.mFresh) {
            startFrame(rLocal.mParticle);
        }
        rpNow = rLocal.mParticle->mDrawnNow + index * 3;
        rpBefore = rLocal.mParticle->mDrawnBefore + index * 3;
        rpNow[0] = x;
        rpNow[1] = y;
        rpNow[2] = z;
        if (!rLocal.mParticle->mDrawnContinues || jumped(rpBefore, x, y, z)) {
            rpBefore[0] = x;
            rpBefore[1] = y;
            rpBefore[2] = z;
        }
    }

    u32 coordBits() {
        DrawState& rLocal = drawerState();
        return rLocal.mTexMtxMode == TexMtx_Rows ? NEBULA_PARTICLE_COORD_ROWS
               : rLocal.mTexMtxMode == TexMtx_Projection ? NEBULA_PARTICLE_COORD_PROJECTION
                                                  : 0u;
    }

    void put3(f32* pOut, const f32* pIn) {
        pOut[0] = pIn[0];
        pOut[1] = pIn[1];
        pOut[2] = pIn[2];
    }

    // The run's next shape, its colours and frame filled: a run is consecutive rows of one vertex count; a stripe's
    // stands alone.
    NebulaParticleShape& shapeOut(u32 kind, u32 vertices, bool stripe, const f32* pNow, const f32* pBefore) {
        DrawState& rLocal = drawerState();
        const u32 rows = sizeof(NebulaParticleShape) / 16;
        if (rLocal.mRunCount != 0 &&
            (rLocal.mRunVertices != vertices || rLocal.mRunStripe != stripe || FrameRing::instanceRowCount() != rLocal.mRunFirst + rLocal.mRunCount * rows)) {
            ParticleDraw::flush();
        }
        if (rLocal.mRunCount == 0) {
            rLocal.mRunFirst = FrameRing::instanceRowCount();
            rLocal.mRunVertices = vertices;
            rLocal.mRunStripe = stripe;
        }
        u32 first;
        NebulaParticleShape& rOut = *static_cast< NebulaParticleShape* >(FrameRing::instanceRows(rows, &first));
        rLocal.mRunCount++;
        put3(rOut.now, pNow);
        rOut.kind = kind | coordBits();
        put3(rOut.before, pBefore);
        rOut.prm = ParticleMaterial::prmWord();
        rOut.env = ParticleMaterial::envWord();
        rOut.frame = rLocal.mCoordFrame;
        rOut.colour_mode = ParticleMaterial::colourMode() + 1;
        return rOut;
    }

    // A point, or a line's or stripe's second corner (the first waits): its shape.
    const f32 cZero[3] = {0.0f, 0.0f, 0.0f};

    void cornerShape(u32 index, const f32* pNow, const f32* pBefore, f32 t) {
        DrawState& rLocal = drawerState();
        if (rLocal.mBatchPrimitive == NEBULA_PRIMITIVE_POINTS) {
            NebulaParticleShape& rOut = shapeOut(NEBULA_PARTICLE_POINT, 6, false, pNow, pBefore);
            put3(rOut.a, cZero);
            put3(rOut.b, cZero);
            const f32 c[3] = {rLocal.mShapeSize, 0.0f, 0.0f};
            put3(rOut.c, c);
            return;
        }
        if ((index & 1) == 0) {
            put3(rLocal.mPendingNow, pNow);
            put3(rLocal.mPendingBefore, pBefore);
            return;
        }
        const bool stripe = rLocal.mBatchPrimitive == NEBULA_PRIMITIVE_TRIANGLE_STRIP;
        NebulaParticleShape& rOut = shapeOut(stripe ? NEBULA_PARTICLE_STRIPE : NEBULA_PARTICLE_LINE, 6, stripe, rLocal.mPendingNow, rLocal.mPendingBefore);
        put3(rOut.a, pNow);
        put3(rOut.b, pBefore);
        const f32 c[3] = {stripe ? t : rLocal.mShapeSize, 0.0f, 0.0f};
        put3(rOut.c, c);
    }
}  // namespace

namespace ParticleDraw {
    void camera(const f32 (*pMtx)[4]) {
        DrawState& rLocal = drawerState();
        memcpy(rLocal.mCamera, pMtx, sizeof(Mtx));
    }

    void primitive(u8 primitive) {
        DrawState& rLocal = drawerState();
        // A stripe starts a run of its own; points and lines join the run.
        if (primitive == NEBULA_PRIMITIVE_TRIANGLE_STRIP) {
            flush();
        }
        rLocal.mBatchPrimitive = primitive;
    }

    // The particle to draw next; its first write of the game frame starts its frame.
    void particle(ParticleCore* pParticle) {
        DrawState& rLocal = drawerState();
        rLocal.mParticle = pParticle;
        rLocal.mFresh = pParticle->mDrawnFrame != NebulaFrameClock::count();
    }

    void corner(u32 index, f32 x, f32 y, f32 z, f32 /*s*/, f32 t) {
        f32* pNow;
        f32* pBefore;
        keep(index, x, y, z, pNow, pBefore);
        cornerShape(index, pNow, pBefore, t);
    }

    void clearCoord() {
        DrawState& rLocal = drawerState();
        rLocal.mTexMtxMode = TexMtx_None;
    }

    void coordRows() {
        DrawState& rLocal = drawerState();
        rLocal.mTexMtxMode = TexMtx_Rows;
    }

    void image(EmitterWork* pWork, s32 image) {
        DrawState& rLocal = drawerState();
        if (image != rLocal.mBatchImage) {
            flush();
            rLocal.mBatchImage = image;
            pWork->mpResMgr->use(image, 0);
        }
    }

    void begin() {
        DrawState& rLocal = drawerState();
        flush();
        rLocal.mParticle = nullptr;
        rLocal.mTexMtxMode = TexMtx_None;
        rLocal.mBatchImage = -1;
        rLocal.mCoordFrame = 0.0f;
        rLocal.mShapeSize = 0.0f;
    }

    void shape(u32 kind, const Vec3f& rAt, const f32* pA, const f32* pB, const f32* pC, bool crossed) {
        f32* pNow;
        f32* pBefore;
        keep(0, rAt.x, rAt.y, rAt.z, pNow, pBefore);
        NebulaParticleShape& rOut = shapeOut(kind, crossed ? 12 : 6, false, pNow, pBefore);
        put3(rOut.a, pA);
        put3(rOut.b, pB);
        put3(rOut.c, pC);
    }

    void shapeMatrix(const f32 (*pMtx)[4], bool crossed) {
        const f32 a[3] = {pMtx[0][0], pMtx[1][0], pMtx[2][0]};
        const f32 b[3] = {pMtx[0][1], pMtx[1][1], pMtx[2][1]};
        const f32 c[3] = {pMtx[0][2], pMtx[1][2], pMtx[2][2]};
        shape(NEBULA_PARTICLE_WORLD, Vec3f(pMtx[0][3], pMtx[1][3], pMtx[2][3]), a, b, c, crossed);
    }

    void setCoordFrame(f32 frame) {
        DrawState& rLocal = drawerState();
        rLocal.mCoordFrame = frame;
    }

    void size(f32 pixels) {
        DrawState& rLocal = drawerState();
        rLocal.mShapeSize = pixels;
    }

    void setSource(u32 source) {
        DrawState& rLocal = drawerState();
        rLocal.mSource = source;
    }

    void flush() {
        DrawState& rLocal = drawerState();
        if (rLocal.mRunCount == 0) {
            return;
        }
        if (const u32 count = rLocal.mRunStripe ? rLocal.mRunCount - 1 : rLocal.mRunCount) {
            TypedDraw site(ParticleMaterial::material(), nullptr, rLocal.mCamera);
            site.setSource(rLocal.mSource);
            site.drawParticleShapes(rLocal.mRunFirst, count, rLocal.mRunVertices);
        }
        rLocal.mRunCount = 0;
    }
}  // namespace ParticleDraw

namespace {
    // The emitter's projection under the shape's coordinate animation at the emitter's age (its type 2).
    void prjAnim(EmitterWork const* pWork, Mtx out) {
        f32 frame = pWork->mpEmtr->getAge();
        const ParticleShape* pShape = pWork->mpRes->getBsp();
        f32 pivotS = 0.5f * (1.0f + pShape->getTilingS());
        f32 pivotT = 0.5f * (1.0f + pShape->getTilingT());
        f32 translationS = (frame * pShape->getIncTransX()) + pShape->getInitTransX();
        f32 translationT = (frame * pShape->getIncTransY()) + pShape->getInitTransY();
        f32 scaleS = (frame * pShape->getIncScaleX()) + pShape->getInitScaleX();
        f32 scaleT = (frame * pShape->getIncScaleY()) + pShape->getInitScaleY();
        s32 angle = (frame * pShape->getIncRot()) + pShape->getInitRot();
        f32 sin = Angle::sinShort(angle);
        f32 cos = Angle::cosShort(angle);
        Mtx matrix;
        matrix[0][0] = scaleS * cos;
        matrix[0][1] = -scaleS * sin;
        matrix[0][2] = (pivotS + (scaleS * ((sin * (pivotT + translationT)) - (cos * (pivotS + translationS)))));
        matrix[0][3] = 0.0f;
        matrix[1][0] = scaleT * sin;
        matrix[1][1] = scaleT * cos;
        matrix[1][2] = (pivotT + (-scaleT * ((sin * (pivotS + translationS)) + (cos * (pivotT + translationT)))));
        matrix[1][3] = 0.0f;
        matrix[2][0] = 0.0f;
        matrix[2][1] = 0.0f;
        matrix[2][2] = 1.0f;
        matrix[2][3] = 0.0f;
        NebulaMtxConcat(matrix, pWork->mPrjMtx, out);
    }
}  // namespace

void ParticleDraw::projection(EmitterWork* pWork) {
    DrawState& rLocal = drawerState();
    if (pWork->mPrjType == 0) {
        return;
    }
    Mtx rows;
    if (pWork->mPrjType == 2) {
        prjAnim(pWork, rows);
    } else {
        NebulaMtxCopy(pWork->mPrjMtx, rows);
    }
    ParticleMaterial::projection(rows);
    rLocal.mTexMtxMode = TexMtx_Projection;
}

namespace {
    void dirTypeVel(EmitterWork const* /*pWork*/, ParticleCore const* pParticle, Vec3f* pDirection) {
        pParticle->getVelVec(*pDirection);
    }

    void dirTypePos(EmitterWork const* /*pWork*/, ParticleCore const* pParticle, Vec3f* pDirection) {
        pParticle->getLocalPosition(*pDirection);
    }

    void dirTypePosInv(EmitterWork const* /*pWork*/, ParticleCore const* pParticle, Vec3f* pDirection) {
        pParticle->getLocalPosition(*pDirection);
        pDirection->negate();
    }

    void dirTypeEmtrDir(EmitterWork const* pWork, ParticleCore const* /*pParticle*/, Vec3f* pDirection) {
        pDirection->set(pWork->mGlobalEmtrDir);
    }

    void dirTypePrevPtcl(EmitterWork const* pWork, ParticleCore const* pParticle, Vec3f* pDirection) {
        Vec3f position;
        pParticle->getGlobalPosition(position);
        ParticleSlot* pEnd = pWork->mpAlivePtcl->getEnd();
        ParticleSlot* pPrev = pWork->mpCurNode->getPrev();

        if (pEnd != pPrev) {
            ParticleCore* pPrevious = pWork->mpCurNode->getPrev()->getObject();
            pPrevious->getGlobalPosition(*pDirection);
        } else {
            pWork->mpEmtr->calcEmitterGlobalPosition(pDirection);
        }

        pDirection->sub(position);
    }

    void rotTypeY(f32 sin, f32 cos, Mtx& rMtx) {
        rMtx[0][0] = cos;
        rMtx[0][1] = 0.0f;
        rMtx[0][2] = -sin;
        rMtx[0][3] = 0.0f;
        rMtx[1][0] = 0.0f;
        rMtx[1][1] = 1.0f;
        rMtx[1][2] = 0.0f;
        rMtx[1][3] = 0.0f;
        rMtx[2][0] = sin;
        rMtx[2][1] = 0.0f;
        rMtx[2][2] = cos;
        rMtx[2][3] = 0.0f;
    }

    void rotTypeX(f32 sin, f32 cos, Mtx& rMtx) {
        rMtx[0][0] = 1.0f;
        rMtx[0][1] = 0.0f;
        rMtx[0][2] = 0.0f;
        rMtx[0][3] = 0.0f;
        rMtx[1][0] = 0.0f;
        rMtx[1][1] = cos;
        rMtx[1][2] = -sin;
        rMtx[1][3] = 0.0f;
        rMtx[2][0] = 0.0f;
        rMtx[2][1] = sin;
        rMtx[2][2] = cos;
        rMtx[2][3] = 0.0f;
    }

    void rotTypeZ(f32 sin, f32 cos, Mtx& rMtx) {
        rMtx[0][0] = cos;
        rMtx[0][1] = -sin;
        rMtx[0][2] = 0.0f;
        rMtx[0][3] = 0.0f;
        rMtx[1][0] = sin;
        rMtx[1][1] = cos;
        rMtx[1][2] = 0.0f;
        rMtx[1][3] = 0.0f;
        rMtx[2][0] = 0.0f;
        rMtx[2][1] = 0.0f;
        rMtx[2][2] = 1.0f;
        rMtx[2][3] = 0.0f;
    }

    void rotTypeXYZ(f32 sin, f32 cos, Mtx& rMtx) {
        f32 third = 0.333333f * (1.0f - cos);
        f32 scaledSin = 0.57735f * sin;
        f32 plus = third + scaledSin;
        rMtx[0][0] = (third + cos);
        rMtx[0][1] = (third - scaledSin);
        rMtx[0][2] = plus;
        rMtx[0][3] = 0.0f;
        rMtx[1][0] = plus;
        rMtx[1][1] = (third + cos);
        rMtx[1][2] = (third - scaledSin);
        rMtx[1][3] = 0.0f;
        rMtx[2][0] = (third - scaledSin);
        rMtx[2][1] = plus;
        rMtx[2][2] = (third + cos);
        rMtx[2][3] = 0.0f;
    }

    void basePlaneTypeXY(MtxPtr pMtx, f32 scaleX, f32 scaleY) {
        pMtx[0][0] *= scaleX;
        pMtx[1][0] *= scaleX;
        pMtx[2][0] *= scaleX;
        pMtx[0][1] *= scaleY;
        pMtx[1][1] *= scaleY;
        pMtx[2][1] *= scaleY;
    }

    void basePlaneTypeXZ(MtxPtr pMtx, f32 scaleX, f32 scaleY) {
        pMtx[0][0] *= scaleX;
        pMtx[1][0] *= scaleX;
        pMtx[2][0] *= scaleX;
        pMtx[0][2] *= scaleY;
        pMtx[1][2] *= scaleY;
        pMtx[2][2] *= scaleY;
    }

    void basePlaneTypeX(MtxPtr pMtx, f32 scaleX, f32 scaleY) {
        pMtx[0][0] *= scaleX;
        pMtx[1][0] *= scaleX;
        pMtx[2][0] *= scaleX;
        pMtx[0][1] *= scaleY;
        pMtx[1][1] *= scaleY;
        pMtx[2][1] *= scaleY;
        pMtx[0][2] *= scaleX;
        pMtx[1][2] *= scaleX;
        pMtx[2][2] *= scaleX;
    }

    // The way a particle faces by the emitter's type: its velocity, its place, away from its place, the emitter's
    // direction, toward the particle before it (or the emitter).
    void particleDirection(EmitterWork const* pWork, ParticleCore const* pParticle, Vec3f* pDirection) {
        switch (pWork->mDirType) {
        case 1:
            dirTypePos(pWork, pParticle, pDirection);
            break;
        case 2:
            dirTypePosInv(pWork, pParticle, pDirection);
            break;
        case 3:
            dirTypeEmtrDir(pWork, pParticle, pDirection);
            break;
        case 4:
            dirTypePrevPtcl(pWork, pParticle, pDirection);
            break;
        default:
            dirTypeVel(pWork, pParticle, pDirection);
            break;
        }
    }

    // The turn by the emitter's rotation type: about y (0 and 4), x, z, or the diagonal.
    void rotationOf(u32 type, f32 sin, f32 cos, Mtx& rMtx) {
        switch (type) {
        case 1:
            rotTypeX(sin, cos, rMtx);
            break;
        case 2:
            rotTypeZ(sin, cos, rMtx);
            break;
        case 3:
            rotTypeXYZ(sin, cos, rMtx);
            break;
        default:
            rotTypeY(sin, cos, rMtx);
            break;
        }
    }

    // The size on the shape's plane: xy, xz, or x across both.
    void scalePlane(u32 type, MtxPtr pMtx, f32 scaleX, f32 scaleY) {
        switch (type) {
        case 1:
            basePlaneTypeXZ(pMtx, scaleX, scaleY);
            break;
        case 2:
            basePlaneTypeX(pMtx, scaleX, scaleY);
            break;
        default:
            basePlaneTypeXY(pMtx, scaleX, scaleY);
            break;
        }
    }
}  // namespace

// A camera-facing quad at the particle, scaled, in view space.
void ParticleDrawBillboard(EmitterWork* work, ParticleCore* ptcl) {
    if (ptcl->checkStatus(ParticleStatus_Invisible) == 0) {
        const f32 a[3] = {work->mGlobalPtclScl.x * ptcl->mParticleScaleX, work->mGlobalPtclScl.y * ptcl->mParticleScaleY, 0.0f};
        const f32 b[3] = {1.0f, 0.0f, 0.0f};
        const f32 c[3] = {0.0f, 0.0f, 0.0f};
        ParticleDraw::shape(NEBULA_PARTICLE_BILLBOARD, ptcl->mPosition, a, b, c, false);
        return;
    }
}

// The billboard turned by the particle's angle about the view axis.
void ParticleDrawRotBillboard(EmitterWork* work, ParticleCore* ptcl) {
    if (ptcl->checkStatus(ParticleStatus_Invisible) == 0) {
        f32 sinRot, cosRot;
        Angle::sinCosShort(ptcl->mRotateAngle, &sinRot, &cosRot);
        const f32 a[3] = {work->mGlobalPtclScl.x * ptcl->mParticleScaleX, work->mGlobalPtclScl.y * ptcl->mParticleScaleY, sinRot};
        const f32 b[3] = {cosRot, 0.0f, 0.0f};
        const f32 c[3] = {0.0f, 0.0f, 0.0f};
        ParticleDraw::shape(NEBULA_PARTICLE_BILLBOARD, ptcl->mPosition, a, b, c, false);
        return;
    }
}

// A world-space plane: the emitter's rotation axis and plane type, at the particle.
void ParticleDrawRotation(EmitterWork* work, ParticleCore* ptcl) {
    if (ptcl->checkStatus(ParticleStatus_Invisible) == 0) {
        f32 sinRot, cosRot;
        Angle::sinCosShort(ptcl->mRotateAngle, &sinRot, &cosRot);
        f32 particleX = work->mGlobalPtclScl.x * ptcl->mParticleScaleX;
        f32 particleY = work->mGlobalPtclScl.y * ptcl->mParticleScaleY;
        Mtx mtx;
        rotationOf(work->mRotType, sinRot, cosRot, mtx);
        scalePlane(work->mPlaneType, mtx, particleX, particleY);
        mtx[0][3] = ptcl->mPosition.x;
        mtx[1][3] = ptcl->mPosition.y;
        mtx[2][3] = ptcl->mPosition.z;
        ParticleDraw::shapeMatrix(mtx, work->mListType != 0);
        return;
    }
}

void ParticleDrawPoint(EmitterWork* /*work*/, ParticleCore* ptcl) {
    if (!!(ptcl->mStatus & ParticleStatus_Invisible)) {
        return;
    }

    ParticleDraw::primitive(NEBULA_PRIMITIVE_POINTS);
    ParticleDraw::corner(0, ptcl->mPosition.x, ptcl->mPosition.y, ptcl->mPosition.z, 0.0f, 0.0f);
}

void ParticleDrawDirection(EmitterWork* pWork, ParticleCore* pParticle) {
    if (pParticle->checkStatus(8)) {
        return;
    }

    Vec3f direction;
    Vec3f side;
    particleDirection(pWork, pParticle, &direction);
    if (MR::isNearZero(direction)) {
        return;
    }

    MR::normalize(&direction);
    side.cross(pParticle->mBaseAxis, direction);
    if (MR::isNearZero(side)) {
        return;
    }

    MR::normalize(&side);
    // The axis square to the direction and side, as the step rebuilt it (P-262: the draw only reads the particle's).
    Vec3f axis;
    axis.cross(direction, side);
    MR::normalize(&axis);
    f32 scaleX = pWork->mGlobalPtclScl.x * pParticle->mParticleScaleX;
    f32 scaleY = pWork->mGlobalPtclScl.y * pParticle->mParticleScaleY;
    Mtx matrix;
    matrix[0][0] = axis.x;
    matrix[0][1] = direction.x;
    matrix[0][2] = side.x;
    matrix[0][3] = pParticle->mPosition.x;
    matrix[1][0] = axis.y;
    matrix[1][1] = direction.y;
    matrix[1][2] = side.y;
    matrix[1][3] = pParticle->mPosition.y;
    matrix[2][0] = axis.z;
    matrix[2][1] = direction.z;
    matrix[2][2] = side.z;
    matrix[2][3] = pParticle->mPosition.z;
    scalePlane(pWork->mPlaneType, matrix, scaleX, scaleY);
    ParticleDraw::shapeMatrix(matrix, pWork->mListType != 0);
}

void ParticleDrawRotDirection(EmitterWork* pWork, ParticleCore* pParticle) {
    if (pParticle->checkStatus(8)) {
        return;
    }

    f32 sin = Angle::sinShort(pParticle->mRotateAngle);
    f32 cos = Angle::cosShort(pParticle->mRotateAngle);
    Vec3f direction;
    Vec3f side;
    particleDirection(pWork, pParticle, &direction);
    if (MR::isNearZero(direction)) {
        return;
    }

    MR::normalize(&direction);
    side.cross(pParticle->mBaseAxis, direction);
    if (MR::isNearZero(side)) {
        return;
    }

    MR::normalize(&side);
    // The axis square to the direction and side, as the step rebuilt it (P-262: the draw only reads the particle's).
    Vec3f axis;
    axis.cross(direction, side);
    MR::normalize(&axis);
    f32 scaleX = pWork->mGlobalPtclScl.x * pParticle->mParticleScaleX;
    f32 scaleY = pWork->mGlobalPtclScl.y * pParticle->mParticleScaleY;
    Mtx rotation;
    Mtx matrix;
    rotationOf(pWork->mRotType, sin, cos, rotation);
    scalePlane(pWork->mPlaneType, rotation, scaleX, scaleY);
    matrix[0][0] = axis.x;
    matrix[0][1] = direction.x;
    matrix[0][2] = side.x;
    matrix[0][3] = pParticle->mPosition.x;
    matrix[1][0] = axis.y;
    matrix[1][1] = direction.y;
    matrix[1][2] = side.y;
    matrix[1][3] = pParticle->mPosition.y;
    matrix[2][0] = axis.z;
    matrix[2][1] = direction.z;
    matrix[2][2] = side.z;
    matrix[2][3] = pParticle->mPosition.z;
    NebulaMtxConcat(matrix, rotation, rotation);
    ParticleDraw::shapeMatrix(rotation, pWork->mListType != 0);
}

void ParticleDrawDBillboard(EmitterWork* pWork, ParticleCore* pParticle) {
    if (pParticle->checkStatus(8)) {
        return;
    }

    Vec3f direction;
    particleDirection(pWork, pParticle, &direction);
    const f32 a[3] = {pWork->mGlobalPtclScl.x * pParticle->mParticleScaleX, pWork->mGlobalPtclScl.y * pParticle->mParticleScaleY, 0.0f};
    const f32 b[3] = {direction.x, direction.y, direction.z};
    const f32 c[3] = {0.0f, 0.0f, 0.0f};
    ParticleDraw::shape(NEBULA_PARTICLE_D_BILLBOARD, pParticle->mPosition, a, b, c, false);
}

void ParticleDrawYBillboard(EmitterWork* pWork, ParticleCore* pParticle) {
    if (pParticle->checkStatus(8)) {
        return;
    }
    const f32 a[3] = {pWork->mGlobalPtclScl.x * pParticle->mParticleScaleX, pWork->mGlobalPtclScl.y * pParticle->mParticleScaleY, 0.0f};
    const f32 b[3] = {1.0f, 0.0f, 0.0f};
    const f32 c[3] = {0.0f, 0.0f, 0.0f};
    ParticleDraw::shape(NEBULA_PARTICLE_Y_BILLBOARD, pParticle->mPosition, a, b, c, false);
}

void ParticleDrawRotYBillboard(EmitterWork* pWork, ParticleCore* pParticle) {
    if (pParticle->checkStatus(8)) {
        return;
    }
    const f32 a[3] = {pWork->mGlobalPtclScl.x * pParticle->mParticleScaleX, pWork->mGlobalPtclScl.y * pParticle->mParticleScaleY,
                      Angle::sinShort(pParticle->mRotateAngle)};
    const f32 b[3] = {Angle::cosShort(pParticle->mRotateAngle), 0.0f, 0.0f};
    const f32 c[3] = {0.0f, 0.0f, 0.0f};
    ParticleDraw::shape(NEBULA_PARTICLE_Y_BILLBOARD, pParticle->mPosition, a, b, c, false);
}

void ParticleDrawLine(EmitterWork* pWork, ParticleCore* pParticle) {
    if (pParticle->checkStatus(8)) {
        return;
    }

    Vec3f position(pParticle->mPosition);
    Vec3f end;
    end.set(pParticle->mVelocity);
    if (MR::isNearZero(end)) {
        return;
    }

    end.setLength(pWork->mGlobalPtclScl.y * (25.0f * pParticle->mParticleScaleY));
    end.sub(position, end);
    ParticleDraw::primitive(NEBULA_PRIMITIVE_LINES);
    ParticleDraw::corner(0, position.x, position.y, position.z, 0.0f, 0.0f);
    ParticleDraw::corner(1, end.x, end.y, end.z, 0.0f, 1.0f);
}

void ParticleDrawStripe(EmitterWork* pWork) {
    const u32 count = pWork->mpAlivePtcl->getNum();
    ParticleShape* pShape = pWork->mpRes->getBsp();
    if (count < 2) {
        return;
    }

    f32 texCoord = 0.0f;
    f32 texStep = 1.0f / (count - 1.0f);
    f32 leftWidth = (1.0f + pWork->mPivot.x) * (25.0f * pWork->mGlobalPtclScl.x);
    f32 rightWidth = (1.0f - pWork->mPivot.x) * (25.0f * pWork->mGlobalPtclScl.x);
    ParticleSlot* pFirst;
    bool backward = false;
    if (pShape->isDrawFwdAhead()) {
        texCoord = 1.0f;
        texStep = -texStep;
        pFirst = pWork->mpAlivePtcl->getLast();
        backward = true;
    } else {
        pFirst = pWork->mpAlivePtcl->getFirst();
    }

    Vec3f position;
    Vec3f direction;
    Vec3f side;
    Vec3f vertices[2];
    Mtx matrix;
    ParticleDraw::primitive(NEBULA_PRIMITIVE_TRIANGLE_STRIP);
    for (ParticleSlot* pNode = pFirst; pNode != pWork->mpAlivePtcl->getEnd();) {
        ParticleCore* pParticle = pNode->getObject();
        pWork->mpCurNode = pNode;
        ParticleDraw::particle(pParticle);
        position.set(pParticle->mPosition);
        f32 sin = Angle::sinShort(pParticle->mRotateAngle);
        f32 cos = Angle::cosShort(pParticle->mRotateAngle);
        vertices[0].set(-pParticle->mParticleScaleX * leftWidth, 0.0f, 0.0f);
        vertices[0].set< f32 >(vertices[0].x * cos, 0.0f, vertices[0].x * sin);
        vertices[1].set< f32 >(pParticle->mParticleScaleX * rightWidth, 0.0f, 0.0f);
        vertices[1].set< f32 >(vertices[1].x * cos, 0.0f, vertices[1].x * sin);
        particleDirection(pWork, pParticle, &direction);
        if (MR::isNearZero(direction)) {
            direction.set< f32 >(0.0f, 1.0f, 0.0f);
        } else {
            MR::normalize(&direction);
        }

        NebulaVecCrossProduct(&pParticle->mBaseAxis, &direction, &side);
        if (MR::isNearZero(side)) {
            side.set< f32 >(1.0f, 0.0f, 0.0f);
        } else {
            MR::normalize(&side);
        }

        // The axis as the step rebuilt it (P-262: the draw only reads the particle's).
        Vec3f axis;
        NebulaVecCrossProduct(&direction, &side, &axis);
        MR::normalize(&axis);
        matrix[0][0] = side.x;
        matrix[0][1] = direction.x;
        matrix[0][2] = axis.x;
        matrix[0][3] = 0.0f;
        matrix[1][0] = side.y;
        matrix[1][1] = direction.y;
        matrix[1][2] = axis.y;
        matrix[1][3] = 0.0f;
        matrix[2][0] = side.z;
        matrix[2][1] = direction.z;
        matrix[2][2] = axis.z;
        matrix[2][3] = 0.0f;
        NebulaMtxMultVecArraySR(matrix, vertices, vertices, 2);
        ParticleDraw::corner(0, vertices[0].x + position.x, vertices[0].y + position.y, vertices[0].z + position.z, 0.0f, texCoord);
        ParticleDraw::corner(1, vertices[1].x + position.x, vertices[1].y + position.y, vertices[1].z + position.z, 1.0f, texCoord);
        pNode = backward ? pNode->getPrev() : pNode->getNext();
        texCoord += texStep;
    }
}

void ParticleDrawStripeX(EmitterWork* pWork) {
    const u32 count = pWork->mpAlivePtcl->getNum();
    ParticleShape* pShape = pWork->mpRes->getBsp();
    if (count < 2) {
        return;
    }

    f32 startTexCoord = 0.0f;
    f32 texCoord = 0.0f;
    f32 texStep = 1.0f / (count - 1.0f);
    f32 leftWidth = (1.0f + pWork->mPivot.x) * (25.0f * pWork->mGlobalPtclScl.x);
    f32 rightWidth = (1.0f - pWork->mPivot.x) * (25.0f * pWork->mGlobalPtclScl.x);
    f32 topWidth = (1.0f + pWork->mPivot.y) * (25.0f * pWork->mGlobalPtclScl.y);
    f32 bottomWidth = (1.0f - pWork->mPivot.y) * (25.0f * pWork->mGlobalPtclScl.y);
    ParticleSlot* pFirst;
    bool backward = false;
    if (pShape->isDrawFwdAhead()) {
        texCoord = 1.0f;
        startTexCoord = 1.0f;
        texStep = -texStep;
        pFirst = pWork->mpAlivePtcl->getLast();
        backward = true;
    } else {
        pFirst = pWork->mpAlivePtcl->getFirst();
    }

    Vec3f position;
    Vec3f direction;
    Vec3f side;
    Vec3f vertices[2];
    Mtx matrix;
    ParticleDraw::primitive(NEBULA_PRIMITIVE_TRIANGLE_STRIP);
    for (ParticleSlot* pNode = pFirst; pNode != pWork->mpAlivePtcl->getEnd();) {
        ParticleCore* pParticle = pNode->getObject();
        pWork->mpCurNode = pNode;
        ParticleDraw::particle(pParticle);
        position.set(pParticle->mPosition);
        f32 sin = Angle::sinShort(pParticle->mRotateAngle);
        f32 cos = Angle::cosShort(pParticle->mRotateAngle);
        vertices[0].set(-pParticle->mParticleScaleX * leftWidth, 0.0f, 0.0f);
        vertices[0].set< f32 >(vertices[0].x * cos, 0.0f, vertices[0].x * sin);
        vertices[1].set< f32 >(pParticle->mParticleScaleX * rightWidth, 0.0f, 0.0f);
        vertices[1].set< f32 >(vertices[1].x * cos, 0.0f, vertices[1].x * sin);
        particleDirection(pWork, pParticle, &direction);
        if (MR::isNearZero(direction)) {
            direction.set< f32 >(0.0f, 1.0f, 0.0f);
        } else {
            MR::normalize(&direction);
        }

        NebulaVecCrossProduct(&pParticle->mBaseAxis, &direction, &side);
        if (MR::isNearZero(side)) {
            side.set< f32 >(1.0f, 0.0f, 0.0f);
        } else {
            MR::normalize(&side);
        }

        if (MR::isSameDirection(direction, side, 0.01f)) {
            side.set< f32 >(0.0f, 1.0f, 0.0f);
        }

        // The axis as the step rebuilt it (P-262: the draw only reads the particle's).
        Vec3f axis;
        NebulaVecCrossProduct(&direction, &side, &axis);
        MR::normalize(&axis);
        matrix[0][0] = side.x;
        matrix[0][1] = direction.x;
        matrix[0][2] = axis.x;
        matrix[0][3] = 0.0f;
        matrix[1][0] = side.y;
        matrix[1][1] = direction.y;
        matrix[1][2] = axis.y;
        matrix[1][3] = 0.0f;
        matrix[2][0] = side.z;
        matrix[2][1] = direction.z;
        matrix[2][2] = axis.z;
        matrix[2][3] = 0.0f;
        NebulaMtxMultVecArraySR(matrix, vertices, vertices, 2);
        ParticleDraw::corner(0, vertices[0].x + position.x, vertices[0].y + position.y, vertices[0].z + position.z, 0.0f, texCoord);
        ParticleDraw::corner(1, vertices[1].x + position.x, vertices[1].y + position.y, vertices[1].z + position.z, 1.0f, texCoord);
        pNode = backward ? pNode->getPrev() : pNode->getNext();
        texCoord += texStep;
    }

    texCoord = startTexCoord;
    ParticleDraw::primitive(NEBULA_PRIMITIVE_TRIANGLE_STRIP);
    for (ParticleSlot* pNode = pFirst; pNode != pWork->mpAlivePtcl->getEnd();) {
        ParticleCore* pParticle = pNode->getObject();
        pWork->mpCurNode = pNode;
        ParticleDraw::particle(pParticle);
        position.set(pParticle->mPosition);
        f32 sin = -Angle::sinShort(pParticle->mRotateAngle);
        f32 cos = Angle::cosShort(pParticle->mRotateAngle);
        vertices[0].set(-pParticle->mParticleScaleY * topWidth, 0.0f, 0.0f);
        vertices[0].set< f32 >(vertices[0].x * sin, 0.0f, vertices[0].x * cos);
        vertices[1].set< f32 >(pParticle->mParticleScaleY * bottomWidth, 0.0f, 0.0f);
        vertices[1].set< f32 >(vertices[1].x * sin, 0.0f, vertices[1].x * cos);
        particleDirection(pWork, pParticle, &direction);
        if (MR::isNearZero(direction)) {
            direction.set< f32 >(0.0f, 1.0f, 0.0f);
        } else {
            MR::normalize(&direction);
        }

        NebulaVecCrossProduct(&pParticle->mBaseAxis, &direction, &side);
        if (MR::isNearZero(side)) {
            side.set< f32 >(1.0f, 0.0f, 0.0f);
        } else {
            MR::normalize(&side);
        }

        if (MR::isSameDirection(direction, side, 0.01f)) {
            side.set< f32 >(0.0f, 1.0f, 0.0f);
        }

        // The axis as the step rebuilt it (P-262: the draw only reads the particle's).
        Vec3f axis;
        NebulaVecCrossProduct(&direction, &side, &axis);
        MR::normalize(&axis);
        matrix[0][0] = side.x;
        matrix[0][1] = direction.x;
        matrix[0][2] = axis.x;
        matrix[0][3] = 0.0f;
        matrix[1][0] = side.y;
        matrix[1][1] = direction.y;
        matrix[1][2] = axis.y;
        matrix[1][3] = 0.0f;
        matrix[2][0] = side.z;
        matrix[2][1] = direction.z;
        matrix[2][2] = axis.z;
        matrix[2][3] = 0.0f;
        NebulaMtxMultVecArraySR(matrix, vertices, vertices, 2);
        ParticleDraw::corner(2, vertices[0].x + position.x, vertices[0].y + position.y, vertices[0].z + position.z, 0.0f, texCoord);
        ParticleDraw::corner(3, vertices[1].x + position.x, vertices[1].y + position.y, vertices[1].z + position.z, 1.0f, texCoord);
        pNode = backward ? pNode->getPrev() : pNode->getNext();
        texCoord += texStep;
    }
}

// P-262: as the draws rebuilt the axis (ParticleDrawDirection and ParticleDrawRotDirection for kind 1, skipping what they
// skipped; the stripes' fallbacks for kinds 2 and 3), once a step, in the list's order.
void ParticleRebuildAxes(EmitterWork* pWork, ParticleList* pList, u32 dirType, u32 kind) {
    if (kind == 0) {
        return;
    }
    pWork->mDirType = dirType;
    pWork->mpAlivePtcl = pList;
    for (ParticleSlot* pNode = pList->getFirst(); pNode != pList->getEnd(); pNode = pNode->getNext()) {
        ParticleCore* pParticle = pNode->getObject();
        pWork->mpCurNode = pNode;
        Vec3f direction;
        Vec3f side;
        if (kind == 1) {
            if (pParticle->checkStatus(8)) {
                continue;
            }
            particleDirection(pWork, pParticle, &direction);
            if (MR::isNearZero(direction)) {
                continue;
            }
            MR::normalize(&direction);
            side.cross(pParticle->mBaseAxis, direction);
            if (MR::isNearZero(side)) {
                continue;
            }
            MR::normalize(&side);
            pParticle->mBaseAxis.cross(direction, side);
            MR::normalize(&pParticle->mBaseAxis);
            continue;
        }
        particleDirection(pWork, pParticle, &direction);
        if (MR::isNearZero(direction)) {
            direction.set< f32 >(0.0f, 1.0f, 0.0f);
        } else {
            MR::normalize(&direction);
        }
        NebulaVecCrossProduct(&pParticle->mBaseAxis, &direction, &side);
        if (MR::isNearZero(side)) {
            side.set< f32 >(1.0f, 0.0f, 0.0f);
        } else {
            MR::normalize(&side);
        }
        if (kind == 3 && MR::isSameDirection(direction, side, 0.01f)) {
            side.set< f32 >(0.0f, 1.0f, 0.0f);
        }
        NebulaVecCrossProduct(&direction, &side, &pParticle->mBaseAxis);
        MR::normalize(&pParticle->mBaseAxis);
    }
}
