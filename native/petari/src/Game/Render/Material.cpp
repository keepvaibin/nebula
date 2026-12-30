#include "Game/System/LumaDisplay.hpp"
#include "Game/Render/Material.hpp"
#include "Game/Render/TypedDraw.hpp"
#include "Game/Render/FrameList.hpp"
#include "Game/Render/LookChoices.hpp"
#include "Game/Render/Model.hpp"
#include "Game/Render/ModelData.hpp"
#include "Game/Render/GameTexture.hpp"
#include "Game/System/NebulaArena.hpp"
#include <nebula_format.h>
#include <string.h>

extern "C" const NebulaHostServices* nebula_host(void);

namespace {
    // The last material instance's id (FRAME-MODEL 2.11): ids are never given twice in a session. Given when a material is
    // made (init, startCopy), in the order they are made, never in a draw.
    u32 sLastInstance = 0;
}  // namespace

const NebulaModelSlot& Material::fileSlot(u32 slot) const {
    return mData->getSlot(mFile->first_slot + slot);
}

void Material::init(ModelData* pData, u32 index) {
    const NebulaModelMatl* pFile = pData->getMaterialFile(index);
    const NebulaModelSources* pStart = pData->getSources(pFile->sources);
    mFile = pFile;
    mFileSources = pStart;
    mData = pData;
    mNext = nullptr;
    mMesh = pFile->mesh != NEBULA_MODEL_NONE && pData->mMeshes != nullptr ? &pData->mMeshes[pFile->mesh] : nullptr;
    mJoint = pFile->joint != NEBULA_MODEL_NONE && pData->mJoints != nullptr ? &pData->mJoints[pFile->joint] : nullptr;
    mIndex = index;
    mForms = nullptr;
    mSourceHash = pFile->name_hash;
    mFollowsView = false;
    memset(&mInstance, 0, sizeof(mInstance));
    mInstance.mId = ++sLastInstance;

    mSources.growSlots(pFile->slot_count);
    for (u32 i = 0; i < pFile->slot_count; i++) {
        mSources.setTextureIndex(i, fileSlot(i).texture);
    }
    for (u32 i = 0; i < 2; i++) {
        mSources.setMaterialColor(i, pStart->material_color[i]);
        mSources.setAmbientColor(i, pStart->ambient_color[i]);
    }
    for (u32 i = 0; i < 4; i++) {
        mSources.setRegister(i, pStart->registers[i]);
        mSources.setConstant(i, pStart->constants[i]);
    }
    FogInfo fog;
    fog.mType = static_cast< u8 >(pStart->fog.curve | (pStart->fog.orthographic != 0 ? 8 : 0));
    fog.mStartZ = pStart->fog.start;
    fog.mEndZ = pStart->fog.end;
    fog.mNearZ = pStart->fog.near_z;
    fog.mFarZ = pStart->fog.far_z;
    fog.mColor = colorBytes(pStart->fog.color);
    mSources.setFog(fog);

    for (u32 i = 0; i < pStart->coord_count; i++) {
        const NebulaModelCoordinate& rFile = pData->getCoord(pStart->first_coord + i);
        MaterialCoord coord;
        coord.mInput = rFile.input;
        coord.mRows = rFile.rows;
        coord.mMatrix = rFile.matrix;
        mSources.setCoord(i, coord);
    }
    for (u32 i = 0; i < pStart->matrix_count; i++) {
        const NebulaModelCoordMatrix& rFile = pData->getCoordMatrix(pStart->first_matrix + i);
        if (mSources.getCoordMatrix(rFile.slot) == nullptr) {
            mSources.setCoordMatrix(rFile.slot, CoordMatrix());
        }
        CoordMatrix& rMatrix = *mSources.getCoordMatrix(rFile.slot);
        CoordMatrixInfo info = rMatrix.getInfo();
        info.mProjection = rFile.projection;
        info.mMode = rFile.mode;
        info.mOrder = rFile.order;
        info.mCenter.x = rFile.center[0];
        info.mCenter.y = rFile.center[1];
        info.mCenter.z = rFile.center[2];
        info.mSRT.mScaleX = rFile.scale[0];
        info.mSRT.mScaleY = rFile.scale[1];
        info.mSRT.mRotation = rFile.rotation;
        info.mSRT.mTranslationX = rFile.translation[0];
        info.mSRT.mTranslationY = rFile.translation[1];
        memcpy(info.mEffectMtx, rFile.effect, sizeof(rFile.effect));
        rMatrix.setInfo(info);
        mFollowsView = mFollowsView || rMatrix.followsView() || ((pFile->flags & NEBULA_MATL_ON_BILLBOARD) != 0 && rMatrix.readsEye());
    }
    calc();
    mLoadStamp = mSources.getStamp();
}

void Material::startCopy() {
    mForms = nullptr;
    memset(&mInstance, 0, sizeof(mInstance));
    mInstance.mId = ++sLastInstance;
}

// The rows of the source CROW names, from this material's sources as they stand. A source the list or the cook gives
// (the ambient pair, a warp matrix, the pass's values, none) has no rows here.
void Material::fillSource(u32 source, u32 index, f32 (*pOut)[4], u32* pRows) const {
    *pRows = 1;
    switch (source) {
    case NEBULA_SOURCE_REGISTER:
        if (index < MaterialSources::cRegisters) {
            memcpy(pOut[0], mSources.getRegister(index), sizeof(f32) * 4);
            return;
        }
        break;
    case NEBULA_SOURCE_CONSTANT:
        if (index < MaterialSources::cConstants) {
            memcpy(pOut[0], mSources.getConstant(index), sizeof(f32) * 4);
            return;
        }
        break;
    case NEBULA_SOURCE_MATERIAL_COLOR:
        if (index < MaterialSources::cColors) {
            memcpy(pOut[0], mSources.getMaterialColor(index), sizeof(f32) * 4);
            return;
        }
        break;
    case NEBULA_SOURCE_FOG:
        memcpy(pOut[0], mSources.getFogRow(0), sizeof(f32) * 4);
        return;
    case NEBULA_SOURCE_FOG_COLOR:
        memcpy(pOut[0], mSources.getFogRow(1), sizeof(f32) * 4);
        return;
    case NEBULA_SOURCE_MAP_SIZE: {
        // xy the size of the map its scale comes from, zw the map's own; a map without a texture is 1 by 1.
        const auto sizeOf = [this](u32 map, f32* pSize) {
            const u32 number = getTextureIndex(map);
            if (number == NEBULA_NONE32) {
                pSize[0] = pSize[1] = 1.0f;
            } else {
                const ModelTexture* pTexture = mData->getTexture(number);
                pSize[0] = pTexture->mWidth;
                pSize[1] = pTexture->mHeight;
            }
        };
        sizeOf(index, pOut[0] + 2);
        const u32 map = index < mFile->slot_count ? fileSlot(index).scale_map : NEBULA_SLOT_NO_MAP;
        if (map != NEBULA_SLOT_NO_MAP) {
            sizeOf(map, pOut[0]);
        } else {
            pOut[0][0] = pOut[0][2];
            pOut[0][1] = pOut[0][3];
        }
        return;
    }
    case NEBULA_SOURCE_COORD: {
        // The coordinate's matrix as it stands (a billboard's eye rows unturned: the picture's view turns them, R3.7); the
        // identity for a coordinate without one.
        *pRows = 3;
        for (u32 r = 0; r < 3; r++) {
            pOut[r][0] = r == 0 ? 1.0f : 0.0f;
            pOut[r][1] = r == 1 ? 1.0f : 0.0f;
            pOut[r][2] = r == 2 ? 1.0f : 0.0f;
            pOut[r][3] = 0.0f;
        }
        const MaterialCoord* pCoord = mSources.findCoord(index);
        const u32 place = pCoord != nullptr ? pCoord->mMatrix : NEBULA_COORD_IDENTITY;
        const CoordMatrix* pMatrix = place != NEBULA_COORD_IDENTITY ? getCoordMatrix(place) : nullptr;
        if (pMatrix != nullptr) {
            for (u32 r = 0; r < 3; r++) {
                memcpy(pOut[r], pMatrix->getMtx()[r], sizeof(f32) * 4);
            }
        }
        return;
    }
    default:
        break;
    }
    *pRows = 0;
}

namespace {
    // A source a write can change: the ambient pair is the list's, a warp matrix and the alpha reference are the cook's,
    // the replacing pass's values the draw's.
    bool instanceSource(u32 source) {
        return source == NEBULA_SOURCE_REGISTER || source == NEBULA_SOURCE_CONSTANT || source == NEBULA_SOURCE_MATERIAL_COLOR ||
               source == NEBULA_SOURCE_FOG || source == NEBULA_SOURCE_FOG_COLOR || source == NEBULA_SOURCE_MAP_SIZE ||
               source == NEBULA_SOURCE_COORD;
    }
}  // namespace

u32 Material::instanceOf() {
    if (!mInstance.mBuilt) {
        if (mSources.getStamp() == mLoadStamp) {
            return NEBULA_NONE32;
        }
        // Its first write: every source its forms name that a write can change, once each, in the order the forms name
        // them.
        const NebulaModelView& rView = mData->mView;
        const auto sourceAt = [&](u32 form, u32 k) -> const NebulaModelRowSource& {
            const NebulaModelFormEntry& rForm = mData->getForm(mFile->first_form + form);
            const u32 at = k < rForm.vertex_row_count ? rForm.first_vertex_row + k : rForm.first_pixel_row + (k - rForm.vertex_row_count);
            return mData->entry< NebulaModelRowSource >(rView.sources_at, rView.source_stride, at);
        };
        const auto rowsOf = [&](u32 form) {
            const NebulaModelFormEntry& rForm = mData->getForm(mFile->first_form + form);
            return rForm.vertex_row_count + rForm.pixel_row_count;
        };
        InstanceSource* pSources = nullptr;
        u32 count = 0;
        for (u32 pass = 0; pass < 2; pass++) {
            count = 0;
            for (u32 f = 0; f < mFile->form_count; f++) {
                for (u32 k = 0; k < rowsOf(f); k++) {
                    const NebulaModelRowSource& rSource = sourceAt(f, k);
                    if (!instanceSource(rSource.source)) {
                        continue;
                    }
                    // Named by an earlier row of any form: counted there.
                    bool earlier = false;
                    for (u32 g = 0; g <= f && !earlier; g++) {
                        const u32 end = g < f ? rowsOf(g) : k;
                        for (u32 j = 0; j < end && !earlier; j++) {
                            const NebulaModelRowSource& rOther = sourceAt(g, j);
                            earlier = rOther.source == rSource.source && rOther.index == rSource.index;
                        }
                    }
                    if (earlier) {
                        continue;
                    }
                    if (pSources != nullptr) {
                        InstanceSource& rOut = pSources[count];
                        memset(&rOut, 0, sizeof(rOut));
                        rOut.mSource = rSource.source;
                        rOut.mIndex = rSource.index;
                    }
                    count++;
                }
            }
            if (pass == 0) {
                if (count == 0) {
                    break;
                }
                // In the material's arena, as the material: made at its first draw, while the arena that lasts
                // the game is the current one (P-343).
                pSources = new (NebulaArena::findFromRoot(this), 0) InstanceSource[count];
            }
        }
        mInstance.mSources = pSources;
        mInstance.mSourceCount = count;
        mInstance.mBuilt = true;
        mInstance.mFresh = true;
    }
    const u32 frame = Frame::number();
    // svc.display: a display's list, which is written after the step's own, leaves the record of what the step's lists
    // said as it is, so the main screen's lists are what they are with no display open.
    const bool display = luma::display::current() >= 0;
    if (display) {
        if (mInstance.mDisplayList == Frame::listId()) {
            return mInstance.mId;
        }
        mInstance.mDisplayList = Frame::listId();
    } else if (!mInstance.mFresh && mInstance.mFrame == frame) {
        return mInstance.mId;
    }
    const bool whole = mInstance.mFresh || frame - mInstance.mFrame > NEBULA_INSTANCE_RESEND_LISTS;
    if (!display) {
        mInstance.mFrame = frame;
    }
    if (!whole && !mInstance.mStale && mInstance.mSentStamp == mSources.getStamp()) {
        return mInstance.mId;
    }
    const bool stale = mInstance.mStale;
    u32 flags = whole ? static_cast< u32 >(NEBULA_FRAME_SOURCE_FIRST) : 0u;
    for (u32 i = 0; i < mInstance.mSourceCount; i++) {
        InstanceSource& rSource = mInstance.mSources[i];
        f32 value[3][4];
        u32 rows = 0;
        fillSource(rSource.mSource, rSource.mIndex, value, &rows);
        if (rows == 0) {
            continue;
        }
        if (whole || stale || rSource.mRows != rows || memcmp(rSource.mSent, value, rows * sizeof(value[0])) != 0) {
            if (!display) {
                rSource.mRows = static_cast< u8 >(rows);
                memcpy(rSource.mSent, value, rows * sizeof(value[0]));
            }
            Frame::addSource(mInstance.mId, rSource.mSource, rSource.mIndex, rows, flags, Frame::addSourceValues(value, rows));
            flags = 0;
        }
    }
    if (display) {
        // The host now holds the display's values: the step's next list says all of them again.
        mInstance.mStale = !mInstance.mFresh;
        return mInstance.mId;
    }
    mInstance.mStale = false;
    mInstance.mSentStamp = mSources.getStamp();
    mInstance.mFresh = false;
    return mInstance.mId;
}

// Each matrix's calc says whether it was made again (CoordMatrix::calc); the sources mark the material then.
void Material::calc() {
    mSources.calcMatrices();
}

bool Material::readsSource(u32 source, u32 index) const {
    const NebulaModelView& rView = mData->mView;
    for (u32 i = 0; i < mFile->form_count; i++) {
        const NebulaModelFormEntry& rForm = mData->getForm(mFile->first_form + i);
        for (u32 k = 0; k < rForm.vertex_row_count + rForm.pixel_row_count; k++) {
            const u32 at = k < rForm.vertex_row_count ? rForm.first_vertex_row + k : rForm.first_pixel_row + (k - rForm.vertex_row_count);
            const NebulaModelRowSource& rRow = mData->entry< NebulaModelRowSource >(rView.sources_at, rView.source_stride, at);
            if (rRow.source == source && rRow.index == index) {
                return true;
            }
        }
    }
    return false;
}

s32 Material::findForm(const FormKey& rKey) const {
    const u8 flags = static_cast< u8 >((rKey.mNormalCoord ? NEBULA_FORM_NORMAL_COORD : 0) | (rKey.mLit ? NEBULA_FORM_LIT : 0) |
                                       (rKey.mFogLinear ? NEBULA_FORM_FOG_LINEAR : 0));
    const u8 mask = NEBULA_FORM_NORMAL_COORD | NEBULA_FORM_LIT | NEBULA_FORM_FOG_LINEAR;
    for (u32 i = 0; i < mFile->form_count; i++) {
        const NebulaModelFormEntry& rForm = mData->getForm(mFile->first_form + i);
        if (rForm.replace == rKey.mReplace && rForm.pass == rKey.mPass && (rForm.flags & mask) == flags) {
            return static_cast< s32 >(i);
        }
    }
    return -1;
}

const NebulaModelFormEntry* Material::getForm(s32 index) const {
    return &mData->getForm(mFile->first_form + static_cast< u32 >(index));
}

Material::FormState* Material::formState(s32 index) {
    if (mForms == nullptr) {
        // In the material's arena: made at its first draw, while the arena that lasts the game is the current one, a
        // scene's materials left theirs there scene after scene (P-343).
        mForms = new (NebulaArena::findFromRoot(this), 0) FormState[mFile->form_count];
        memset(mForms, 0, sizeof(FormState) * mFile->form_count);
        for (u32 i = 0; i < mFile->form_count; i++) {
            mForms[i].mTable = NEBULA_NONE32;
            mForms[i].mPipeline = NEBULA_NONE32;
            mForms[i].mFormSlot = NEBULA_NONE32;
            mForms[i].mNewList = NEBULA_NONE32;
        }
    }
    return &mForms[index];
}

MaterialDraw::MaterialDraw() {
    clear();
}

MaterialDraw::MaterialDraw(Material* pMaterial) {
    send(pMaterial);
}

void MaterialDraw::clear() {
    mMaterial = nullptr;
    mOwn = nullptr;
    mKey.mReplace = 0;
    mKey.mPass = 0;
    mKey.mNormalCoord = false;
    mKey.mFogLinear = false;
    mKey.mLit = false;
    mFormLit = false;
    mEdits = 0;
    mHasOverride = false;
    mHasState = false;
    mState = 0;
    mImageEdits = nullptr;
    mCoordEdits = nullptr;
    mCoordinateTexture = false;
    mFlat = false;
    mFlatShader = NEBULA_SHADER_FLAT_COLOR;
    mForm = -1;
    mFade = NEBULA_ITEM_FADE_STEPS;
    mOverride[0] = mOverride[1] = mOverride[2] = mOverride[3] = 0.0f;
}

void MaterialDraw::send(Material* pMaterial) {
    clear();
    mMaterial = pMaterial;
    if (pMaterial->hasAmbient()) {
        Frame::useAmbient(0, pMaterial->mSources.getAmbientColor(0));
        Frame::useAmbient(1, pMaterial->mSources.getAmbientColor(1));
    }
}

void MaterialDraw::sendOwn(Material* pMaterial, const Material* pShared) {
    mOwn = pMaterial != nullptr && pMaterial != pShared ? pMaterial : nullptr;
}

void MaterialDraw::override(u32 mode, f32 a0, f32 a1, f32 ref) {
    mKey.mReplace = static_cast< u8 >(mode);
    mHasOverride = true;
    mOverride[0] = static_cast< f32 >(mode);
    mOverride[1] = a0;
    mOverride[2] = a1;
    mOverride[3] = ref;
    mForm = -1;
}

void MaterialDraw::overrideAlpha(f32 alpha) {
    if (mOverride[0] == 5.0f) {
        mOverride[1] = alpha;
    }
}

void MaterialDraw::overrideCoordinate(u32 texture, u32 width, u32 height) {
    mKey.mNormalCoord = true;
    mForm = -1;
    mScale0[0] = mScale0[2] = width;
    mScale0[1] = mScale0[3] = height;
    mEdits |= Edit_Scale0;
    swapImage(0, texture);
    mCoordinateTexture = true;
}

MaterialDraw::ImageEdit* MaterialDraw::findImage(u32 map) const {
    for (ImageEdit* pEdit = mImageEdits; pEdit != nullptr; pEdit = pEdit->mNext) {
        if (pEdit->mMap == map) {
            return pEdit;
        }
    }
    return nullptr;
}

MaterialDraw::CoordEdit* MaterialDraw::findCoord(u32 coord) const {
    for (CoordEdit* pEdit = mCoordEdits; pEdit != nullptr; pEdit = pEdit->mNext) {
        if (pEdit->mCoord == coord) {
            return pEdit;
        }
    }
    return nullptr;
}

void MaterialDraw::swapImage(u32 map, u32 texture) {
    ImageEdit* pEdit = findImage(map);
    if (pEdit == nullptr) {
        pEdit = Frame::alloc< ImageEdit >(1);
        pEdit->mNext = mImageEdits;
        pEdit->mMap = map;
        mImageEdits = pEdit;
    }
    pEdit->mTexture = texture;
}

void MaterialDraw::applyPass(u8 pass) {
    mKey.mPass |= pass;
    mForm = -1;
}

void MaterialDraw::setCoordinate(u32 coord, const f32 (*pMtx)[4]) {
    CoordEdit* pEdit = findCoord(coord);
    if (pEdit == nullptr) {
        pEdit = Frame::alloc< CoordEdit >(1);
        pEdit->mNext = mCoordEdits;
        pEdit->mCoord = coord;
        mCoordEdits = pEdit;
    }
    memcpy(pEdit->mRows, pMtx, sizeof(pEdit->mRows));
    mEdits |= Edit_Coord;
}

void MaterialDraw::setRegister(MaterialRegister reg, NebulaColor8 color) {
    const u32 number = reg - MaterialRegister_0;
    colorFromBytes(color, mRegisters[number]);
    mEdits |= Edit_Register1 << number;
}

const f32* MaterialDraw::getRegister(MaterialRegister reg) {
    const u32 number = reg - MaterialRegister_0;
    if ((mEdits & (Edit_Register1 << number)) == 0) {
        u32 rows = 0;
        f32 value[3][4];
        getMaterial()->fillSource(NEBULA_SOURCE_REGISTER, number, value, &rows);
        memcpy(mRegisters[number], value[0], sizeof(mRegisters[number]));
        mEdits |= Edit_Register1 << number;
    }
    return mRegisters[number];
}

void MaterialDraw::setMaterialColor(u32 channel, NebulaColor8 color) {
    colorFromBytes(color, mMaterialColors[channel & 1]);
    mEdits |= Edit_MaterialColor0 << (channel & 1);
}

void MaterialDraw::setAmbient(u32 channel, NebulaColor8 color) {
    colorFromBytes(color, mAmbient[channel & 1]);
    mEdits |= Edit_Ambient0 << (channel & 1);
}

void MaterialDraw::setFog(f32 start, f32 end, f32 nearZ, f32 farZ, NebulaColor8 color) {
    mFogValues[0][0] = start;
    mFogValues[0][1] = end;
    mFogValues[0][2] = nearZ;
    mFogValues[0][3] = farZ;
    mFogValues[1][0] = color.r / 255.0f;
    mFogValues[1][1] = color.g / 255.0f;
    mFogValues[1][2] = color.b / 255.0f;
    mFogValues[1][3] = 2.0f;
    mEdits |= Edit_Fog;
    // The draw's fog replaces the material's, its kind too. A form cooked with the material's own kind has no fog
    // lines where that kind is none (most of Mario's materials, the file's fog block being empty), so the linear form
    // is taken for those as for a material with no fog at all.
    const NebulaModelSources* pFile = getMaterial()->mFileSources;
    mKey.mFogLinear = (pFile->flags & NEBULA_SOURCES_FOG) == 0 || pFile->fog.curve == NEBULA_FOG_NONE;
    mForm = -1;
}

void MaterialDraw::setFogAnchor(f32 x, f32 y, f32 z, f32 strength) {
    mFogAnchor[0] = x;
    mFogAnchor[1] = y;
    mFogAnchor[2] = z;
    mFogAnchor[3] = strength;
    mEdits |= Edit_FogAnchor;
}

void MaterialDraw::setState(u32 state) {
    mState = state;
    mHasState = true;
}

u32 MaterialDraw::getState() const {
    return mHasState ? mState : mMaterial->mFile->state;
}

void MaterialDraw::setFlatColor(f32 r, f32 g, f32 b, f32 a) {
    mFlat = true;
    mFlatShader = NEBULA_SHADER_FLAT_COLOR;
    mFlatColor[0] = r;
    mFlatColor[1] = g;
    mFlatColor[2] = b;
    mFlatColor[3] = a;
}

void MaterialDraw::setSiteShader(u32 shader, const f32* pColor, const f32* pShape) {
    mFlat = true;
    mFlatShader = shader;
    memcpy(mFlatColor, pColor, sizeof(mFlatColor));
    memcpy(mFlatShape, pShape, sizeof(mFlatShape));
}

s32 MaterialDraw::resolveForm() {
    Material* pMaterial = getMaterial();
    mKey.mLit = Frame::pixelLit();
    s32 form = pMaterial->findForm(mKey);
    if (form < 0 && mKey.mLit) {
        mKey.mLit = false;
        form = pMaterial->findForm(mKey);
    }
    if (form < 0 && mKey.mFogLinear) {
        // A replacing pass has no linear form: drawn without the draw's fog, not lost.
        mKey.mFogLinear = false;
        form = pMaterial->findForm(mKey);
    }
    if (form < 0 && (mKey.mPass & NEBULA_FORM_PASS_FLEXIBLE_COORDINATES) != 0) {
        // A model a mod made for one object used by another: drawn as it is, not lost.
        mKey.mPass &= static_cast< u8 >(~NEBULA_FORM_PASS_FLEXIBLE_COORDINATES);
        form = pMaterial->findForm(mKey);
    }
    return form;
}

namespace {
    // What a form's rows say of it, once (CROW): whether any row reads the ambient pair, and which vertex rows begin a
    // coordinate matrix (between two game frames these move as matrices, the rest mix).
    void analyseForm(Material::FormState* pState, const NebulaModelFormEntry& rForm, const ModelData* pData) {
        const NebulaModelView& rView = pData->mView;
        const u32 rowCount = rForm.vertex_row_count + rForm.pixel_row_count;
        pState->mAnalysed = true;
        pState->mReadsAmbient = false;
        pState->mCoordRowCount = 0;
        pState->mCoordRows = nullptr;
        for (u32 pass = 0; pass < 2; pass++) {
            u32 next = 0;
            for (u32 k = 0; k < rowCount; k++) {
                const u32 at = k < rForm.vertex_row_count ? rForm.first_vertex_row + k : rForm.first_pixel_row + (k - rForm.vertex_row_count);
                const NebulaModelRowSource& rSource = pData->entry< NebulaModelRowSource >(rView.sources_at, rView.source_stride, at);
                if (rSource.source == NEBULA_SOURCE_AMBIENT) {
                    pState->mReadsAmbient = true;
                }
                if (k < rForm.vertex_row_count && rSource.source == NEBULA_SOURCE_COORD && rSource.part == 0) {
                    if (pass == 1) {
                        pState->mCoordRows[next] = k;
                    }
                    next++;
                }
            }
            if (pass == 0) {
                pState->mCoordRowCount = next;
                if (next == 0) {
                    break;
                }
                pState->mCoordRows = new (NebulaArena::findFromRoot(pState), 0) u32[next];  // the material's arena
            }
        }
    }
}  // namespace

namespace {
    // The matrix of `coord` that a view's own camera makes anew, or null: the step gave it the game camera's.
    const CoordMatrix* viewMatrix(const Material* pMaterial, u32 coord) {
        const MaterialCoord* pCoord = pMaterial->mSources.findCoord(coord);
        if (pCoord == nullptr || pCoord->mMatrix == NEBULA_COORD_IDENTITY) {
            return nullptr;
        }
        const CoordMatrix* pMatrix = pMaterial->getCoordMatrix(pCoord->mMatrix);
        return pMatrix != nullptr && pMatrix->getCamera() != CoordCamera_None ? pMatrix : nullptr;
    }

    u32 viewMatrices(const Material* pMaterial) {
        u32 count = 0;
        for (u32 c = 0; ModelSys::mViewEffect != nullptr && c < pMaterial->mSources.getSlotCount(); c++) {
            count += viewMatrix(pMaterial, c) != nullptr ? 1 : 0;
        }
        return count;
    }
}  // namespace

const NebulaFrameSource* MaterialDraw::ownSources(u32* pCount) const {
    const Material* pMaterial = getMaterial();
    const u32 ofView = viewMatrices(pMaterial);
    u32 count = ofView;
    for (const CoordEdit* pEdit = mCoordEdits; pEdit != nullptr; pEdit = pEdit->mNext) {
        count++;
    }
    count += 3 + 2 + 2 + 2 + 1 + 1;
    NebulaFrameSource* pOut = Frame::alloc< NebulaFrameSource >(count);
    u32 n = 0;
    const auto add = [&](u32 source, u32 index, u32 rows, const f32* pValue) {
        NebulaFrameSource& rOut = pOut[n++];
        rOut.instance = NEBULA_NONE32;
        rOut.source = static_cast< u8 >(source);
        rOut.rows = static_cast< u8 >(rows);
        rOut.flags = 0;
        rOut.reserved = 0;
        rOut.index = index;
        rOut.value = Frame::addSourceValues(reinterpret_cast< const f32 (*)[4] >(pValue), rows);
    };
    for (u32 r = 0; r < 3; r++) {
        if ((mEdits & (Edit_Register1 << r)) != 0) {
            add(NEBULA_SOURCE_REGISTER, r, 1, mRegisters[r]);
        }
    }
    for (u32 c = 0; c < 2; c++) {
        if ((mEdits & (Edit_MaterialColor0 << c)) != 0) {
            add(NEBULA_SOURCE_MATERIAL_COLOR, c, 1, mMaterialColors[c]);
        }
        if ((mEdits & (Edit_Ambient0 << c)) != 0) {
            add(NEBULA_SOURCE_AMBIENT, c, 1, mAmbient[c]);
        }
    }
    if ((mEdits & Edit_Fog) != 0) {
        add(NEBULA_SOURCE_FOG, 0, 1, mFogValues[0]);
        add(NEBULA_SOURCE_FOG_COLOR, 0, 1, mFogValues[1]);
    }
    if ((mEdits & Edit_FogAnchor) != 0) {
        add(NEBULA_SOURCE_FOG_ANCHOR, 0, 1, mFogAnchor);
    }
    if ((mEdits & Edit_Scale0) != 0) {
        add(NEBULA_SOURCE_MAP_SIZE, 0, 1, mScale0);
    }
    if (mHasOverride) {
        add(NEBULA_SOURCE_PASS, 0, 1, mOverride);
    }
    for (const CoordEdit* pEdit = mCoordEdits; pEdit != nullptr; pEdit = pEdit->mNext) {
        // The first edit of a coordinate is the one that counts (findCoord): later ones in the chain are older.
        bool shadowed = false;
        for (const CoordEdit* pOther = mCoordEdits; pOther != pEdit && !shadowed; pOther = pOther->mNext) {
            shadowed = pOther->mCoord == pEdit->mCoord;
        }
        if (!shadowed) {
            add(NEBULA_SOURCE_COORD, pEdit->mCoord, 3, pEdit->mRows[0]);
        }
    }
    for (u32 c = 0; ofView != 0 && c < pMaterial->mSources.getSlotCount(); c++) {
        const CoordMatrix* pMatrix = viewMatrix(pMaterial, c);
        bool edited = false;
        for (const CoordEdit* pEdit = mCoordEdits; pEdit != nullptr && !edited; pEdit = pEdit->mNext) {
            edited = pEdit->mCoord == c;
        }
        if (pMatrix != nullptr && !edited) {
            Mtx44 effect;
            Mtx made;
            ModelSys::mViewEffect(pMatrix->getCamera(), effect);
            pMatrix->makeWith(effect, made);
            add(NEBULA_SOURCE_COORD, c, 3, made[0]);
        }
    }
    *pCount = n;
    return n != 0 ? pOut : nullptr;
}

// A form's constants (FRAME-MODEL 2.11): its block registered once from CBLK and CROW; the material's instance, the ambient
// pair in effect and the draw's own values ride on the record.
u32 MaterialDraw::constantsOf(s32 formIndex, const NebulaModelFormEntry& rForm) {
    Material* pMaterial = getMaterial();
    Material::FormState* pState = pMaterial->formState(formIndex);
    ModelData* pData = pMaterial->mData;
    if (!pState->mAnalysed) {
        analyseForm(pState, rForm, pData);
    }
    if (pMaterial->mFollowsView) {
        // The effect matrices these maps hold are the game's to change at any time.
        pMaterial->calc();
    }
    const u32 rowCount = rForm.vertex_row_count + rForm.pixel_row_count;
    if (pState->mFormSlot == NEBULA_NONE32) {
        // CBLK's rows; a row the cook only names takes the material's value as it stands (an instance's values go over
        // it), the ambient pair's rows stay zero (the list's pair goes over them).
        f32 (*pRows)[4] = static_cast< f32 (*)[4] >(Frame::arena(rowCount * 16 + 16, 16));
        NebulaModelRowSource* pSources = Frame::alloc< NebulaModelRowSource >(rowCount + 1);
        const NebulaModelView& rView = pData->mView;
        const f32 (*pBlocks)[4] = reinterpret_cast< const f32 (*)[4] >(pData->at(rView.blocks_at));
        for (u32 k = 0; k < rowCount; k++) {
            const u32 at = k < rForm.vertex_row_count ? rForm.first_vertex_row + k : rForm.first_pixel_row + (k - rForm.vertex_row_count);
            pSources[k] = pData->entry< NebulaModelRowSource >(rView.sources_at, rView.source_stride, at);
            if ((pSources[k].flags & NEBULA_SOURCE_AT_LOAD) != 0) {
                memcpy(pRows[k], pBlocks[at], sizeof(pRows[k]));
            } else {
                // The material's sources as they stand; the ambient pair has none, a billboard's coordinate that reads the
                // eye is its matrix as it is (the picture's view turns it, R3.7).
                f32 value[3][4];
                u32 rows = 0;
                pMaterial->fillSource(pSources[k].source, pSources[k].index, value, &rows);
                if (pSources[k].part < rows) {
                    memcpy(pRows[k], value[pSources[k].part], sizeof(pRows[k]));
                } else {
                    pRows[k][0] = pRows[k][1] = pRows[k][2] = pRows[k][3] = 0.0f;
                }
            }
            if ((pSources[k].flags & NEBULA_SOURCE_EYE_ON_BILLBOARD) != 0) {
                pState->mEyeRows = true;
                const MaterialCoord* pCoord = pMaterial->mSources.findCoord(pSources[k].index);
                if (pCoord != nullptr && pCoord->readsPosition()) {
                    pSources[k].flags |= NEBULA_SOURCE_EYE_POSITION;
                }
            }
        }
        const NebulaHostServices* pHost = nebula_host();
        pState->mFormSlot = pHost->material_form_register(pHost->user, pRows, pSources, rForm.vertex_row_count, rForm.pixel_row_count);
    }
    const u32 instance = pMaterial->instanceOf();
    const u32 ambient = pState->mReadsAmbient ? Frame::currentAmbient() : NEBULA_NONE32;
    // The camera whose view each picture takes for the record: a billboard's eye rows, an anchored fog's range.
    const u32 camera = pState->mEyeRows || (mEdits & Edit_FogAnchor) != 0 ? ModelSys::currentCamera() : NEBULA_NONE32;
    const bool own = mEdits != 0 || mHasOverride || viewMatrices(pMaterial) != 0;
    // Draws of one form in a frame with nothing of their own share one record.
    if (!own && pState->mNewList == Frame::listId() && pState->mNewInstance == instance && pState->mNewAmbient == ambient &&
        pState->mNewCamera == camera) {
        return pState->mNewIndex;
    }
    u32 sourceCount = 0;
    const NebulaFrameSource* pSources = own ? ownSources(&sourceCount) : nullptr;
    const u32 index = Frame::addMaterialConstants(pState->mFormSlot, rForm.vertex_row_count, rForm.pixel_row_count, pState->mCoordRows,
                                                  pState->mCoordRowCount, instance, ambient, pSources, sourceCount, camera);
    if (!own) {
        pState->mNewList = Frame::listId();
        pState->mNewIndex = index;
        pState->mNewInstance = instance;
        pState->mNewAmbient = ambient;
        pState->mNewCamera = camera;
    }
    return index;
}

u32 MaterialDraw::tableOf(s32 formIndex, const NebulaModelFormEntry& rForm) {
    Material* pMaterial = getMaterial();
    Material::FormState* pState = pMaterial->formState(formIndex);
    ModelData* pData = pMaterial->mData;
    const Material::TextureSwap* const pOwnSwap = pMaterial->mSwap;
    if (mImageEdits == nullptr && pOwnSwap == nullptr && pState->mTable != NEBULA_NONE32 && pState->mTableStamp == pMaterial->mSources.getTextureStamp() &&
        pState->mTableDataStamp == pData->getTextureStamp()) {
        return pState->mTable;
    }
    // A draw that swaps one map's image (PlayerModel, overrideCoordinate): the form keeps that swap's table, its list
    // built and registered once.
    const ImageEdit* pSwap = pOwnSwap == nullptr && mImageEdits != nullptr && mImageEdits->mNext == nullptr ? mImageEdits : nullptr;
    if (pSwap != nullptr) {
        const u32 kept = pState->mSwaps.find(pSwap->mMap, pSwap->mTexture, mCoordinateTexture, pMaterial->mSources.getTextureStamp(),
                                             pData->getTextureStamp());
        if (kept != SwapTables::cNone) {
            return kept;
        }
    }

    NebulaFrameTexture* list = rForm.texture_count != 0 ? Frame::alloc< NebulaFrameTexture >(rForm.texture_count) : nullptr;
    const u8* pNumbers = pData->getFormMaps(rForm.first_texture);
    for (u32 i = 0; i < rForm.texture_count; i++) {
        const u32 map = pNumbers[i];
        NebulaFrameTexture& rOut = list[i];
        memset(&rOut, 0, sizeof(rOut));
        const u32 number = pMaterial->getTextureIndex(map);
        if (number != NEBULA_NONE32) {
            rOut.texture = pData->getTextureId(number);
            setFrameSampler(rOut, pData->getTexture(number)->mSampler);
        }
        if (pOwnSwap != nullptr && map < 8 && pOwnSwap->mTexture[map] != nullptr && number == pOwnSwap->mFileIndex[map]) {
            rOut.texture = pOwnSwap->mTexture[map]->frameTexture().texture;  // with the material's own sampler
        }
        const ImageEdit* pImage = findImage(map);
        if (pImage != nullptr) {
            rOut.texture = pImage->mTexture;
            if (map == 0 && mCoordinateTexture) {
                memset(&rOut, 0, sizeof(rOut));
                rOut.texture = pImage->mTexture;
                rOut.wrap_s = 1;
                rOut.wrap_t = 1;
                rOut.min_linear = 1;
                rOut.mag_linear = 1;
            }
        }
    }
    const u32 table = Frame::textureTable(list, rForm.texture_count);
    if (pOwnSwap != nullptr) {
        // Built each draw: the texture's number is the renderer's, which may change.
        pState->mTable = NEBULA_NONE32;
    } else if (mImageEdits == nullptr) {
        pState->mTable = table;
        pState->mTableStamp = pMaterial->mSources.getTextureStamp();
        pState->mTableDataStamp = pData->getTextureStamp();
    } else if (pSwap != nullptr) {
        pState->mSwaps.keep(pSwap->mMap, pSwap->mTexture, mCoordinateTexture, pMaterial->mSources.getTextureStamp(),
                            pData->getTextureStamp(), table);
    }
    return table;
}

void meshLayoutInput(NebulaPipelineDesc* pDesc, NebulaLayoutInput* pInputs, u16 semantic, const NebulaModelMesh& rMesh) {
    {
        NebulaLayoutInput& rInput = pInputs[pDesc->input_count++];
        rInput.semantic = semantic;
        const auto place = [&rInput](u8 stream, u8 format, u32 offset, u32 stride) {
            rInput.stream = stream;
            rInput.format = format;
            rInput.offset = offset;
            rInput.stride = stride;
        };
        const auto further = [&rMesh, &place](u8 format, u32 offset) {
            place(3, format, offset, rMesh.further_stride);
        };
        const NebulaModelMeshCoord* pCoords = nebula_mesh_coords(&rMesh);
        u32 coords = 0;
        for (u32 n = 1; n < rMesh.coord_count; n++) {
            if (pCoords[n].stream != NEBULA_MESH_NO_COORD) {
                coords++;
            }
        }
        const u32 afterCoords = static_cast< u32 >(coords * 8);
        const u32 afterColor = static_cast< u32 >(afterCoords + ((rMesh.attributes & NEBULA_MESH_COLOR1) != 0 ? 4 : 0));
        switch (semantic) {
        case NEBULA_INPUT_NORMAL:
            if ((rMesh.attributes & NEBULA_MESH_NORMAL) != 0) {
                place(1, 0, 0, 24);
                return;
            }
            break;
        case NEBULA_INPUT_COLOR0:
            if ((rMesh.attributes & NEBULA_MESH_COLOR0) != 0) {
                place(1, 2, 12, 24);
                return;
            }
            break;
        case NEBULA_INPUT_COLOR1:
            if ((rMesh.attributes & NEBULA_MESH_COLOR1) != 0) {
                further(2, afterCoords);
                return;
            }
            break;
        case NEBULA_INPUT_TANGENT:
            if ((rMesh.attributes & NEBULA_MESH_TANGENTS) != 0) {
                further(0, afterColor);
                return;
            }
            break;
        case NEBULA_INPUT_BINORMAL:
            if ((rMesh.attributes & NEBULA_MESH_TANGENTS) != 0) {
                further(0, static_cast< u32 >(afterColor + 12));
                return;
            }
            break;
        default: {
            const u32 number = semantic - NEBULA_INPUT_COORD0;
            if (number < rMesh.coord_count && pCoords[number].stream != NEBULA_MESH_NO_COORD) {
                const NebulaModelMeshCoord& rCoord = pCoords[number];
                if (rCoord.stream == 1) {
                    place(1, 1, rCoord.offset, 24);
                } else {
                    further(1, rCoord.offset);
                }
                return;
            }
            break;
        }
        }
        // What the mesh has none of reads zero.
        place(NEBULA_STREAM_ZERO,
              semantic >= NEBULA_INPUT_COORD0                                    ? 1
              : semantic == NEBULA_INPUT_COLOR0 || semantic == NEBULA_INPUT_COLOR1 ? 2
                                                                                 : 0,
              0, 0);
    }
}

// Exact for meshes with up to six coordinates (attributes 5 bits, stride 11 bits, a byte a coordinate: its stream 1,
// 3 or none and its place among stream 3's in eights); a 64-bit hash of them past that.
u64 meshLayoutKey(const NebulaModelMesh& rMesh) {
    const NebulaModelMeshCoord* pCoords = nebula_mesh_coords(&rMesh);
    u64 key = static_cast< u64 >(rMesh.attributes & 0x1F) | static_cast< u64 >(rMesh.further_stride & 0x7FF) << 5;
    if (rMesh.coord_count <= 6) {
        for (u32 n = 0; n < rMesh.coord_count; n++) {
            const u64 code = pCoords[n].stream == NEBULA_MESH_NO_COORD ? 0 : pCoords[n].stream == 1 ? 1 : 2 + pCoords[n].offset / 8;
            key |= code << (16 + n * 8);
        }
        return key;
    }
    key = (key ^ rMesh.coord_count) * 0x100000001B3ull | 1ull << 63;
    for (u32 n = 0; n < rMesh.coord_count; n++) {
        key = (key ^ pCoords[n].stream ^ static_cast< u64 >(pCoords[n].offset) << 8) * 0x100000001B3ull;
    }
    return key | 1ull << 63;
}

u32 MaterialDraw::pipelineOf(s32 formIndex, const NebulaModelFormEntry& rForm, const Mesh* pMesh) {
    Material* pMaterial = getMaterial();
    Material::FormState* pState = pMaterial->formState(formIndex);
    const u32 state = Frame::finishState(getState());
    const u64 layout = meshLayoutKey(*pMesh->mFile);
    if (pState->mPipeline != NEBULA_NONE32 && pState->mPipelineState == state && pState->mPipelineLayout == layout) {
        return pState->mPipeline;
    }
    NebulaPipelineDesc desc;
    memset(&desc, 0, sizeof(desc));
    desc.vertex = rForm.vertex;
    desc.pixel = rForm.pixel;
    desc.state = state;
    const u8* pInputs = pMaterial->mData->getFormInputs(rForm.first_input);
    u16 programCoord = 0;
    NebulaLayoutInput* pRoom = Frame::layoutRoom(Frame::cLayoutRoomBuild, rForm.input_count);
    for (u32 i = 0; i < rForm.input_count; i++) {
        meshLayoutInput(&desc, pRoom, pInputs[i], *pMesh->mFile);
        if (pInputs[i] >= NEBULA_INPUT_COORD0) {
            pRoom[desc.input_count - 1].semantic = static_cast< u16 >(NEBULA_INPUT_COORD0 + programCoord++);
        }
    }
    pState->mPipeline = Frame::registerPipeline(desc, pRoom);
    pState->mPipelineState = state;
    pState->mPipelineLayout = layout;
    return pState->mPipeline;
}

void MaterialDraw::bind(TypedDraw& rDraw) {
    Material* pMaterial = getMaterial();
    if (mForm < 0 || mFormLit != Frame::pixelLit()) {
        mFormLit = Frame::pixelLit();
        mForm = resolveForm();
        if (mForm < 0) {
            Frame::notDrawn(pMaterial->mData, pMaterial->mIndex, mKey.mReplace, mKey.mPass);
            return;
        }
    }
    const NebulaModelFormEntry& rForm = *pMaterial->getForm(mForm);
    rDraw.setForm(rForm.vertex, rForm.pixel, pMaterial->mData->getFormInputs(rForm.first_input), rForm.input_count,
                  constantsOf(mForm, rForm), tableOf(mForm, rForm), getState());
    rDraw.setSource(pMaterial->mSourceHash);
}

// G10.15: a far model's item flags, its near share with them (NEBULA_ITEM_FAR_NEAR_SHIFT).
static u32 farFlags(const Model* pModel) {
    if (!pModel->checkFlag(ModelFlag_Far)) {
        return 0u;
    }
    return static_cast< u32 >(NEBULA_ITEM_FAR) | static_cast< u32 >(pModel->mFarNear) << NEBULA_ITEM_FAR_NEAR_SHIFT;
}

void MaterialDraw::draw(Model* pModel, Mesh* pMesh) {
    Material* pMaterial = getMaterial();
    if (mFlat) {
        drawFlat(pModel, pMesh);
        return;
    }
    if (mForm < 0 || mFormLit != Frame::pixelLit()) {
        mFormLit = Frame::pixelLit();
        mForm = resolveForm();
        if (mForm < 0) {
            Frame::notDrawn(pMaterial->mData, pMaterial->mIndex, mKey.mReplace, mKey.mPass);
            return;
        }
    }
    const NebulaModelFormEntry& rForm = *pMaterial->getForm(mForm);
    NebulaFrameItem& rItem = Frame::addItem();
    rItem.mesh = pMesh->mGpuMesh;
    rItem.pipeline = pipelineOf(mForm, rForm, pMesh);
    rItem.constants = constantsOf(mForm, rForm);
    rItem.textures = tableOf(mForm, rForm);
    rItem.block = pModel->block(pMaterial);
    rItem.slot = pModel->getSlot();
    // The life, then the steps whose constants must not blend (MarioShadowProjmapMtxSetter): the pose pairs through the life alone.
    rItem.generation = pModel->mMotionEpoch * 4099u + pModel->mItemJumps;
    rItem.part = pMesh->mIndex;
    rItem.source_hash = pMaterial->mSourceHash;
    rItem.matrix = pMesh->mFile->single_matrix != NEBULA_MODEL_NONE ? pMesh->mFile->single_matrix : 0;
    rItem.view = Frame::viewId();
    rItem.light_set = Frame::currentLightSet(rItem.block);
    rItem.flags = static_cast< u32 >(mKey.mReplace != 0 || mKey.mPass != 0 ? NEBULA_ITEM_PLAIN_MESH : 0) |
                  (mFade < NEBULA_ITEM_FADE_STEPS ? LookChoices::fadeFlags(mFade) : farFlags(pModel));
    rItem.line_width = 0.0f;
    rItem.point_size = 0.0f;
}

void MaterialDraw::drawUnder(TypedDraw& rDraw, Mesh* pMesh) {
    Material* pMaterial = getMaterial();
    if (mForm < 0 || mFormLit != Frame::pixelLit()) {
        mFormLit = Frame::pixelLit();
        mForm = resolveForm();
        if (mForm < 0) {
            Frame::notDrawn(pMaterial->mData, pMaterial->mIndex, mKey.mReplace, mKey.mPass);
            return;
        }
    }
    const NebulaModelFormEntry& rForm = *pMaterial->getForm(mForm);
    const u32 block = rDraw.currentBlock();
    NebulaFrameItem& rItem = Frame::addItem();
    rItem.mesh = pMesh->mGpuMesh;
    rItem.pipeline = pipelineOf(mForm, rForm, pMesh);
    rItem.constants = constantsOf(mForm, rForm);
    rItem.textures = tableOf(mForm, rForm);
    rItem.block = block;
    rItem.slot = Frame::objectSlot();
    rItem.generation = Frame::objectGeneration();
    rItem.part = Frame::nextPart();
    rItem.source_hash = pMaterial->mSourceHash;
    rItem.matrix = 0;
    rItem.view = Frame::viewId();
    rItem.light_set = Frame::currentLightSet(rItem.block);
    rItem.flags = NEBULA_ITEM_PLAIN_MESH | NEBULA_ITEM_ONE_MATRIX;
    rItem.line_width = 0.0f;
    rItem.point_size = 0.0f;
}

void MaterialDraw::drawFlat(Model* pModel, Mesh* pMesh) {
    NebulaFrameItem& rItem = Frame::addItem();
    rItem.mesh = pMesh->mGpuMesh;
    rItem.pipeline = Frame::sitePipeline(mFlatShader, Frame::finishState(getState()), pMesh->mFile);
    // FLAT_COLOR's one row, or a site shader's two (setSiteShader).
    const u32 rowCount = mFlatShader == NEBULA_SHADER_FLAT_COLOR ? 1u : 2u;
    f32 (*pRows)[4] = static_cast< f32 (*)[4] >(Frame::arena(16u * rowCount, 16));
    memcpy(pRows[0], mFlatColor, sizeof(mFlatColor));
    if (rowCount > 1u) {
        memcpy(pRows[1], mFlatShape, sizeof(mFlatShape));
    }
    rItem.constants = Frame::addConstants(NEBULA_NONE32, 0, rowCount, pRows, nullptr, 0);
    rItem.textures = 0;
    rItem.block = pModel->block(getMaterial());
    rItem.slot = pModel->getSlot();
    rItem.generation = pModel->mMotionEpoch * 4099u + pModel->mItemJumps;
    rItem.part = pMesh->mIndex;
    rItem.source_hash = getMaterial()->mSourceHash;
    rItem.matrix = pMesh->mFile->single_matrix != NEBULA_MODEL_NONE ? pMesh->mFile->single_matrix : 0;
    rItem.view = Frame::viewId();
    rItem.light_set = Frame::currentLightSet(rItem.block);
    rItem.flags = NEBULA_ITEM_PLAIN_MESH | farFlags(pModel);
    rItem.line_width = 0.0f;
    rItem.point_size = 0.0f;
}
