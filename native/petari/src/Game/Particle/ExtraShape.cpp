#include "Game/Particle/ExtraShape.hpp"
#include <nebula_geometry.hpp>
#include "Game/Particle/EmitterCore.hpp"
#include "Game/Particle/ParticleCore.hpp"
#include "Game/Particle/ParticleEase.hpp"

void ParticleCalcScaleX(EmitterWork* work, ParticleCore* ptcl) {
    ExtraShape* esp = work->mpRes->getEsp();
    if (work->mScaleAnm < esp->getScaleInTiming()) {
        ptcl->mParticleScaleX = ptcl->mScaleOut * (esp->getScaleIncRateX() * work->mScaleAnm + esp->getScaleInValueX());
    } else if (work->mScaleAnm > esp->getScaleOutTiming()) {
        ptcl->mParticleScaleX = ptcl->mScaleOut * (esp->getScaleDecRateX() * (work->mScaleAnm - esp->getScaleOutTiming()) + 1.0f);
    } else {
        ptcl->mParticleScaleX = ptcl->mScaleOut;
    }
}

void ParticleCalcScaleY(EmitterWork* work, ParticleCore* ptcl) {
    ExtraShape* esp = work->mpRes->getEsp();
    if (work->mScaleAnm < esp->getScaleInTiming()) {
        ptcl->mParticleScaleY = ptcl->mScaleOut * (esp->getScaleIncRateY() * work->mScaleAnm + esp->getScaleInValueY());
    } else if (work->mScaleAnm > esp->getScaleOutTiming()) {
        ptcl->mParticleScaleY = ptcl->mScaleOut * (esp->getScaleDecRateY() * (work->mScaleAnm - esp->getScaleOutTiming()) + 1.0f);
    } else {
        ptcl->mParticleScaleY = ptcl->mScaleOut;
    }
}

void ParticleCalcScaleCopy(EmitterWork* /*work*/, ParticleCore* ptcl) {
    ptcl->mParticleScaleY = ptcl->mParticleScaleX;
}

// Over the first `share` of its life the particle grows and brightens from nothing to what its animations gave it this
// step. What no animation writes each step is taken from its start, so the share is never applied twice.
void ParticleCalcEaseIn(EmitterWork* work, ParticleCore* ptcl) {
    const ParticleResource::Plan& rPlan = work->mpRes->mPlan;
    const f32 in = ParticleEase::in(ptcl->mAge, ptcl->mLifeTime, work->mpEmtr->mEaseIn);
    ptcl->mParticleScaleX = in * (rPlan.mScaleX ? ptcl->mParticleScaleX : ptcl->mScaleOut);
    ptcl->mParticleScaleY = in * (rPlan.mScaleY != ParticleResource::ScaleY_None ? ptcl->mParticleScaleY : ptcl->mScaleOut);
    ptcl->mPrmColorAlphaAnm =
        nebula_f32_to_u8(in * (rPlan.mAlpha != ParticleResource::Alpha_None ? static_cast< f32 >(ptcl->mPrmColorAlphaAnm) : 255.0f));
}

// The particle's alpha animation, then the emitter's ease-in over it and the size made before it.
void ParticleCalcAlpha(EmitterWork* work, ParticleCore* ptcl) {
    const u8 alpha = work->mpRes->mPlan.mAlpha;
    if (alpha == ParticleResource::Alpha_Flick) {
        ParticleCalcAlphaFlickAnm(work, ptcl);
    } else if (alpha == ParticleResource::Alpha_Anim) {
        ParticleCalcAlphaAnm(work, ptcl);
    }
    if (work->mpEmtr->mEaseIn > 0.0f) {
        ParticleCalcEaseIn(work, ptcl);
    }
}

void ParticleCalcScaleAnmNormal(EmitterWork* work, ParticleCore* ptcl) {
    work->mScaleAnm = ptcl->mTime;
}

void ParticleCalcScaleAnmRepeatX(EmitterWork* work, ParticleCore* ptcl) {
    ExtraShape* esp = work->mpRes->getEsp();
    s16 cycle = esp->getScaleAnmCycleX();
    work->mScaleAnm = (cycle != 0 ? ptcl->mAge % cycle : ptcl->mAge) / static_cast< f32 >(cycle);
}

void ParticleCalcScaleAnmRepeatY(EmitterWork* work, ParticleCore* ptcl) {
    ExtraShape* esp = work->mpRes->getEsp();
    s16 cycle = esp->getScaleAnmCycleY();
    work->mScaleAnm = (cycle != 0 ? ptcl->mAge % cycle : ptcl->mAge) / static_cast< f32 >(cycle);
}

void ParticleCalcScaleAnmReverseX(EmitterWork* work, ParticleCore* ptcl) {
    ExtraShape* esp = work->mpRes->getEsp();
    const s16 period = esp->getScaleAnmCycleX();
    f32 cycle = (period != 0 ? ptcl->mAge / period : ptcl->mAge < 0 ? -1 : 0) & 1;
    f32 base = (period != 0 ? ptcl->mAge % period : ptcl->mAge) / (f32)period;
    work->mScaleAnm = base + (cycle * (1.0f - base * 2.0f));
}

void ParticleCalcScaleAnmReverseY(EmitterWork* work, ParticleCore* ptcl) {
    ExtraShape* esp = work->mpRes->getEsp();
    const s16 period = esp->getScaleAnmCycleY();
    f32 cycle = (period != 0 ? ptcl->mAge / period : ptcl->mAge < 0 ? -1 : 0) & 1;
    f32 base = (period != 0 ? ptcl->mAge % period : ptcl->mAge) / (f32)period;
    work->mScaleAnm = base + (cycle * (1.0f - base * 2.0f));
}

void ParticleCalcAlphaAnm(EmitterWork* work, ParticleCore* ptcl) {
    ExtraShape* esp = work->mpRes->getEsp();
    f32 alpha = 0.0f;
    if (ptcl->mTime < esp->getAlphaInTiming()) {
        alpha = 255.0f * (esp->getAlphaInValue() + esp->getAlphaIncRate() * ptcl->mTime);
    } else if (ptcl->mTime > esp->getAlphaOutTiming()) {
        alpha = 255.0f * ((ptcl->mTime - esp->getAlphaOutTiming()) * esp->getAlphaDecRate() + esp->getAlphaBaseValue());
    } else {
        alpha = 255.0f * esp->getAlphaBaseValue();
    }
    ptcl->mPrmColorAlphaAnm = nebula_f32_to_u8(alpha);
}

void ParticleCalcAlphaFlickAnm(EmitterWork* work, ParticleCore* ptcl) {
    ExtraShape* esp = work->mpRes->getEsp();
    f32 alpha = 0.0f;
    if (ptcl->mTime < esp->getAlphaInTiming()) {
        alpha = (esp->getAlphaInValue() + esp->getAlphaIncRate() * ptcl->mTime);
    } else if (ptcl->mTime > esp->getAlphaOutTiming()) {
        alpha = ((ptcl->mTime - esp->getAlphaOutTiming()) * esp->getAlphaDecRate() + esp->getAlphaBaseValue());
    } else {
        alpha = esp->getAlphaBaseValue();
    }
    s32 theta = ptcl->mAlphaWaveRandom * ptcl->mAge * 16384.0f * (1.0f - esp->getAlphaFreq());
    f32 wave = Angle::sinShort(theta);
    alpha *= (1.0f + esp->getAlphaAmp() * (wave - 1.0f) * 0.5f) * 255.0f;
    ptcl->mPrmColorAlphaAnm = nebula_f32_to_u8(alpha);
}


