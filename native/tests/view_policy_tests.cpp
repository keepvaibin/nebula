// What the game draws and how its picture fits the screen on a computer (W4 Pillar 3, nebula_view_policy.h), and the
// game's code that follows it, read from its sources (NATIVE_GAME_SRC):
//   - what runs keeps the console's 500-unit near clip; what is drawn is judged by the camera's own near plane
//     (ClippingJudge's draw volume, ClippingActorInfo's drawn-while-clipped test);
//   - an actor shows its "<name>Low" distance model only where the host allows it (LodCtrl, NEBULA_OPTION_DISTANCE_MODELS);
//   - a mirror's reflection is culled by what the mirror shows, the host's image through the mirror's plane (MirrorActor);
//   - the screen's margin is anchored to its height past 16:9 (ScreenUtil, Hor+);
//   - the shadow and clip volumes count behind the surface (Carmack's reverse: the volume material's GEQUAL), clamped
//     (NEBULA_STENCIL_VOLUME_CLAMPED): right with the camera inside a volume and with a volume past the far plane.
// Each rule fails when its line in the game is changed back (the W4 report's planted faults).
#include <nebula_game_api.h>
#include <nebula_view_policy.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <random>
#include <string>
#include <vector>

namespace {
    int sFailures;

    void expect(bool ok, const char* pWhat) {
        if (!ok) {
            std::printf("FAIL %s\n", pWhat);
            sFailures++;
        }
    }

    std::string source(const char* pPath) {
        std::ifstream in(std::string(NATIVE_GAME_SRC) + "/" + pPath, std::ios::binary);
        return std::string(std::istreambuf_iterator< char >(in), std::istreambuf_iterator< char >());
    }

    bool holds(const std::string& rText, const char* pLine) {
        return rText.find(pLine) != std::string::npos;
    }

    unsigned occurrences(const std::string& rText, const char* pLine) {
        unsigned n = 0;
        for (std::size_t at = rText.find(pLine); at != std::string::npos; at = rText.find(pLine, at + 1)) {
            n++;
        }
        return n;
    }

    void nearPlanes() {
        expect(nebula_view::cRunNearClip == 500.0f && nebula_view::cRunNearClipSubjective == 100.0f,
               "the run volume keeps the console's near clips");
        expect(nebula_view::drawNearClip(50.0f) == 50.0f && nebula_view::drawNearClip(0.25f) == 1.0f &&
                   nebula_view::drawNearClip(-3.0f) == 1.0f,
               "the draw volume's near clip is the camera's, at least one unit");
        const std::string judge = source("LiveActor/ClippingJudge.cpp");
        expect(!judge.empty(), "ClippingJudge.cpp is read");
        expect(holds(judge, "mDrawNearClip = nebula_view::drawNearClip(MR::getNearZ());"),
               "the draw volume's near clip is the camera's near plane");
        expect(holds(judge, "::buildVolumes(drawLevels, cameraMtx, mDrawNearClip, mDrawNearClip * across, mDrawNearClip * up, farZ);"),
               "the draw volume is built at that near clip");
        expect(holds(judge, "return !mDrawFrustum.mayIntersectBall3(rPos, radius);"), "isJudgedToClipDraw tests the draw volume");
        const std::string info = source("LiveActor/ClippingActorInfo.cpp");
        expect(occurrences(info, "isJudgedToClipDraw(*mCenter, ") == 2u,
               "both drawn-while-clipped tests ask the draw volume");
        expect(!holds(info, "isJudgedToClipFrustum(*mCenter, radius, 0)") && !holds(info, "mTestDrawn ? mRadius + ::sClipLeaveMargin : mRadius, 0)"),
               "no drawn-while-clipped test asks the run volume (its 500-unit near clip)");
    }

    // At the console's draw distance (DRAW DISTANCE Original) no model is flagged far, and one that was is whole at once.
    void consoleDistance() {
        const std::string actor = source("LiveActor/LiveActor.cpp");
        expect(holds(actor, "setModelFar(!ClippingJudge::isConsoleDistance() && MR::isDrawnFar(this));"), "no far flag is asked for");
        expect(holds(actor, "if (ClippingJudge::isConsoleDistance()) {") &&
                   (holds(actor, "pModel->offFlag(ModelFlag_Far);\n        return;") || holds(actor, "pModel->offFlag(ModelFlag_Far);\r\n        return;")),
               "a model that was far is whole at once");
    }

    void distanceModels() {
        expect(!nebula_view::showsDistanceModel(0u, true, false), "no distance model unless the host allows it");
        expect(nebula_view::showsDistanceModel(1u, true, false), "the distance model where allowed and far");
        expect(!nebula_view::showsDistanceModel(1u, true, true) && !nebula_view::showsDistanceModel(1u, false, false),
               "never near, never without far");
        const std::string lod = source("LiveActor/LodCtrl.cpp");
        expect(holds(lod, "nebula_view::showsDistanceModel(NebulaHost::option(NEBULA_OPTION_DISTANCE_MODELS), *mFar, *mNear)"),
               "LodCtrl swaps to the distance model only where the host allows it");
        expect(!holds(lod, "mFarModel != nullptr && *mFar && !*mNear"), "no swap by the view group alone");
    }

    void mirrors() {
        // A floor mirror (y = 0, normal up): a point 300 above shows 300 below.
        const float n[3] = {0.0f, 1.0f, 0.0f};
        const float p[3] = {120.0f, 300.0f, -40.0f};
        float image[3];
        nebula_view::mirrorPoint(p, n, 0.0f, image);
        expect(image[0] == 120.0f && image[1] == -300.0f && image[2] == -40.0f, "a point mirrors through the plane");
        // A tilted plane through (0, 100, 0): mirrored twice is the point again, and the plane's points stay.
        const float t[3] = {0.0f, 0.8f, 0.6f};
        const float d = -0.8f * 100.0f;
        float twice[3];
        nebula_view::mirrorPoint(p, t, d, image);
        nebula_view::mirrorPoint(image, t, d, twice);
        expect(std::fabs(twice[0] - p[0]) < 1e-3f && std::fabs(twice[1] - p[1]) < 1e-3f && std::fabs(twice[2] - p[2]) < 1e-3f,
               "mirrored twice is the point");
        const float on[3] = {7.0f, 100.0f, 0.0f};
        nebula_view::mirrorPoint(on, t, d, image);
        expect(std::fabs(image[1] - 100.0f) < 1e-3f, "the plane's points stay");
        const std::string mirror = source("LiveActor/MirrorActor.cpp");
        expect(holds(mirror, "!isSeenInMirror()") && !holds(mirror, "MR::isClipped(mHost) ||"),
               "the reflection is culled by the mirror's view, not by its host's clipping");
        expect(holds(mirror, "nebula_view::mirrorPoint(point, normal, -pCamera->mMirrorNormal.dot(pCamera->mMirrorPos), image);") &&
                   holds(mirror, "return !MR::getClippingJudge()->isJudgedToClipDraw(Vec3f(image[0], image[1], image[2]), mRadius);"),
               "the host's image is tested against the draw volume");
    }

    void margins() {
        expect(std::fabs(nebula_view::screenMargin(1920.0f, 1080.0f) - 1920.0f * 0.045f) < 1e-3f, "16:9: 4.5% of the width");
        expect(std::fabs(nebula_view::screenMargin(3840.0f, 1080.0f) - 1920.0f * 0.045f) < 1e-3f,
               "32:9: a 16:9 screen's margin at its height, not 4.5% of its width");
        expect(std::fabs(nebula_view::screenMargin(2560.0f, 1080.0f) - 1920.0f * 0.045f) < 1e-3f, "21:9 the same");
        expect(std::fabs(nebula_view::screenMargin(1440.0f, 1080.0f) - 1440.0f * 0.045f) < 1e-3f, "4:3: 4.5% of its width");
        const std::string screen = source("Util/ScreenUtil.cpp");
        expect(holds(screen, "nebula_view::screenMargin(static_cast< f32 >(getScreenWidth()), static_cast< f32 >(getScreenHeight()))") &&
                   !holds(screen, "return getScreenWidth() * 0.045f;"),
               "getScreenMargin is anchored to the height past 16:9");
    }

    // One pixel's ray through volumes, each a span of depths (near face, far face); some hold the camera (near < 0: the
    // near face behind the camera, never drawn), some reach past the far plane (far > kFar).
    struct Span {
        float near, far;
    };
    constexpr float kFar = 100.0f;

    unsigned truth(const std::vector< Span >& rSpans, float surface) {
        unsigned n = 0;
        for (const Span& s : rSpans) {
            n += s.near <= surface && surface < s.far ? 1u : 0u;
        }
        return n;
    }

    // In front of the surface (the depth test LEQUAL): back faces add, front faces take. Wrong with the camera inside.
    unsigned countInFront(const std::vector< Span >& rSpans, float surface) {
        std::uint8_t count = 0;
        for (const Span& s : rSpans) {
            if (s.near >= 0.0f && s.near <= surface) {
                count = static_cast< std::uint8_t >(count - 1u);
            }
            if (s.far <= kFar && s.far <= surface) {
                count = static_cast< std::uint8_t >(count + 1u);
            }
        }
        return static_cast< std::uint8_t >(-count) & 15u;
    }

    // Behind the surface (the volume material's GEQUAL, NEBULA_STENCIL_VOLUME's ops): back faces add, front faces take.
    // `clamped`: a face past the far plane is drawn at it (NEBULA_STENCIL_VOLUME_CLAMPED), else clipped away.
    unsigned countBehind(const std::vector< Span >& rSpans, float surface, bool clamped) {
        std::uint8_t count = 0;
        for (const Span& s : rSpans) {
            if (s.near >= 0.0f && s.near > surface && (clamped || s.near <= kFar)) {
                count = static_cast< std::uint8_t >(count - 1u);
            }
            if (s.far > surface && (clamped || s.far <= kFar)) {
                count = static_cast< std::uint8_t >(count + 1u);
            }
        }
        return count & 15u;
    }

    void carmacksReverse() {
        static std::mt19937 random(0xC4A3ACu);
        std::uniform_real_distribution< float > depth(0.0f, 130.0f);
        std::uniform_real_distribution< float > seen(0.0f, kFar - 1.0f);
        unsigned trials = 0, clampedRight = 0, insideFrontWrong = 0, insideTrials = 0, pastFarClippedWrong = 0, pastFarTrials = 0;
        for (unsigned trial = 0; trial < 6000; trial++) {
            std::vector< Span > spans;
            const unsigned count = 1u + trial % 9u;
            const bool cameraInside = trial % 3u == 1u;
            const bool pastFar = trial % 3u == 2u;
            for (unsigned k = 0; k < count; k++) {
                const float a = depth(random), b = depth(random);
                Span s{std::fmin(a, b), std::fmax(a, b) + 0.01f};
                if (cameraInside && k == 0u) {
                    s.near = -s.near - 1.0f;  // the camera stands in this volume
                }
                if (pastFar && k == 0u) {
                    s.far = kFar + 10.0f + s.far;  // this one reaches past the far plane
                    s.near = std::fmin(s.near, kFar - 5.0f);
                }
                spans.push_back(s);
            }
            const float surface = seen(random);
            const unsigned right = truth(spans, surface) & 15u;
            trials++;
            clampedRight += countBehind(spans, surface, true) == right ? 1u : 0u;
            if (cameraInside) {
                insideTrials++;
                insideFrontWrong += countInFront(spans, surface) != right ? 1u : 0u;
            }
            if (pastFar) {
                pastFarTrials++;
                pastFarClippedWrong += countBehind(spans, surface, false) != right ? 1u : 0u;
            }
        }
        expect(clampedRight == trials, "behind the surface, clamped: always the volumes holding the surface");
        expect(insideFrontWrong > insideTrials / 4u, "in front of the surface: wrong with the camera inside (why the game counts behind)");
        expect(pastFarClippedWrong > pastFarTrials / 4u, "behind the surface, clipped: wrong past the far plane (why the volumes clamp)");
        const std::string shadow = source("LiveActor/ShadowVolumeDrawer.cpp");
        const std::string clip = source("MapObj/ClipArea.cpp");
        const std::string draw = source("Util/DrawUtil.cpp");
        expect(holds(draw, "rMaterial.init(NEBULA_SHADER_FLAT_COLOR, SiteMaterial::BLEND_OPAQUE, NEBULA_COMPARE_GEQUAL, false, NEBULA_CULL_NONE);"),
               "the volume material counts behind the surface (GEQUAL)");
        expect(holds(shadow, "material.setStencil(NEBULA_STENCIL_ALWAYS, NEBULA_STENCIL_VOLUME_CLAMPED);") &&
                   !holds(shadow, "NEBULA_STENCIL_VOLUME);"),
               "the shadow volumes are clamped");
        expect(holds(clip, "material.setStencil(NEBULA_STENCIL_ALWAYS, NEBULA_STENCIL_VOLUME_CLAMPED);") &&
                   holds(clip, "material.mState.cull = NEBULA_CULL_NONE;") && !holds(clip, "NEBULA_STENCIL_ADD") &&
                   !holds(clip, "NEBULA_STENCIL_TAKE"),
               "the clip areas are one clamped draw of the closed shape");
        expect(NEBULA_STENCIL_VOLUME_CLAMPED == NEBULA_STENCIL_VOLUME + 1, "the clamped volume is the operation after the volume");
    }
}  // namespace

int main() {
    nearPlanes();
    consoleDistance();
    distanceModels();
    mirrors();
    margins();
    carmacksReverse();
    if (sFailures != 0) {
        std::printf("%d failures\n", sFailures);
        return 1;
    }
    std::printf("view policy: every rule holds\n");
    return 0;
}
