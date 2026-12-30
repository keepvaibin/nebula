#pragma once

#include <NebulaGpu.h>
#include <nebula_frame_list.h>
#include <nebula_game_api.h>
#include <nebula_math.h>
#include <nebula_model.h>
#include <new>
#include "Game/Render/RenderPath.hpp"
#include "Game/Render/ObliqueClip.hpp"

class ModelData;

// A draw's fixed state as the game writes it at a site: one value, whole, with the widths its lines and points take.
struct PassState {
    u8 blend_op, blend_src, blend_dst;
    u8 depth_test, depth_func, depth_write;
    u8 cull;
    u8 color_write, alpha_write;  // alpha_write 2: the pass's
    u8 stencil_func, stencil_op;  // stencil_func 0xFF: the pass's
    f32 line_width, point_size;   // lines and points in lines of a 456-line picture
    bool spread_lines, spread_points;  // a widened line's or point's texture spreads by a texel across it
    bool pixel_shading;  // the dynamic alpha test is proved uniformly passing; MSAA still covers geometry

    u32 word() const;
};

namespace PassStates {
    // Replace, depth off, no culling, colour and the pass's alpha.
    PassState plain();
    // Blending by these factors (one, zero: replace), depth as told, culling, the channels written.
    PassState use(u8 src, u8 dst, bool depthTest, u8 depthFunc, bool depthWrite, u8 cull, bool colorWrite, u8 alphaWrite);
    PassState fromWord(u32 state);
    void setDepth(PassState& rState, bool test, u8 func, bool write);
    void setBlend(PassState& rState, u8 src, u8 dst);
    void setNoBlend(PassState& rState);
}  // namespace PassStates

enum LightFalloff {
    LIGHT_FALLOFF_NONE = 0,
    LIGHT_FALLOFF_GENTLE,
    LIGHT_FALLOFF_MEDIUM,
    LIGHT_FALLOFF_STEEP,
};

// A light's values from what the game knows of it.
namespace LightValues {
    void color(NebulaLight* pLight, NebulaColor8 color);
    void pos(NebulaLight* pLight, f32 x, f32 y, f32 z);
    void dir(NebulaLight* pLight, f32 nx, f32 ny, f32 nz);
    // A specular light: its direction as a light at infinity, with the half-angle vector (for a viewer down -Z, or given).
    void specularDir(NebulaLight* pLight, f32 nx, f32 ny, f32 nz);
    void specularDirHA(NebulaLight* pLight, f32 nx, f32 ny, f32 nz, f32 hx, f32 hy, f32 hz);
    void attn(NebulaLight* pLight, f32 a0, f32 a1, f32 a2, f32 k0, f32 k1, f32 k2);
    void noSpot(NebulaLight* pLight);
    void distAttn(NebulaLight* pLight, f32 refDistance, f32 refBrightness, LightFalloff falloff);
}  // namespace LightValues

// The list of what this frame draws, being written. Everything here is the game thread's; `end` hands it to the renderer
// and the next frame writes another.
namespace Frame {
    // What the first frame starts from.
    void initDefaults();
    u32 number();
    // The list being written, by a number no other list has had, never 0 (G3.6). A list is not its frame: two lists are
    // written in one frame (each writer's own), and a list's store is written again for a later frame. A cache of what the
    // list holds (an index into it, memory of its own) is good only for the list it was filled for: it keeps this number
    // and takes it for a hit, never the frame's number.
    u32 listId();

    // A writer of lists besides the game thread's (G3.6 part 2c: a category's draws recorded into a list of its own):
    // its own list, pass state and drawers' states. Made once on the game thread and kept for the session, which holds
    // every writer made.
    struct Writer;
    Writer* newWriter();
    // The writer the calls from here on go to, null for the game thread's own; the one it replaced.
    Writer* useWriter(Writer* pWriter);
    // The switch's setting the list being written is written with (RenderPath.hpp): main's defaults, set at begin(), or
    // a test's (setPaths, after begin).
    const RenderPath::Setting& paths();
    void setPaths(RenderPath::Groups newGroups);
    void begin();
    void end();
    // svc.display, after end(): one display's picture as a frame list of its own, which the draws from displayBegin to
    // displayEnd fill and the host gets as output `output`'s (output_submit). Its writer starts from the main writer's
    // values and the main writer's stay as they were; number() does not move. displayBegin false, and nothing begun:
    // the renderer still holds that output's earlier lists.
    bool displayBegin(u32 output);
    void displayEnd(const NebulaOutputPicture& rPicture);

    // A drawer's own state while it writes lists (G3.6, FRAME-MODEL 2.17): each writer of lists (Recorder) has its own,
    // made at its first use there (T's default construction) and kept with that writer from one list to the next, as a
    // drawer's file-scope state was. T is the drawer's own type, in its own file, one kind each; it is never destroyed,
    // and holds nothing that needs it.
    enum LocalKind {
        Local_TextWriter,      // CharWriter.cpp
        Local_PaneDraw,        // UiCommon.cpp
        Local_Fur,             // FurDrawer.cpp
        Local_ShadowSurface,   // ShadowSurfaceDrawer.cpp
        Local_ImageEffect,     // ImageEffectLocalUtil.cpp
        Local_ParticleDraw,    // ParticleDraw.cpp
        Local_ParticleMaterial,  // ParticleResource.cpp
        Local_Kinds
    };
    // The writer's state of `kind`; `pMade` says whether it was made now (its memory then unwritten).
    void* localState(LocalKind kind, u32 bytes, u32 align, bool* pMade);
    template < class T >
    inline T& local(LocalKind kind) {
        bool made = false;
        void* const pState = localState(kind, static_cast< u32 >(sizeof(T)), alignof(T), &made);
        return made ? *new (pState) T() : *static_cast< T* >(pState);
    }

    // Memory for this frame's list, kept until the renderer lets the list go.
    void* arena(u32 bytes, u32 align);
    template < class T >
    inline T* alloc(u32 count) {
        return static_cast< T* >(arena(count * static_cast< u32 >(sizeof(T)), alignof(T)));
    }

    // The next item of the draw pass open, or of a new one. Its fields are the caller's to fill, all of them.
    NebulaFrameItem& addItem();
    NebulaFrameItem& itemAt(u32 index);
    u32 itemCount();
    // `flags`: NEBULA_CONSTANTS_*, the path of a switched step that wrote them (0 for a record no switch covers).
    u32 addConstants(u32 slot, u32 vertexRows, u32 pixelRows, const f32 (*pRows)[4], const u32* pCoordRows, u32 coordCount, u32 flags = 0);
    // A material form's record (FRAME-MODEL 2.11): the form's registered block (`slot`, material_form_register) with the
    // values of `instance`, the ambient pair `ambient` (Frame::currentAmbient) and the draw's own `pSources` (in the frame's
    // memory, their values in addSourceValues's rows) over it; NEBULA_NONE32 for none.
    u32 addMaterialConstants(u32 slot, u32 vertexRows, u32 pixelRows, const u32* pCoordRows, u32 coordCount, u32 instance,
                             u32 ambient, const NebulaFrameSource* pSources, u32 sourceCount, u32 camera);
    // `count` rows of source values in the list; the first's index.
    u32 addSourceValues(const f32 (*pRows)[4], u32 count);
    // A source of `instance` written this step: NEBULA_SOURCE_* `source` and `index`, `rows` rows from `value`.
    void addSource(u32 instance, u32 source, u32 index, u32 rows, u32 flags, u32 value);
    // The ambient pair of the lights now (useAmbient) as the list holds it: listed again only when a colour changed.
    u32 currentAmbient();
    u32 addBlock(const NebulaFrameBlock& rBlock);
    u32 camera(const f32 (*pView)[4], u32 role);

    // A view: how draws project and which part of the target they cover, one record (P-254). The projection is in the
    // host's depth terms, clip z / w from 1 at the near plane to 0 at the far one (reversed depth): the game's builders
    // (NebulaMtxPerspective, NebulaMtxOrtho, Proj3f) make the console's form, -1 at the near plane to 0 at the far one,
    // which the CPU's own readers keep, and perspective and orthographic turn its depth row over once.
    struct View {
        f32 mProjection[4][4];
        // A perspective view's planes and vertical field of view (radians) as the game built it; 0 when orthographic.
        f32 mNear;
        f32 mFar;
        f32 mFovY;
        f32 mViewport[6];  // left, top, width, height in parts of the pass's target; the depth range's near and far
        f32 mScissor[4];   // left, top, width, height in parts of the pass's target
        bool mOrthographic;
        f32 mClipPlane[4];  // the near plane's plane in the eye's space (NebulaFrameView clip_plane); all 0: none

        // All of the target, depths 0 to 1, under the orthographic projection of [-1, 1] across and down.
        static View whole();
        void perspective(const f32 (*pMtx)[4], f32 nearZ, f32 farZ, f32 fovYDegrees);
        void orthographic(const f32 (*pMtx)[4]);
        void viewport(f32 left, f32 top, f32 width, f32 height, f32 nearZ, f32 farZ);
        // The depth range scaled and moved (the console's z scale and offset): near * scale + offset, far likewise.
        void depth(f32 scale, f32 offset);
        void scissor(f32 left, f32 top, f32 width, f32 height);
        // The near plane moved onto `pPlane` (eye space, its kept side >= 0; ObliqueClip.hpp): only the depth row
        // changes. A plane that keeps nothing ahead leaves the view as it was.
        void clipPlane(const f32 pPlane[4]) {
            if (!mOrthographic && ObliqueClip::apply(mProjection, pPlane, 1.0f, 0.0f)) {
                for (u32 i = 0; i < 4; i++) {
                    mClipPlane[i] = pPlane[i];
                }
            }
        }
    };

    // The view draws take from now on: a record (listed at the next draw), or one this list holds by its id.
    void useView(const View& rView);
    void useViewId(u32 id);
    // The view draws take now, and its id in the list (listed when asked).
    const View& view();
    u32 viewId();
    // The draws from moveBegin to moveEnd follow the pointer or the finger at the picture's moment (NebulaFrameMove):
    // their views are listed with the move. The game's rules keep the step's place.
    void moveBegin(const NebulaFrameMove& rMove);
    void moveEnd();
    // A print pressed into the scene's surfaces (NebulaSurfaceDecal, W4d), in the scene camera's eye space: the enhanced
    // and traced looks put it on before any light. Past NEBULA_SURFACE_DECALS_MOST in a list the rest are dropped.
    void addSurfaceDecal(const NebulaSurfaceDecal& rDecal);
    u32 surfaceDecalCount();
    // The bodies moving through the water at this world step (NebulaWaterContact; WaterContacts::gather): the next list
    // made carries them, a later one none. Past NEBULA_WATER_CONTACTS_MOST the rest are dropped.
    void setWaterContacts(const NebulaWaterContact* pContacts, u32 count);
    // The stage's zones and their placed layers in the scenario `scenario` (StageDataHolder, once it is chosen): every
    // list made after carries them until the next call; none (count 0, scenario 0) when the stage ends. Past
    // NEBULA_ZONES_MOST the rest are dropped.
    void setZones(const NebulaZoneLayers* pZones, u32 count, u32 scenario);

    // A light as a record (FRAME-MODEL 2.14): its values in the world, or in the eye for one that follows the camera, and
    // a stamp that moves only when they do (no two contents share a stamp). Its owner keeps it, with the source it is made
    // from; the frame list copies it only when a draw takes it under a stamp it has not seen at that number.
    struct LightRecord {
        constexpr LightRecord() : mLight(), mStamp(0), mFollows(false) {
        }

        NebulaFrameLight mLight;
        u32 mStamp;  // 0: never set
        bool mFollows;
    };
    // The record holds `rLight` (in the world, or in the eye when `follows`) from now on.
    void setLightRecord(LightRecord* pRecord, const NebulaLight& rLight, bool follows);

    // The lights draws take now: light `index` of the set is the record as it stands. A material names a light by its
    // number (0 and 1 the actor's lights, 2 the alpha light, 3 the shine, 4 the point light).
    void useLight(u32 index, const LightRecord& rRecord);
    // The point lights (LightPointCtrl): the first at number 4, the others from number 8 on, which no other light takes;
    // light 4's term sums them (program.hlsli light_term). A light taken at 4 by useLight ends those past the eight.
    enum {
        cPointLight = 4,
        cMorePointLights = 8,
    };
    void usePointLights(const LightRecord* const* ppRecords, u32 count);
    // Each light draws take now in a colour (r g b times pColor, 0-1), until untintLights puts back what this saved
    // into pSaved and pStamps (room for cTintedLights each); returns how many it saved.
    enum { cTintedLights = 32 };
    u32 tintLights(const f32* pColor, NebulaFrameLight* pSaved, u32* pStamps);
    void untintLights(const NebulaFrameLight* pSaved, const u32* pStamps, u32 count);
    // The lights' ambient colours now (0-1), channels 0 and 1 (FRAME-MODEL 2.14: a set is its lights and its ambient): a
    // material with its own sets them (MaterialDraw::send), an actor's light channel 0's after it; they stay for the draws
    // after them. A material record that reads the ambient names this pair (currentAmbient).
    void useAmbient(u32 channel, const f32* pColor);
    void useAmbient(u32 channel, NebulaColor8 color);
    const f32* ambientColor(u32 channel);
    // The lights at a scene draw's start: numbers 0 to 7 the white light at the eye, its specular
    // direction down; no point lights.
    void startLights();
    // The list's set of the lights now, under the block's camera (whose view the world lights take); each set once a list.
    u32 currentLightSet(u32 block);

    // A state word with what the pass decides: its alpha and its stencil.
    u32 finishState(u32 state);
    void setPassAlpha(bool write);
    void setPassStencil(u8 test, u8 op);

    // Room for `count` layout inputs that lasts until the next call with the same `which` (cLayoutRoomBuild: the pipeline
    // being made) by the same list writer. Any count.
    enum { cLayoutRoomBuild = 0, cLayoutRooms = 1 };
    NebulaLayoutInput* layoutRoom(u32 which, u32 count);

    // A pipeline of a written shader for these fixed values and this vertex layout.
    u32 sitePipeline(u32 shader, u32 state, const NebulaModelMesh* pMesh);
    // A cooked form's programs over a site's vertices: inputs the site has none of read zero.
    u32 formPipeline(u64 vertex, u64 pixel, const u8* pFormInputs, u32 formInputCount, u32 state, const NebulaLayoutInput* pInputs, u32 inputCount, u32 stride);
    u32 sitePipeline(u32 shader, u32 state, const NebulaLayoutInput* pInputs, u32 inputCount, u32 stride);
    // The particles' shapes built by the vertex stage (NebulaParticleShape, R4.4).
    u32 particleShapePipeline(u32 state);
    // The font material over CharWriter's instanced glyphs.
    u32 glyphPipeline(u32 state);
    // TDDraw's shapes made from their numbers (shape_instances.hlsl), coloured by the written shader `pixelShader`.
    u32 shapePipeline(u32 pixelShader, u32 state);

    bool pixelLit();
    // Whether the effects take the light about them, give their own past white and meet surfaces softly this frame
    // (NEBULA_OPTION_EFFECT_LIGHT): enhanced lighting and ray tracing.
    bool effectLight();
    void notDrawn(const ModelData* pData, u32 material, u32 replace, u32 pass);

    // Whose drawing follows, from frame to frame.
    void setObject(u32 slot, u32 generation);
    u32 objectSlot();
    u32 objectGeneration();
    u32 nextPart();
    // The number the object's next draw takes. A drawer whose parts come and go (a strip skipped, a piece that draws only
    // some of the time) gives each part a number of its own, so a part is paired with itself from frame to frame and never
    // with the part that drew in its place.
    void setPart(u32 part);
    u32 newSlot();

    // Passes, in the order the game draws them. Keys name textures as RenderTexture does.
    void targetBegin(const void* pKey, f32 across, f32 down, u32 clearRgba);
    void targetBeginPixels(const void* pKey, u32 width, u32 height, u32 clearRgba);
    void targetBeginOverFrame(const void* pKey, f32 across, f32 down, u32 clearRgba, const void* pFrameKey,
                              NebulaTargetChannels channels, const void* pDepthKey);
    // The same into a target of a size in pixels.
    void targetBeginPixelsOverFrame(const void* pKey, u32 width, u32 height, u32 clearRgba, const void* pFrameKey,
                                    NebulaTargetChannels channels, const void* pDepthKey);
    void targetEnd(const void* pKey, NebulaTargetChannels channels = NEBULA_TARGET_RGBA);
    void clear(u32 clearRgba, u32 channels);
    void clearFrame(u32 clearRgba, u32 channels);
    // Every pipeline the cook listed, for the host to prepare ahead of play.
    void registerPipelineList();
    // A pipeline (pipeline_register) and a texture table (texture_table) by the host's id: the list states what each
    // draw pass reads and writes from their state words and the targets a table names (nebula_frame_list.h keys).
    u32 registerPipeline(const NebulaPipelineDesc& rDesc, const NebulaLayoutInput* pInputs);
    // The session's tables (the site pipelines, the pipeline states, the texture tables, the site patterns' index lists)
    // grow while lists are written, and any list writer may add to them (G3.6, FRAME-MODEL 2.17): each find or add holds
    // this lock, over the table and the host's registration only, never over game code. Not taken twice by one thread.
    void lockTables();
    void unlockTables();
    struct TablesHeld {
        TablesHeld() {
            lockTables();
        }
        ~TablesHeld() {
            unlockTables();
        }
        TablesHeld(const TablesHeld&) = delete;
        TablesHeld& operator=(const TablesHeld&) = delete;
    };
    u32 textureTable(const NebulaFrameTexture* pList, u32 count);
    // `listOnly`: the picture is read by this list and the next one's passes before its own copy, never later
    // (NEBULA_COPY_LIST_ONLY): the renderer makes it only where a pass of the list reads it.
    void copyFrame(const void* pKey, bool listOnly = false);
    // copyFrame, the picture also the headset's eye's (svc.xr; NEBULA_COPY_XR_EYE), drawn from located frame `serial`.
    void copyEye(const void* pKey, u32 eye, u32 serial);
    // copyFrame, the picture keeping the scene's light past white where the frame has it (NEBULA_COPY_WIDE): a view of
    // svc.viewport with HDR output.
    void copyFrameWide(const void* pKey);
    // A layer recorded once and drawn twice (svc.xr's 2D panel). The caller clears the frame to the layer's first
    // background and calls layerBegin; records the layer; layerEnd; keeps that picture; clears to the second background
    // and calls layerAgain: the passes between layerBegin and layerEnd are drawn again there, as they were recorded
    // (no game code runs twice).
    void layerBegin();
    void layerEnd();
    void layerAgain();
    // The frame's depth so far as `pKey`'s picture, at full precision in the host's encoding (reversed: 1 nearest).
    void copyDepth(const void* pKey);
    void takeFrame(const void* pKey);
    void show();

    void sceneBegin(const f32 (*pView)[4]);  // rows of the camera, then the player's up and 1, or zeros
    // The scene's view is the view draws take now: its projection and viewport, named by the scene's begin (FM 1.9).
    void sceneView();
    // The scene's camera is inside a body of water this frame (`inWater`: NEBULA_FRAME_CAMERA_IN_WATER) or a little over one, `pPoint`
    // of its still surface and `pUp` the way out there, world space.
    void sceneByWater(const f32* pPoint, const f32* pUp, bool inWater);
    // Draws ordered far to near at `camera` (NebulaFrameSortRun): each entry's draws come after its sortEntry, at `point`
    // (world space) with `bias` added to its depth and `rank` before it; sortEnd ends the run. An in-between picture
    // orders the entries again at its own camera.
    void sortBegin(u32 camera);
    void sortEntry(const f32* pPoint, f32 bias, u32 rank);
    void sortEnd();
    void opaqueEnd();  // the scene's camera (sceneBegin's) under the view draws take now
    void sceneEnd();
    void scene2D(bool begin);
    void mirror(bool begin);
    // The list draws the scene once for each of several views (NEBULA_FRAME_SPLIT_VIEWS).
    void splitViews();
    // From window to windowEnd the frame's draws (not a target's) take their viewport and scissor inside this part of the
    // screen (parts of it): the HUD inside one view.
    void window(f32 left, f32 top, f32 width, f32 height);
    void windowEnd();
    void phase(u8 phase);
    // The draws from here on are of this category (NEBULA_CATEGORY_*; 0 none): what the game draws them as.
    void category(u8 category);
    // G3.6 part 2c-3: a category run recorded later, on a worker. deferChunk takes the run's place in the list and its
    // start (the main writer's values now) and returns true when the run is deferred: the switch's group `chunks` new,
    // the main writer's, no sort run, move or target open. The caller then draws nothing now; runChunks records each
    // deferred run, in its own writer, by `draw(context, job)` (job: its number among the runs deferred since the last
    // runChunks, from 0), the runs of one group (pGroupOf[job], from 0 to groupCount) on one thread in their order, the
    // groups on the workers. A run's draws read only what the game's draws read and write only their own objects and
    // their writer's list: two groups never draw one object. Both on the game thread; runChunks before anything else
    // the main writer records.
    bool deferChunk(u8 category);
    u32 deferredChunks();
    void runChunks(u32 groupCount, const u32* pGroupOf, void (*draw)(void* context, u32 job), void* context);
    // A bloom pass: `pValues` (threshold, level 1's and level 2's tap weights, intensity; none for the hold) in its
    // row, the channel and the ring's radius per unit.
    void bloom(u32 kind, const f32* pValues, u32 channel, f32 ring);
    // draw.post: the host's program `program` over the frame, its params four rows of four.
    void post(u32 program, const f32 (*pRows)[4], const u32* pTextures = nullptr);
    // draw.native: `fn(pUser, frame)` called by the host at draw point `point`.
    void native(u32 point, void (*fn)(void*, const NebulaFrame*), void* pUser);
    void cameraCut(u32 cuts);
    // The list's world_steps (nebula_frame_list.h), before its end.
    void worldSteps(u32 steps);
}  // namespace Frame
