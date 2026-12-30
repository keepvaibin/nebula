#pragma once

#include <NebulaGpu.h>
#include <nebula_frame_list.h>
#include <nebula_math.h>
#include <nebula_model.h>
#include "Game/Render/Clip.hpp"
#include "Game/Render/LayoutRows.hpp"
#include "Game/Render/MaterialSources.hpp"
#include "Game/Render/SwapTables.hpp"

class Joint;
class Mesh;
class Model;
class ModelData;
class TypedDraw;

// A frame texture's sampler fields from a model's sampler (FRAME-MODEL 2.10).
inline void setFrameSampler(NebulaFrameTexture& rOut, const NebulaModelSampler& rSampler) {
    rOut.wrap_s = rSampler.wrap_s;
    rOut.wrap_t = rSampler.wrap_t;
    rOut.min_linear = rSampler.min_linear;
    rOut.mag_linear = rSampler.mag_linear;
    rOut.mip_filter = rSampler.mip_filter;
    rOut.anisotropy = rSampler.anisotropy;
    rOut.min_lod = rSampler.min_lod;
    rOut.max_lod = rSampler.max_lod;
    rOut.lod_bias = rSampler.lod_bias;
}

// A material: everything its draw reads, as plain values, starting as the file gave them. A model file's materials are
// shared by its models; a model whose material moves (animation, a controller) draws its own copy (Model::ownMaterial).
class GameTexture;

class Material {
public:
    void init(ModelData* pData, u32 index);

    // The texture matrices, once the values they are made from changed.
    void calc();

    u32 getIndex() const {
        return mIndex;
    }
    u32 getID() const {
        return mFile->same_as;
    }
    // Drawn in the translucent buffer, as the cook decided from the draw mode (model_ir.rs read_material).
    bool isTranslucent() const {
        return (mFile->flags & NEBULA_MATL_TRANSLUCENT) != 0;
    }
    Material* getNext() const {
        return mNext;
    }
    Mesh* getMesh() const {
        return mMesh;
    }
    Joint* getJoint() const {
        return mJoint;
    }
    ModelData* getModelData() const {
        return mData;
    }

    // Whether a row of one of its forms takes `source` (NEBULA_SOURCE_*) of `index`.
    bool readsSource(u32 source, u32 index) const;

    // Textures a mod shows in place of a map's (content.model set_texture); a model's own copy of a material alone has
    // one. A map's is shown while the map still has the image it had when the texture was given: a clip that moves it
    // wins.
    struct TextureSwap {
        const GameTexture* mTexture[8];
        u32 mFileIndex[8];
    };
    TextureSwap* mSwap = nullptr;

    // Slots 0 to getSlotCount() - 1 hold every map, coordinate and matrix the material has (its sources, mSources).
    u32 getSlotCount() const {
        return mSources.getSlotCount();
    }
    CoordMatrix* getCoordMatrix(u32 index) const {
        return mSources.getCoordMatrix(index);
    }
    void setCoordMatrix(u32 index, const CoordMatrix& rMatrix) {
        mSources.setCoordMatrix(index, rMatrix);
    }
    u32 getCoordCount() const {
        return mFileSources->coord_count;
    }
    u32 getTextureIndex(u32 map) const {
        return mSources.getTextureIndex(map);
    }
    void setTextureIndex(u32 map, u32 number) {
        mSources.setTextureIndex(map, number);
    }
    bool hasAmbient() const {
        return (mFileSources->flags & NEBULA_SOURCES_AMBIENT) != 0;
    }

    bool usesMap(u32 map) const {
        return map < mFile->slot_count && (fileSlot(map).uses & NEBULA_SLOT_USES_MAP) != 0;
    }
    bool usesCoord(u32 coord) const {
        return coord < mFile->slot_count && (fileSlot(coord).uses & NEBULA_SLOT_USES_COORD) != 0;
    }
    const NebulaModelSlot& fileSlot(u32 slot) const;
    bool usesLight(u32 channel, u32 light) const {
        return channel < 4 && (mFile->light_masks[channel] & (1u << light)) != 0;
    }

    // The form wanted, or -1 when the model was not cooked with it.
    struct FormKey {
        u8 mReplace;
        u8 mPass;
        bool mNormalCoord;
        bool mFogLinear;
        bool mLit;
    };
    s32 findForm(const FormKey& rKey) const;
    const NebulaModelFormEntry* getForm(s32 index) const;

    // The value of the source CROW names (NEBULA_SOURCE_*, its index), from the material's sources as they stand: `*pRows`
    // rows (3 for a coordinate's matrix, 0 for a source the list or the cook gives). A billboard's coordinate that reads
    // the eye is its matrix as it is: the picture's view turns it (R3.7).
    void fillSource(u32 source, u32 index, f32 (*pOut)[4], u32* pRows) const;

    // A model's own copy (Model::ownMaterial): what it hands the renderer is its own from here.
    void startCopy();
    // FRAME-MODEL 2.11: a material written since its load has an instance, the render thread's record
    // of its sources' values, made at its first write. Once a list: the sources that took another value since the last
    // list it wrote (all of them at its first write, and after a long time unnamed) go into the list. The instance's id
    // (the material has it from when it was made: it does not depend on what is drawn first), or NEBULA_NONE32 for a
    // material as it was loaded.
    u32 instanceOf();

    const NebulaModelMatl* mFile;
    const NebulaModelSources* mFileSources;  // what the file starts its sources from
    ModelData* mData;
    Material* mNext;
    Mesh* mMesh;
    Joint* mJoint;
    u32 mIndex;
    // What its rows are made from: colours, fog, maps, coordinates and their matrices. A setter that changes one moves
    // its stamp (FRAME-MODEL 2.11); the getters mark nothing.
    MaterialSources mSources;

    // What it has handed the renderer, form by form.
    struct FormState {
        u32 mTable;
        u32 mTableStamp;
        u32 mTableDataStamp;
        SwapTables mSwaps;  // the tables of draws that swap one map's image (MaterialDraw::tableOf)
        u32 mPipeline;
        u32 mPipelineState;
        u64 mPipelineLayout;  // meshLayoutKey
        // The form's block (material_form_register) and the record of it in the list last written.
        u32 mFormSlot;
        u32 mNewList;  // the list (Frame::listId) the record was made in
        u32 mNewIndex;
        u32 mNewInstance;
        u32 mNewAmbient;
        u32 mNewCamera;
        u32* mCoordRows;
        u32 mCoordRowCount;
        bool mAnalysed;
        bool mReadsAmbient;
        bool mEyeRows;  // its block has rows the picture's view turns (NEBULA_SOURCE_EYE_ON_BILLBOARD)
    };
    FormState* formState(s32 index);

    FormState* mForms;
    u32 mSourceHash;  // the model's name and its own, from frame to frame
    bool mFollowsView;
    u32 mLoadStamp;  // mSources' stamp as init left it

    // A source of the instance and the value last written into a list.
    struct InstanceSource {
        u8 mSource;  // NEBULA_SOURCE_*
        u8 mRows;
        u16 mReserved;
        u32 mIndex;
        f32 mSent[3][4];
    };
    struct Instance {
        u32 mId;  // given when the material is made (init, startCopy); never 0 after
        bool mBuilt;  // mSources made (the first write)
        u32 mSentStamp;
        u32 mFrame;  // the list that last named it
        bool mFresh;
        bool mStale;       // svc.display said its values since the step's lists last did
        u32 mDisplayList;  // the display's list that last named it
        u32 mSourceCount;
        InstanceSource* mSources;  // every source the material's forms name that a write can change
    };
    Instance mInstance;
};

// Where a mesh keeps a vertex input, or the zero stream: appended to `pInputs` at pDesc->input_count, which counts it.
void meshLayoutInput(NebulaPipelineDesc* pDesc, NebulaLayoutInput* pInputs, u16 semantic, const NebulaModelMesh& rMesh);
// One value per layout meshLayoutInput gives: meshes with one value read their inputs from the same places.
u64 meshLayoutKey(const NebulaModelMesh& rMesh);

// A colour register a draw sets, by name: the numbers are the material data's (0 the stage output, which no draw sets), so a
// call can never land one register down.
enum MaterialRegister : u32 {
    MaterialRegister_0 = 1,
    MaterialRegister_1 = 2,
    MaterialRegister_2 = 3,
};

// A material set up for draws: which form it draws, and what these draws change of its values. Draws take everything from
// here; nothing carries to another set-up but the ambient colours.
class MaterialDraw {
public:
    MaterialDraw();
    explicit MaterialDraw(Material* pMaterial);

    // Starts over with `pMaterial`: its ambient colours load.
    void send(Material* pMaterial);
    // A model's own copy of the material sent: the same form, its values, the ambient colours as they stand.
    void sendOwn(Material* pMaterial, const Material* pShared);

    // A pass that replaces its stages (`mode` 1-5; alphas A0, A1; drawn above `ref`, -1 always).
    void override(u32 mode, f32 a0, f32 a1, f32 ref);
    // The alpha written over the reflection pass (override mode 5).
    void overrideAlpha(f32 alpha);
    // Coordinate 0 the vertices' normals and texture 0 `texture` (`width` x `height`), repeated, linear.
    void overrideCoordinate(u32 texture, u32 width, u32 height);
    // Another image in a map (a character's swapped eyes or hands).
    void swapImage(u32 map, u32 texture);
    // A form edited for a pass (NEBULA_FORM_PASS_*), added to those already on.
    void applyPass(u8 pass);

    void setCoordinate(u32 coord, const f32 (*pMtx)[4]);
    void setRegister(MaterialRegister reg, NebulaColor8 color);
    const f32* getRegister(MaterialRegister reg);
    void setMaterialColor(u32 channel, NebulaColor8 color);
    void setAmbient(u32 channel, NebulaColor8 color);
    void setFog(f32 start, f32 end, f32 nearZ, f32 farZ, NebulaColor8 color);
    // The fog's start and end made from the place (x, y, z) at `strength` in each picture's view (MR::calcFogStartEnd's
    // rule), not the step's main camera: a mirror's view and a picture between two steps have their own.
    void setFogAnchor(f32 x, f32 y, f32 z, f32 strength);
    // The draw's pipeline state in place of the material's.
    void setState(u32 state);
    u32 getState() const;
    // A solid drawn on `steps` of NEBULA_ITEM_FADE_STEPS of its pixels (LookChoices::fadeSteps), all of them whole.
    void setFade(u8 steps) {
        mFade = steps;
    }
    // Flat colour in place of the material (NEBULA_SHADER_FLAT_COLOR).
    void setFlatColor(f32 r, f32 g, f32 b, f32 a);
    // A site shader of the mesh's own vertices in place of the material, its two rows of constants (`pColor` first):
    // the player's rim behind a surface (NEBULA_SHADER_SILHOUETTE_RIM, Game/Render/SilhouetteRim.hpp).
    void setSiteShader(u32 shader, const f32* pColor, const f32* pShape);

    // A draw of `pMesh` under the matrices `pModel` made last.
    void draw(Model* pModel, Mesh* pMesh);
    // One mesh of a model file under `rDraw`'s single matrix, in the material's own form.
    void drawUnder(TypedDraw& rDraw, Mesh* pMesh);
    // Sets a site's draws on this material's form and values, its vertices its own.
    void bind(TypedDraw& rDraw);
    // The same with another mesh in place of the material's own.
    Material* getMaterial() const {
        return mOwn != nullptr ? mOwn : mMaterial;
    }

private:
    enum {
        Edit_Register1 = 1u << 0,    // and 2, 3
        Edit_MaterialColor0 = 1u << 3,
        Edit_Ambient0 = 1u << 5,
        Edit_Fog = 1u << 7,
        Edit_Coord = 1u << 8,  // mCoordEdits
        Edit_Scale0 = 1u << 9,
        Edit_FogAnchor = 1u << 10,
    };

    // A coordinate's rows and a map's image this set-up changes, in the frame's memory.
    struct CoordEdit {
        CoordEdit* mNext;
        u32 mCoord;
        f32 mRows[3][4];
    };
    struct ImageEdit {
        ImageEdit* mNext;
        u32 mMap;
        u32 mTexture;
    };
    CoordEdit* findCoord(u32 coord) const;
    ImageEdit* findImage(u32 map) const;

    void clear();
    s32 resolveForm();
    // The set-up's edits as the record's own sources, in the frame's memory.
    const NebulaFrameSource* ownSources(u32* pCount) const;
    void drawFlat(Model* pModel, Mesh* pMesh);
    u32 constantsOf(s32 formIndex, const NebulaModelFormEntry& rForm);
    u32 tableOf(s32 formIndex, const NebulaModelFormEntry& rForm);
    u32 pipelineOf(s32 formIndex, const NebulaModelFormEntry& rForm, const Mesh* pMesh);

    Material* mMaterial;
    Material* mOwn;
    Material::FormKey mKey;
    u32 mEdits;
    bool mHasOverride;
    bool mHasState;
    bool mCoordinateTexture;
    u32 mState;
    ImageEdit* mImageEdits;
    CoordEdit* mCoordEdits;
    bool mFlat;
    f32 mOverride[4];
    f32 mRegisters[3][4];
    f32 mMaterialColors[2][4];
    f32 mAmbient[2][4];
    f32 mFogValues[2][4];
    f32 mFogAnchor[4];
    f32 mScale0[4];
    f32 mFlatColor[4];
    f32 mFlatShape[4];  // the site shader's second row (setSiteShader)
    u32 mFlatShader;    // NEBULA_SHADER_FLAT_COLOR, or setSiteShader's
    s32 mForm;
    bool mFormLit;
    u8 mFade;
};
