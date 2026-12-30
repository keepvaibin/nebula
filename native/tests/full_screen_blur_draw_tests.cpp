// SPDX-License-Identifier: GPL-3.0-only
// The full-screen blur as it is drawn (Game/Screen/FullScreenBlur.cpp, the bosses' roars): the game's own code records it
// into a frame list, and this test follows the list's draws on one flat colour a picture, blending each by its pipeline's
// state as a device does.
//
// In 2.0.0 the second layer was set on the material after the draw site had taken it, so the first was drawn twice and the
// blur texture never; the pass that keeps the screen for the next frame blended it by its own alpha over a cleared target;
// and both pipelines were first asked for by the first blur's draws, which a player's program left out until they were made.
// How the constant alpha reaches the pixels is runtime/src/render/shape_material_tests.cpp's.
#include "Game/Render/FrameList.hpp"
#include "Game/Render/GameTexture.hpp"
#include "Game/Render/Material.hpp"
#include "Game/Render/Model.hpp"
#include "Game/Render/ModelData.hpp"
#include "Game/Render/RenderTexture.hpp"
#include "Game/Render/TypedDraw.hpp"
#include "Game/Screen/FullScreenBlur.hpp"
#include "Game/System/Arenas.hpp"
#include "Game/System/GameAssets.hpp"
#include "Game/System/NebulaArena.hpp"
#include "Game/System/NebulaHost.hpp"
#include "Game/Util/CameraUtil.hpp"
#include "Game/Util/DrawUtil.hpp"
#include "Game/Util/GameLightSignal.hpp"
#include "Game/Util/MathUtil.hpp"
#include "Game/Util/PlayerUtil.hpp"
#include "Game/Util/ScreenUtil.hpp"
#include "Game/Util/StringUtil.hpp"

#include "test_support.h"
#include "frame_pages_host.hpp"

#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <vector>

namespace {
    int sFailures;

    void expect(bool ok, const char* pWhat) {
        if (!ok) {
            printf("FAIL %s\n", pWhat);
            sFailures++;
        }
    }

    NebulaFrameList* sList;
    std::vector< NebulaPipelineDesc > sPipelines;                      // id - 1
    std::vector< std::vector< NebulaFrameTexture > > sTables;  // id - 1
    bool sDrawing;            // a blur is being drawn
    u32 sRegisteredInPlay;  // pipelines first asked for by its draws

    void* heapAlloc(void*, size_t size) {
        return malloc(size);
    }
    void* heapRealloc(void*, void* p, size_t size) {
        return realloc(p, size);
    }
    void heapFree(void*, void* p) {
        free(p);
    }
    void log(void*, const char*) {
    }
    uint32_t option(void*, uint32_t) {
        return 0;  // the original look
    }
    void gameStage(void*, const char*) {
    }
    void submitFrame(void*, NebulaFrameList* pList) {
        sList = pList;
    }
    uint32_t pipelineRegister(void*, const NebulaPipelineDesc* pDesc, const NebulaLayoutInput*) {
        sPipelines.push_back(*pDesc);
        sRegisteredInPlay += sDrawing ? 1u : 0u;
        return static_cast< uint32_t >(sPipelines.size());
    }
    uint32_t textureTable(void*, const NebulaFrameTexture* pList, uint32_t count) {
        sTables.emplace_back(pList, pList + count);
        return static_cast< uint32_t >(sTables.size());
    }

    NebulaHostServices sHost;

    // The two pictures, by their texture ids.
    const u32 cScreen = 11;
    const u32 cBlur = 12;
    GameTexture sScreen;
    GameTexture sBlur;
}  // namespace

extern "C" const NebulaHostServices* nebula_host(void) {
    return &sHost;
}

// What the blur takes from the rest of the game.
namespace RenderTexture {
    u32 idOf(const void*) {
        return cBlur;  // the one target it draws into
    }
}  // namespace RenderTexture
namespace GameAssets {
    bool open(const char*, File*) {
        return false;
    }
    const void* map(s32) {
        return nullptr;
    }
}  // namespace GameAssets
namespace ModelSys {
    Mtx mViewMtx;
    u32 mViewRole;
    void (*mViewEffect)(u8 camera, Mtx44 out) = nullptr;  // no view of svc.viewport draws here
    u32 currentCamera() {
        return NEBULA_NONE32;
    }
}  // namespace ModelSys
namespace GameLightSignal {
    u32 pictureTakes() {
        return 0;
    }
}  // namespace GameLightSignal
namespace MR {
    FormattedName::FormattedName(const char* pFormat, ...) : mText(mInline) {
        va_list args;
        va_start(args, pFormat);
        vsnprintf(mInline, sizeof(mInline), pFormat, args);
        va_end(args);
    }
    FormattedName::~FormattedName() {
    }
    const Pos3f& getCameraViewMtx() {
        NEBULA_PANIC("MR::getCameraViewMtx is not part of this test");
    }
    Vec3f getCamZdir() {
        NEBULA_PANIC("MR::getCamZdir is not part of this test");
    }
    Vec3f getCamYdir() {
        NEBULA_PANIC("MR::getCamYdir is not part of this test");
    }
    s32 getScreenWidth() {
        return 832;
    }
    void loadProjectionMtx() {
    }
    void loadViewMtx() {
    }
    const GameTexture& getScreenTexture() {
        return sScreen;
    }
    GameTexture* getFullScreenBlurTexture() {
        return &sBlur;
    }
    void useOrthographic(const f32 (*)[4]) {
    }
    void setDefaultViewportAndScissor() {
    }
    Frame::View cameraView() {
        NEBULA_PANIC("MR::cameraView is not part of this test");
    }
    bool normalizeOrZero(Vec3f*) {
        NEBULA_PANIC("MR::normalizeOrZero is not part of this test");
    }
    bool isNearZero(const Vec3f&, f32) {
        NEBULA_PANIC("MR::isNearZero is not part of this test");
    }
}  // namespace MR
namespace Arenas {
    NebulaArena* permanent() {
        NEBULA_PANIC("Arenas::permanent is not part of this test");
    }
}  // namespace Arenas
NebulaArena* NebulaArena::makeCurrent() {
    NEBULA_PANIC("NebulaArena::makeCurrent is not part of this test");
}
ArenaOwned::ArenaOwned() : mArena(nullptr) {
    (void)mArena;
}
ArenaOwned::~ArenaOwned() {
}
GameTexture::~GameTexture() {
}
const NebulaFrameTexture& GameTexture::frameTexture() const {
    static NebulaFrameTexture record;
    record.texture = this == &sBlur ? cBlur : cScreen;
    return record;
}
u32 ModelData::getTextureId(u32) const {
    NEBULA_PANIC("ModelData::getTextureId is not part of this test");
}
u32 Model::block(const Material*) {
    NEBULA_PANIC("Model::block is not part of this test");
}
NebulaArena* NebulaArena::sRoot = nullptr;
NebulaArena* NebulaArena::findFromRoot(void*) {
    return nullptr;
}
void* operator new[](size_t size, NebulaArena*, int) {
    return ::operator new[](size);
}
void* operator new(size_t size, NebulaArena*, int) {
    return ::operator new(size);
}

namespace {
    // One pixel of a flat picture.
    struct Colour {
        f32 v[4];
    };
    bool near(const Colour& a, const Colour& b) {
        return fabsf(a.v[0] - b.v[0]) < 0.0005f && fabsf(a.v[1] - b.v[1]) < 0.0005f && fabsf(a.v[2] - b.v[2]) < 0.0005f;
    }
    Colour over(const Colour& rNew, const Colour& rOld, f32 alpha) {
        return {{rNew.v[0] * alpha + rOld.v[0] * (1.0f - alpha), rNew.v[1] * alpha + rOld.v[1] * (1.0f - alpha),
                 rNew.v[2] * alpha + rOld.v[2] * (1.0f - alpha), rOld.v[3]}};
    }

    struct Drawn {
        Colour frame, blur;
        u32 layers;       // draws over the frame
        bool wroteAlpha;  // one of them wrote the frame's alpha
        bool understood;
    };

    // The list's draws on flat pictures: `frame` the frame before the blur, `screen` the captured screen, `blur` what the blur
    // texture holds.
    Drawn follow(const NebulaFrameList& rList, Colour frame, const Colour& screen, Colour blur) {
        Drawn out = {frame, blur, 0, false, true};
        for (u32 p = 0; p < rList.pass_count; p++) {
            const NebulaFramePass& rPass = rList.passes[p];
            if (rPass.kind != NEBULA_PASS_DRAW) {
                continue;
            }
            Colour target = out.frame;
            if (rPass.target != 0) {
                out.understood &= rPass.target == cBlur;
                target = out.blur;
                if (rPass.load == 1) {
                    for (u32 c = 0; c < 4; c++) {
                        target.v[c] = static_cast< f32 >(rPass.clear_rgba >> (24u - 8u * c) & 0xFFu) / 255.0f;
                    }
                }
            }
            for (u32 i = 0; i < rPass.item_count; i++) {
                const NebulaFrameItem& rItem = rList.items[rPass.first_item + i];
                if (rItem.textures == 0) {
                    out.understood = false;  // a layer with no picture
                    continue;
                }
                const NebulaPipelineDesc& rDesc = sPipelines[rItem.pipeline - 1];
                const std::vector< NebulaFrameTexture >& rTable = sTables[rItem.textures - 1];
                const f32 (*const pRows)[4] = rList.constants[rItem.constants].rows;
                const u32 vertex = static_cast< u32 >((rDesc.vertex & ~NEBULA_PROGRAM_SITE) >> 1);
                const u32 pixel = static_cast< u32 >((rDesc.pixel & ~NEBULA_PROGRAM_SITE) >> 1);
                out.understood &= vertex == NEBULA_SHADER_SHAPE_INSTANCES && rTable.size() == 1;
                Colour source = rTable[0].texture == cBlur ? out.blur : screen;
                out.understood &= rPass.target != rTable[0].texture;  // never the texture it draws into
                if (pixel == NEBULA_SHADER_TEX_CONST_ALPHA) {
                    source.v[3] = pRows[0][3];
                } else {
                    out.understood &= pixel == NEBULA_SHADER_DD_TEXTURE;
                }
                const u32 blend = rDesc.state & 0x3FFu;
                if (blend == (NEBULA_STATE_BLEND(NEBULA_BLEND_ADD, NEBULA_FACTOR_SRC_ALPHA, NEBULA_FACTOR_INV_SRC_ALPHA))) {
                    target = over(source, target, source.v[3]);
                } else {
                    out.understood &= (blend & 3u) == NEBULA_BLEND_REPLACE;
                    target = {{source.v[0], source.v[1], source.v[2], target.v[3]}};
                }
                out.understood &= (rDesc.state & NEBULA_STATE_COLOR_WRITE) != 0u;
                out.wroteAlpha |= (rDesc.state & NEBULA_STATE_ALPHA_WRITE) != 0u && rPass.target == 0;
                out.layers += rPass.target == 0 ? 1u : 0u;
            }
            (rPass.target != 0 ? out.blur : out.frame) = target;
        }
        return out;
    }

    // One frame of the game with a blur in it (none: `alpha` below 0), and what it draws.
    Drawn step(const Colour& frame, const Colour& screen, const Colour& blur, s32 alpha, s32 alphaBefore) {
        if (sList != nullptr) {
            sList->released = 1;
            sList = nullptr;
        }
        Frame::begin();
        if (alpha >= 0) {
            sDrawing = true;
            MR::drawFullScreenBlur(15.0f, 15.0f, static_cast< u8 >(alpha), static_cast< u8 >(alphaBefore));
            sDrawing = false;
        }
        Frame::end();
        return follow(*sList, frame, screen, blur);
    }
}  // namespace

// The list written is the step's own: no mod has a display (Game/System/LumaDisplay.hpp).
namespace luma {
    namespace display {
        s32 current() {
            return -1;
        }
    }  // namespace display
}  // namespace luma

int main() {
    sHost.size = sizeof(sHost);
    sHost.version = NEBULA_GAME_API_VERSION;
    sHost.heap_alloc = heapAlloc;
    sHost.heap_realloc = heapRealloc;
    sHost.heap_free = heapFree;
    frame_pages_host::install(sHost);
    sHost.log = log;
    sHost.option = option;
    sHost.game_stage = gameStage;
    sHost.submit_frame = submitFrame;
    sHost.pipeline_register = pipelineRegister;
    sHost.texture_table = textureTable;
    Frame::initDefaults();
    // As a scene loads (CenterScreenBlur::init).
    MR::prepareFullScreenBlur();
    expect(sPipelines.size() == 2, "both of the blur's pipelines are registered while the scene loads");

    // Red the frame, green the captured screen, blue an earlier frame's blur. The captured screen's alpha is what the scene left
    // there: a quarter here.
    const Colour red = {{1.0f, 0.0f, 0.0f, 0.5f}};
    const Colour green = {{0.0f, 1.0f, 0.0f, 0.25f}};
    const Colour blue = {{0.0f, 0.0f, 1.0f, 1.0f}};
    const f32 a = 80.0f / 255.0f;
    const f32 b = 40.0f / 255.0f;
    step(red, green, blue, 0, 0);  // the blur's first frame

    // A blur in its middle: the screen at the one alpha, the blur texture over it at the other.
    Drawn now = step(red, green, blue, 80, 40);
    expect(now.understood, "the blur is two shapes over the frame and one into the blur texture");
    expect(now.layers == 2, "two layers over the frame");
    expect(near(now.frame, over(blue, over(green, red, a), b)),
           "the frame shows through the screen at the first alpha and the last frame's blur at the second");
    expect(!now.wroteAlpha, "the frame's alpha stays");
    expect(near(now.blur, green), "the blur texture holds the screen whole, whatever alpha the screen has");
    expect(sRegisteredInPlay == 0, "no pipeline is first asked for by a blur's draws");

    // No strength at all: the frame as it was.
    now = step(red, green, blue, 0, 0);
    expect(near(now.frame, red), "a blur at no strength leaves the frame alone");

    // A second blur, at its full strength from its first frame: the end of the one before (blue) is not shown.
    step(red, green, blue, -1, 0);
    step(red, green, blue, -1, 0);
    now = step(red, green, blue, 80, 40);
    expect(near(now.frame, over(green, over(green, red, a), b)), "a second blur's first frame shows nothing of the blur before it");
    now = step(red, green, now.blur, 80, 40);
    expect(near(now.frame, over(green, over(green, red, a), b)), "and its second frame shows its own first");
    now = step(red, green, blue, 80, 40);
    expect(near(now.frame, over(blue, over(green, red, a), b)), "and from then on the last frame's");

    if (sFailures == 0) {
        printf("full screen blur draw tests: all pass\n");
    }
    return sFailures == 0 ? 0 : 1;
}
