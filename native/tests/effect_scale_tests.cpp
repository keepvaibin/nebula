// The scale an actor asks for an effect with (MR::emitEffectWithScale) holds for the whole emission, on an effect that
// follows its host's scale too: the follow used to write over it on the emitter's first step, before its first particle, so
// a Star Bit's twinkle (GetAble, Follow T/R/S) was drawn at the scale of the Star Bit's body whatever its size on the
// screen. The twinkle's own size, length and fade are checked with the same code and the effect's own numbers.
#include "effect_scale_world.hpp"
#include "Game/Effect/AutoEffectInfo.hpp"
#include "Game/Effect/MultiEmitter.hpp"
#include "Game/Effect/MultiEmitterCallBack.hpp"
#include "Game/Effect/ParticleEmitter.hpp"
#include "Game/Effect/SingleEmitter.hpp"
#include "Game/LiveActor/LiveActor.hpp"
#include "Game/MapObj/StarPiecePhase.hpp"
#include "Game/MapObj/StarPieceTwinkle.hpp"
#include "Game/Particle/EmitterCore.hpp"
#include "Game/Particle/ExtraShape.hpp"
#include "Game/Particle/ParticleCore.hpp"
#include "Game/Particle/ParticleEase.hpp"
#include "Game/Particle/ParticleShape.hpp"
#include "Game/Util/EffectUtil.hpp"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <limits>
#include <vector>

namespace {
    int sFailures;

    void expect(bool ok, const char* pWhat, const char* pWhere = "") {
        if (!ok) {
            printf("FAIL %s%s%s\n", pWhere, *pWhere != '\0' ? ": " : "", pWhat);
            sFailures++;
        }
    }

    bool near(f32 a, f32 b) {
        return std::fabs(a - b) < 1.0e-5f;
    }

    template < class T >
    T* zeroed() {
        return static_cast< T* >(calloc(1, sizeof(T)));
    }

    constexpr u16 cAffectT = AutoEffectInfo::FLAG_AFFECT_TRANS;
    constexpr u16 cFollowT = AutoEffectInfo::FLAG_FOLLOW_TRANS;
    constexpr u16 cFollowAll = AutoEffectInfo::FLAG_FOLLOW_TRANS | AutoEffectInfo::FLAG_FOLLOW_ROTATE | AutoEffectInfo::FLAG_FOLLOW_SCALE;

    // An actor with one effect of `emitters` emitters, as its row of the effect table says.
    struct Actor {
        Vec3f mPosition{10.0f, 20.0f, 30.0f};
        Vec3f mRotation{0.0f, 0.0f, 0.0f};
        Vec3f mScale;
        AutoEffectInfo* mInfo = zeroed< AutoEffectInfo >();
        LiveActor* mActor = zeroed< LiveActor >();
        MultiEmitter* mEffect;

        Actor(u16 flags, f32 tableScale, f32 hostScale, s32 emitters = 1, bool continuous = false) : mScale(hostScale, hostScale, hostScale) {
            mInfo->mFlag = flags;
            mEffect = new MultiEmitter("", &mPosition, &mRotation, &mScale, Vec3f(0.0f, 0.0f, 0.0f));
            mEffect->mAutoInfo = mInfo;
            mEffect->mEmitters.init(emitters);
            for (s32 i = 0; i < emitters; i++) {
                mEffect->mEmitters[i].mEmitter = new ParticleEmitter();
                mEffect->mEmitters[i].mEmitter->mEmitter = new EmitterCore();
            }
            if (tableScale != 1.0f) {
                mEffect->setBaseScale(tableScale);  // setupMultiEmitter's
            }
            mActor->mEffectKeeper = reinterpret_cast< EffectKeeper* >(mActor);  // the stand-in's reads none of it
            // The game frees none of these; kept to the end, so the leak check reads them as in use.
            static std::vector< const void* > sKept;
            sKept.insert(sKept.end(), {mInfo, mActor, mEffect});
            sWorld.mEffect = mEffect;
            sWorld.mContinuous = continuous;
            sWorld.mMade = false;
        }

        EmitterCore* core(s32 i = 0) {
            return mEffect->mEmitters[i].mEmitter->mEmitter;
        }

        // The holder's first update of a new emitter, before its first particle.
        void begin() {
            for (s32 i = 0; i < mEffect->mEmitters.size(); i++) {
                core(i)->mpEmtrCallBack->init(core(i));
            }
            step();
        }

        void step() {
            for (s32 i = 0; i < mEffect->mEmitters.size(); i++) {
                core(i)->mpEmtrCallBack->execute(core(i));
            }
        }

        // The scale its particles are drawn at, and its places', the same.
        bool drawnAt(f32 scale, s32 i = 0) {
            const EmitterCore* const p = core(i);
            return near(p->mGlobalPScl.x, scale) && near(p->mGlobalPScl.y, scale) && near(p->mGlobalScl.x, scale) && near(p->mGlobalScl.y, scale) &&
                   near(p->mGlobalScl.z, scale);
        }
    };

    // The callers of emitEffectWithScale, each with its row of the effect table, at two sizes of its host.
    void testCallers() {
        struct Caller {
            const char* mName;
            u16 mFlags;
            f32 mAsked;
        };
        const Caller cCallers[] = {
            {"StarPiece GetAble", cAffectT | cFollowAll, 0.35f},
            {"StarPiece StarPieceTouchLight", cAffectT, 0.35f},
            {"SkeletalFishGuard PointerTouchManual", cAffectT | cFollowT, 1.5f},
            {"HammerHeadPackun PointerTouchManual", cAffectT | cFollowT, 1.5f},
            {"Mogucchi PointerTouchManual", cAffectT | cFollowT, 2.0f},
            {"Petari PointerTouchManual", cAffectT | cFollowT, 0.8f},
        };
        for (const Caller& rCaller : cCallers) {
            for (f32 host : {1.0f, 1.6f}) {
                Actor actor(rCaller.mFlags, 1.0f, host);
                MR::emitEffectWithScale(actor.mActor, rCaller.mName, rCaller.mAsked, -1);
                const f32 scale = (rCaller.mFlags & AutoEffectInfo::FLAG_FOLLOW_SCALE) != 0 ? host * rCaller.mAsked : rCaller.mAsked;
                actor.begin();
                expect(actor.drawnAt(scale), "the scale asked for holds at the first particle", rCaller.mName);
                for (s32 i = 0; i < 20; i++) {
                    actor.step();
                }
                expect(actor.drawnAt(scale), "and twenty steps later", rCaller.mName);
            }
        }
    }

    // The three scales together: the host's (as it changes), the table's and the one asked for.
    void testTogether() {
        Actor follows(cAffectT | cFollowAll, 1.5f, 2.0f);
        MR::emitEffectWithScale(follows.mActor, "", 0.5f, -1);
        follows.begin();
        expect(follows.drawnAt(2.0f * 1.5f * 0.5f), "host, table and asked scale multiply");
        follows.mScale.set(3.0f, 3.0f, 3.0f);
        follows.step();
        expect(follows.drawnAt(3.0f * 1.5f * 0.5f), "a host that grows takes its effect with it");
        MR::emitEffect(follows.mActor, "");
        follows.begin();
        expect(follows.drawnAt(3.0f * 1.5f), "the next emission, asked for with no scale, has none of the last one's");

        Actor stays(cAffectT, 1.5f, 2.0f);
        MR::emitEffectWithScale(stays.mActor, "", 0.5f, -1);
        stays.begin();
        expect(stays.drawnAt(1.5f * 0.5f), "an effect that does not follow the scale: table and asked scale multiply");

        // A matrix host with a scale of 2 in it.
        Mtx host = {{2.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 2.0f, 0.0f, 2.0f}, {0.0f, 0.0f, 2.0f, 3.0f}};
        Actor matrix(cAffectT | cFollowAll, 1.0f, 1.0f);
        matrix.mEffect->mCallBack->setHostMtx(host);
        MR::emitEffectWithScale(matrix.mActor, "", 0.25f, -1);
        expect(matrix.drawnAt(0.5f), "a matrix host: before the first step");
        matrix.begin();
        expect(matrix.drawnAt(0.5f), "a matrix host: its scale and the asked one multiply");
    }

    void testWhichEmitters() {
        Actor actor(cAffectT | cFollowAll, 1.0f, 1.0f, 2);
        MR::emitEffectWithScale(actor.mActor, "", 0.5f, 1);
        actor.begin();
        expect(actor.drawnAt(1.0f, 0) && actor.drawnAt(0.5f, 1), "a scale for one emitter leaves the others");

        // One that goes on, asked for each step of a touch: the last scale, not the product of all.
        for (u16 flags : {u16(cAffectT | cFollowT), u16(cAffectT | cFollowAll)}) {
            Actor loop(flags, 1.5f, 1.0f, 1, true);
            MR::emitEffectWithScale(loop.mActor, "", 0.5f, -1);
            loop.begin();
            MR::emitEffectWithScale(loop.mActor, "", 0.5f, -1);
            MR::emitEffectWithScale(loop.mActor, "", 0.8f, -1);
            loop.step();
            expect(loop.drawnAt(1.5f * 0.8f), "an effect still at work takes the last scale asked for, times the table's");
        }
    }

    // GetAble's one particle over its life, with its shape's animations.
    void testTwinkle() {
        expect(near(StarPieceTwinkle::scale(0.2f), 0.2f), "a near piece's twinkle has the size asked for");
        expect(near(StarPieceTwinkle::scale(5.0f), StarPieceTwinkle::cScaleMost), "a far piece's is held to the most");
        expect(near(StarPieceTwinkle::scale(std::numeric_limits< f32 >::infinity()), StarPieceTwinkle::cScaleMost), "one with no size on the screen too");
        static_assert(StarPieceTwinkle::cScaleMost >= 0.9f && StarPieceTwinkle::cScaleMost <= 1.0f);
        static_assert(StarPieceTwinkle::cLife >= 16 && StarPieceTwinkle::cLife <= 18);
        static_assert(StarPieceTwinkle::cEaseIn >= 0.25f && StarPieceTwinkle::cEaseIn <= 0.30f);
        static_assert(StarPiecePhase::cSparklePeriod == 150 && StarPiecePhase::cSparkleSpread == 21);

        Actor actor(cAffectT | cFollowAll, 1.0f, 1.0f);
        StarPieceTwinkle::emit(actor.mActor, 40.0f);
        actor.begin();
        EmitterCore* const pCore = actor.core();
        expect(near(pCore->mGlobalPScl.x, StarPieceTwinkle::cScaleMost), "the piece's own call is held to the most too");
        expect(pCore->mLifeTime == StarPieceTwinkle::cLife && near(pCore->mEaseIn, StarPieceTwinkle::cEaseIn), "the emitter has the twinkle's life and ease");

        ExtraShapeData shape = {};
        shape.mScaleAnm = shape.mAlphaAnm = 1;
        shape.mScaleOutTiming = 0.15f;
        shape.mScaleDecRateX = shape.mScaleDecRateY = -1.0f / 0.85f;
        shape.mAlphaOutTiming = 0.7397f;
        shape.mAlphaBaseValue = 1.0f;
        shape.mAlphaDecRate = -1.0f / (1.0f - 0.7397f);
        ExtraShape extra(&shape);
        ParticleResource* const pResource = sWorld.mResource;
        pResource->mpExtraShape = &extra;
        pResource->mPlan.mScaleX = true;
        pResource->mPlan.mScaleY = ParticleResource::ScaleY_Copy;
        pResource->mPlan.mAlpha = ParticleResource::Alpha_Anim;

        EmitterWork* const pWork = zeroed< EmitterWork >();
        pWork->mpEmtr = pCore;
        pWork->mpRes = pResource;
        ParticleCore* const pParticle = zeroed< ParticleCore >();
        pParticle->mScaleOut = 1.0f;
        pParticle->mLifeTime = pCore->mLifeTime;
        f32 size[StarPieceTwinkle::cLife];
        s32 alpha[StarPieceTwinkle::cLife];
        s32 top = 0;
        s32 brightest = 0;
        for (s32 age = 0; age < pCore->mLifeTime; age++) {
            pParticle->mAge = static_cast< s16 >(age);
            pParticle->mTime = static_cast< f32 >(age) / static_cast< f32 >(pParticle->mLifeTime);
            // ParticleResource::calc_p's order for this shape.
            ParticleCalcScaleAnmNormal(pWork, pParticle);
            ParticleCalcScaleX(pWork, pParticle);
            ParticleCalcScaleCopy(pWork, pParticle);
            ParticleCalcAlpha(pWork, pParticle);
            size[age] = pParticle->mParticleScaleX;
            alpha[age] = pParticle->mPrmColorAlphaAnm;
            expect(near(pParticle->mParticleScaleY, size[age]), "the twinkle stays square");
            top = size[age] > size[top] ? age : top;
            brightest = alpha[age] > alpha[brightest] ? age : brightest;
        }
        expect(size[0] > 0.0f && size[0] < 0.2f && alpha[0] > 0 && alpha[0] < 64, "the twinkle starts small and faint");
        // The effect's own shrinking begins at 0.15 of its life, so the size is at its most a step before the light is.
        expect(top >= 3 && top <= 5 && size[top] > 0.85f, "it is near its full size within its first third");
        expect(brightest >= 3 && brightest <= 5 && alpha[brightest] == 255 && size[brightest] > 0.85f, "it is at its full light then too");
        for (s32 age = 1; age < pCore->mLifeTime; age++) {
            expect(age <= top ? size[age] > size[age - 1] : size[age] <= size[age - 1], "it only grows, then only shrinks");
            expect(age <= brightest ? alpha[age] > alpha[age - 1] : alpha[age] <= alpha[age - 1], "it only brightens, then only fades");
            expect(std::fabs(size[age] - size[age - 1]) < 0.35f, "no step of it jumps");
        }
        expect(size[pCore->mLifeTime - 1] < 0.1f && alpha[pCore->mLifeTime - 1] < 64, "it goes out softly");

        // A particle no animation writes each step: the ease is taken once, not step upon step.
        pResource->mPlan.mScaleX = false;
        pResource->mPlan.mScaleY = ParticleResource::ScaleY_None;
        pResource->mPlan.mAlpha = ParticleResource::Alpha_None;
        for (s32 age = 0; age < 8; age++) {
            pParticle->mAge = static_cast< s16 >(age);
            ParticleCalcEaseIn(pWork, pParticle);
            const f32 in = ParticleEase::in(age, pParticle->mLifeTime, pCore->mEaseIn);
            expect(near(pParticle->mParticleScaleX, in) && near(pParticle->mParticleScaleY, in), "a still particle eases in once");
        }
        expect(near(pParticle->mParticleScaleX, 1.0f) && pParticle->mPrmColorAlphaAnm == 255, "and is full size and bright after it");
        expect(near(ParticleEase::in(0, 17, 0.0f), 1.0f), "no share: full at once, as every other effect");
        free(pWork);
        free(pParticle);
    }
}  // namespace

int main() {
    EmitterDynamicsData dynamics = {};
    dynamics.mEmitterScl.set(1.0f, 1.0f, 1.0f);
    dynamics.mMaxFrame = 1;
    dynamics.mLifeTime = 6;
    ParticleShapeData shape = {};
    sWorld.mResource = zeroed< ParticleResource >();
    sWorld.mResource->mpDynamicsBlock = new EmitterDynamics(&dynamics);
    sWorld.mResource->mpBaseShape = new ParticleShape(&shape, &shape);
    testCallers();
    testTogether();
    testWhichEmitters();
    testTwinkle();
    if (sFailures != 0) {
        printf("%d check(s) failed\n", sFailures);
        return 1;
    }
    printf("effect scale tests passed\n");
    return 0;
}
