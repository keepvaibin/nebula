#include "Game/Particle/ParticleDraw.hpp"
#include "Game/Particle/EmitterCore.hpp"
#include "Game/Particle/ParticleCore.hpp"
#include "Game/Particle/ParticleResources.hpp"
#include "Game/Particle/ParticleShape.hpp"
#include "Game/Particle/ParticleList.hpp"
#include "Game/Render/FrameList.hpp"
#include "Game/Render/TypedDraw.hpp"
#include "Game/System/NebulaFrameClock.hpp"
#include "Game/Map/WaterAreaHolder.hpp"
#include "Game/Map/WaterInfo.hpp"
#include "Game/Util/MathUtil.hpp"
#include "Game/Util/ObjUtil.hpp"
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
        u32 mRunAir = 0;  // NEBULA_PARTICLE_IN_AIR for a run of bubbles clear of the water, else 0
        u32 mSource = 0;
        Mtx mCamera;
        // The particle being drawn; whether this is its first draw of the game frame.
        ParticleCore* mParticle = nullptr;
        bool mFresh = false;
        // Its emitter's scale, by which its velocity moves it.
        f32 mMoveScale[3] = {1.0f, 1.0f, 1.0f};
        u32 mTexMtxMode = TexMtx_None;
        // The image of the particles that follow, and the run's: what it shows and what it showed a game frame ago, from
        // which a flipbook goes over to it (the same does not end the run).
        s32 mImage = -1;
        s32 mBatchImage = -1;
        s32 mBatchImageBefore = -1;
        ParticleResources* mpImages = nullptr;
        // The particles of the stripe that follows.
        u32 mStripeCount = 0;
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

    // The pieces a stripe's curve from one particle to the next is cut into.
    const u32 cStripeCuts = 8;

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
            pParticle->mDrawnBefore = pParticle->mDrawnNow;
        }
    }

    // Whether this game frame is the particle's first, or its first again: nothing it drew stands before it.
    bool starts() {
        DrawState& rLocal = drawerState();
        if (rLocal.mFresh) {
            startFrame(rLocal.mParticle);
        }
        return !rLocal.mParticle->mDrawnContinues;
    }

    // Place `index` (0-3) of the particle: kept with where it was a game frame ago; a first one where its velocity has it
    // from, one that jumped where it is.
    void keep(u32 index, f32 x, f32 y, f32 z, f32*& rpNow, f32*& rpBefore) {
        const bool first = starts();
        ParticleCore* const pParticle = drawerState().mParticle;
        rpNow = pParticle->mDrawnNow.mPlaces + index * 3;
        rpBefore = pParticle->mDrawnBefore.mPlaces + index * 3;
        rpNow[0] = x;
        rpNow[1] = y;
        rpNow[2] = z;
        if (first) {
            const f32 velocity[3] = {pParticle->mVelocity.x, pParticle->mVelocity.y, pParticle->mVelocity.z};
            ParticleMotion::placeBefore(rpBefore, rpNow, velocity, drawerState().mMoveScale);
        } else if (ParticleMotion::jumped(rpBefore, rpNow)) {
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

    // The images the run shows: this game frame's, and the one before's where a flipbook changed it.
    void useImages(s32 now, s32 before) {
        DrawState& rLocal = drawerState();
        if (before < 0) {
            before = now;
        }
        if (now < 0 || (now == rLocal.mBatchImage && before == rLocal.mBatchImageBefore)) {
            return;
        }
        ParticleDraw::flush();
        rLocal.mpImages->use(now, 0);
        if (before != now) {
            rLocal.mpImages->use(before, ParticleMaterial::Slot_ImageBefore);
        }
        ParticleMaterial::imageChanges(before != now);
        rLocal.mBatchImage = now;
        rLocal.mBatchImageBefore = before;
    }

    // NEBULA_PARTICLE_IN_AIR for a bubble's particle in no water, area or ocean: over a sea looked at from above the
    // tracer makes a sphere of it (the sea hides none of it), and leaves one under the water the game's sprite.
    u32 airBit(const f32* pPlace) {
        if (!ParticleMaterial::bubbles()) {
            return 0;
        }
        const Vec3f place(pPlace[0], pPlace[1], pPlace[2]);
        WaterInfo water;
        return MR::isInWater(place) || WaterAreaFunction::tryInOceanArea(place, &water) ? 0u : u32(NEBULA_PARTICLE_IN_AIR);
    }

    // The run's next shape, its values, colours, frame and image kept with those of the game frame before: a run is
    // consecutive rows of one vertex count, all bubbles of the air or none; a stripe's stands alone. `pFirst`: a first shape's values before it (its turn
    // a step back), or none: as they are.
    NebulaParticleShape& shapeOut(u32 kind, u32 vertices, bool stripe, const f32* pNow, const f32* pBefore, const ParticleShapeValues& rValues,
                                  const ParticleShapeValues* pFirst) {
        DrawState& rLocal = drawerState();
        ParticleDrawn& rNow = rLocal.mParticle->mDrawnNow;
        ParticleDrawn& rBefore = rLocal.mParticle->mDrawnBefore;
        rNow.mValues = rValues;
        rNow.mPrm = ParticleMaterial::prmWord();
        rNow.mEnv = ParticleMaterial::envWord();
        rNow.mFrame = rLocal.mCoordFrame;
        rNow.mImage = rLocal.mImage;
        if (!rLocal.mParticle->mDrawnContinues) {
            rBefore.mValues = pFirst != nullptr ? *pFirst : rValues;
            rBefore.mPrm = rNow.mPrm;
            rBefore.mEnv = rNow.mEnv;
            rBefore.mFrame = ParticleMotion::frameBefore(rNow.mFrame);
            rBefore.mImage = rNow.mImage;
        }
        useImages(rNow.mImage, rBefore.mImage);

        const u32 rows = sizeof(NebulaParticleShape) / 16;
        const u32 air = airBit(pNow);
        if (rLocal.mRunCount != 0 && (rLocal.mRunVertices != vertices || rLocal.mRunStripe != stripe || rLocal.mRunAir != air ||
                                      FrameRing::instanceRowCount() != rLocal.mRunFirst + rLocal.mRunCount * rows)) {
            ParticleDraw::flush();
        }
        if (rLocal.mRunCount == 0) {
            rLocal.mRunFirst = FrameRing::instanceRowCount();
            rLocal.mRunVertices = vertices;
            rLocal.mRunStripe = stripe;
            rLocal.mRunAir = air;
        }
        u32 first;
        NebulaParticleShape& rOut = *static_cast< NebulaParticleShape* >(FrameRing::instanceRows(rows, &first));
        rLocal.mRunCount++;
        put3(rOut.now, pNow);
        rOut.kind = kind | coordBits() | air;
        put3(rOut.before, pBefore);
        rOut.prm = rNow.mPrm;
        put3(rOut.a, rValues.mA);
        rOut.env = rNow.mEnv;
        put3(rOut.b, rValues.mB);
        rOut.frame = rNow.mFrame;
        put3(rOut.c, rValues.mC);
        rOut.colour_mode = ParticleMaterial::colourMode() + 1;
        put3(rOut.a_before, rBefore.mValues.mA);
        rOut.prm_before = rBefore.mPrm;
        put3(rOut.b_before, rBefore.mValues.mB);
        rOut.env_before = rBefore.mEnv;
        put3(rOut.c_before, rBefore.mValues.mC);
        rOut.frame_before = rBefore.mFrame;
        return rOut;
    }

    // A point, or a line's or stripe's second corner (the first waits): its shape.
    void cornerShape(u32 index, const f32* pNow, const f32* pBefore, f32 t) {
        DrawState& rLocal = drawerState();
        ParticleShapeValues values = {{0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}, {rLocal.mShapeSize, 0.0f, 0.0f}};
        if (rLocal.mBatchPrimitive == NEBULA_PRIMITIVE_POINTS) {
            shapeOut(NEBULA_PARTICLE_POINT, 6, false, pNow, pBefore, values, nullptr);
            return;
        }
        if ((index & 1) == 0) {
            put3(rLocal.mPendingNow, pNow);
            put3(rLocal.mPendingBefore, pBefore);
            return;
        }
        const bool stripe = rLocal.mBatchPrimitive == NEBULA_PRIMITIVE_TRIANGLE_STRIP;
        u32 kind = NEBULA_PARTICLE_LINE;
        if (stripe) {
            kind = NEBULA_PARTICLE_STRIPE;
            values.mC[0] = t;
            values.mC[1] = cStripeCuts;
            if (rLocal.mRunCount == 0) {
                kind |= NEBULA_PARTICLE_STRIPE_FIRST;
            }
            if (rLocal.mRunCount + 2 >= rLocal.mStripeCount) {
                kind |= NEBULA_PARTICLE_STRIPE_LAST;
            }
        }
        NebulaParticleShape& rOut = shapeOut(kind, stripe ? 6 * cStripeCuts : 6, stripe, rLocal.mPendingNow, rLocal.mPendingBefore, values, nullptr);
        // The second corner's places, whole: no value of the shape's goes between them.
        put3(rOut.a, pNow);
        put3(rOut.b, pBefore);
    }
}  // namespace

namespace ParticleDraw {
    void camera(const f32 (*pMtx)[4]) {
        DrawState& rLocal = drawerState();
        memcpy(rLocal.mCamera, pMtx, sizeof(Mtx));
    }

    void primitive(u8 primitive, u32 stripeCount) {
        DrawState& rLocal = drawerState();
        // A stripe starts a run of its own; points and lines join the run.
        if (primitive == NEBULA_PRIMITIVE_TRIANGLE_STRIP) {
            flush();
        }
        rLocal.mBatchPrimitive = primitive;
        rLocal.mStripeCount = stripeCount;
    }

    // The particle to draw next; its first write of the game frame starts its frame.
    void particle(ParticleCore* pParticle) {
        DrawState& rLocal = drawerState();
        rLocal.mParticle = pParticle;
        rLocal.mFresh = pParticle->mDrawnFrame != NebulaFrameClock::count();
    }

    void emitter(const EmitterCore* pEmitter) {
        DrawState& rLocal = drawerState();
        rLocal.mMoveScale[0] = pEmitter->mGlobalScl.x;
        rLocal.mMoveScale[1] = pEmitter->mGlobalScl.y;
        rLocal.mMoveScale[2] = pEmitter->mGlobalScl.z;
    }

    const f32 (*cameraRows())[4] {
        return drawerState().mCamera;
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
        rLocal.mImage = image;
        rLocal.mpImages = pWork->mpResMgr;
    }

    void begin() {
        DrawState& rLocal = drawerState();
        flush();
        rLocal.mParticle = nullptr;
        rLocal.mTexMtxMode = TexMtx_None;
        rLocal.mImage = -1;
        rLocal.mBatchImage = -1;
        rLocal.mBatchImageBefore = -1;
        rLocal.mCoordFrame = 0.0f;
        rLocal.mShapeSize = 0.0f;
    }

    bool isFirst() {
        return starts();
    }

    void shape(u32 kind, const Vec3f& rAt, const ParticleShapeValues& rValues, bool crossed, const ParticleShapeValues* pFirst) {
        f32* pNow;
        f32* pBefore;
        keep(0, rAt.x, rAt.y, rAt.z, pNow, pBefore);
        shapeOut(kind, crossed ? 12 : 6, false, pNow, pBefore, rValues, pFirst);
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
    // The emitter's projection under the shape's coordinate animation at `frame`, the emitter's age (its type 2).
    void prjAnim(EmitterWork const* pWork, f32 frame, Mtx out) {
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
    Mtx before;
    if (pWork->mPrjType == 2) {
        const f32 age = pWork->mpEmtr->getAge();
        prjAnim(pWork, age, rows);
        prjAnim(pWork, ParticleMotion::frameBefore(age), before);
    } else {
        NebulaMtxCopy(pWork->mPrjMtx, rows);
        NebulaMtxCopy(pWork->mPrjMtx, before);
    }
    ParticleMaterial::projection(rows, before);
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

namespace {
    // The particle's size on its shape's plane.
    f32 sizeX(const EmitterWork* pWork, const ParticleCore* pParticle) {
        return pWork->mGlobalPtclScl.x * pParticle->mParticleScaleX;
    }
    f32 sizeY(const EmitterWork* pWork, const ParticleCore* pParticle) {
        return pWork->mGlobalPtclScl.y * pParticle->mParticleScaleY;
    }

    // The angle a game frame before: the one its turn's speed comes from.
    s16 angleBefore(const ParticleCore* pParticle) {
        return static_cast< s16 >(pParticle->mRotateAngle - pParticle->mRotateSpeed);
    }

    // A matrix's columns as a world shape's values.
    void columns(const f32 (*pMtx)[4], ParticleShapeValues* pOut) {
        for (u32 row = 0; row < 3; row++) {
            pOut->mA[row] = pMtx[row][0];
            pOut->mB[row] = pMtx[row][1];
            pOut->mC[row] = pMtx[row][2];
        }
    }

    // A billboard turned by `angle`: the size and the turn's sine, its cosine.
    ParticleShapeValues turnedBillboard(const EmitterWork* pWork, const ParticleCore* pParticle, s16 angle) {
        f32 sinRot, cosRot;
        Angle::sinCosShort(angle, &sinRot, &cosRot);
        return {{sizeX(pWork, pParticle), sizeY(pWork, pParticle), sinRot}, {cosRot, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}};
    }

    void drawTurned(u32 kind, EmitterWork* pWork, ParticleCore* pParticle) {
        ParticleShapeValues first;
        const bool isFirst = ParticleDraw::isFirst();
        if (isFirst) {
            first = turnedBillboard(pWork, pParticle, angleBefore(pParticle));
        }
        ParticleDraw::shape(kind, pParticle->mPosition, turnedBillboard(pWork, pParticle, pParticle->mRotateAngle), false, isFirst ? &first : nullptr);
    }

    // The shape turned by `angle` on its plane, in the frame `pFrame` (null: the world's axes).
    ParticleShapeValues turnedPlane(const EmitterWork* pWork, const ParticleCore* pParticle, s16 angle, const f32 (*pFrame)[4]) {
        f32 sinRot, cosRot;
        Angle::sinCosShort(angle, &sinRot, &cosRot);
        Mtx matrix;
        rotationOf(pWork->mRotType, sinRot, cosRot, matrix);
        scalePlane(pWork->mPlaneType, matrix, sizeX(pWork, pParticle), sizeY(pWork, pParticle));
        if (pFrame != nullptr) {
            NebulaMtxConcat(pFrame, matrix, matrix);
        }
        ParticleShapeValues values;
        columns(matrix, &values);
        return values;
    }

    void drawTurnedPlane(EmitterWork* pWork, ParticleCore* pParticle, const f32 (*pFrame)[4]) {
        ParticleShapeValues first;
        const bool isFirst = ParticleDraw::isFirst();
        if (isFirst) {
            first = turnedPlane(pWork, pParticle, angleBefore(pParticle), pFrame);
        }
        ParticleDraw::shape(NEBULA_PARTICLE_WORLD, pParticle->mPosition, turnedPlane(pWork, pParticle, pParticle->mRotateAngle, pFrame),
                            pWork->mListType != 0, isFirst ? &first : nullptr);
    }

    // The axes of a shape that faces the particle's direction: its base axis made square to it, the direction, the side;
    // false where there is no direction or it runs along the base axis.
    bool facingFrame(EmitterWork* pWork, ParticleCore* pParticle, Mtx matrix) {
        Vec3f direction;
        Vec3f side;
        particleDirection(pWork, pParticle, &direction);
        if (MR::isNearZero(direction)) {
            return false;
        }

        MR::normalize(&direction);
        side.cross(pParticle->mBaseAxis, direction);
        if (MR::isNearZero(side)) {
            return false;
        }

        MR::normalize(&side);
        // The axis square to the direction and side, as the step rebuilt it (P-262: the draw only reads the particle's).
        Vec3f axis;
        axis.cross(direction, side);
        MR::normalize(&axis);
        matrix[0][0] = axis.x;
        matrix[0][1] = direction.x;
        matrix[0][2] = side.x;
        matrix[0][3] = 0.0f;
        matrix[1][0] = axis.y;
        matrix[1][1] = direction.y;
        matrix[1][2] = side.y;
        matrix[1][3] = 0.0f;
        matrix[2][0] = axis.z;
        matrix[2][1] = direction.z;
        matrix[2][2] = side.z;
        matrix[2][3] = 0.0f;
        return true;
    }
}  // namespace

// A camera-facing quad at the particle, scaled, in view space.
void ParticleDrawBillboard(EmitterWork* work, ParticleCore* ptcl) {
    if (ptcl->checkStatus(ParticleStatus_Invisible) == 0) {
        ParticleDraw::shape(NEBULA_PARTICLE_BILLBOARD, ptcl->mPosition,
                            {{sizeX(work, ptcl), sizeY(work, ptcl), 0.0f}, {1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}}, false, nullptr);
    }
}

// The billboard turned by the particle's angle about the view axis.
void ParticleDrawRotBillboard(EmitterWork* work, ParticleCore* ptcl) {
    if (ptcl->checkStatus(ParticleStatus_Invisible) == 0) {
        drawTurned(NEBULA_PARTICLE_BILLBOARD, work, ptcl);
    }
}

// A world-space plane: the emitter's rotation axis and plane type, at the particle.
void ParticleDrawRotation(EmitterWork* work, ParticleCore* ptcl) {
    if (ptcl->checkStatus(ParticleStatus_Invisible) == 0) {
        drawTurnedPlane(work, ptcl, nullptr);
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

    Mtx matrix;
    if (!facingFrame(pWork, pParticle, matrix)) {
        return;
    }
    scalePlane(pWork->mPlaneType, matrix, sizeX(pWork, pParticle), sizeY(pWork, pParticle));
    ParticleShapeValues values;
    columns(matrix, &values);
    ParticleDraw::shape(NEBULA_PARTICLE_WORLD, pParticle->mPosition, values, pWork->mListType != 0, nullptr);
}

void ParticleDrawRotDirection(EmitterWork* pWork, ParticleCore* pParticle) {
    if (pParticle->checkStatus(8)) {
        return;
    }

    Mtx matrix;
    if (facingFrame(pWork, pParticle, matrix)) {
        drawTurnedPlane(pWork, pParticle, matrix);
    }
}

void ParticleDrawDBillboard(EmitterWork* pWork, ParticleCore* pParticle) {
    if (pParticle->checkStatus(8)) {
        return;
    }

    Vec3f direction;
    particleDirection(pWork, pParticle, &direction);
    ParticleDraw::shape(NEBULA_PARTICLE_D_BILLBOARD, pParticle->mPosition,
                        {{sizeX(pWork, pParticle), sizeY(pWork, pParticle), 0.0f}, {direction.x, direction.y, direction.z}, {0.0f, 0.0f, 0.0f}}, false,
                        nullptr);
}

void ParticleDrawYBillboard(EmitterWork* pWork, ParticleCore* pParticle) {
    if (pParticle->checkStatus(8)) {
        return;
    }
    ParticleDraw::shape(NEBULA_PARTICLE_Y_BILLBOARD, pParticle->mPosition,
                        {{sizeX(pWork, pParticle), sizeY(pWork, pParticle), 0.0f}, {1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}}, false, nullptr);
}

void ParticleDrawRotYBillboard(EmitterWork* pWork, ParticleCore* pParticle) {
    if (pParticle->checkStatus(8)) {
        return;
    }
    drawTurned(NEBULA_PARTICLE_Y_BILLBOARD, pWork, pParticle);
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
    ParticleDraw::primitive(NEBULA_PRIMITIVE_TRIANGLE_STRIP, count);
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
    ParticleDraw::primitive(NEBULA_PRIMITIVE_TRIANGLE_STRIP, count);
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
    ParticleDraw::primitive(NEBULA_PRIMITIVE_TRIANGLE_STRIP, count);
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
