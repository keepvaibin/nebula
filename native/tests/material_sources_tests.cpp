// A material's sources (FRAME-MODEL 2.11, R3.2c): every setter that gives a source another value marks the change (the
// stamp moves), a write of the same value and every read mark nothing, and a coordinate matrix's calc reports whether it
// made the matrix again. Every kind of value is written once with another value and once with the same: registers,
// constants, material and ambient colours, the fog, a map's texture, a coordinate and its matrix place, a coordinate
// matrix and each of the matrix's own setters. A setter planted not to mark fails here. On the game's arenas: a
// material's slots and matrices lie in its own arena whichever arena is current when they are made or copied (P-343).
#include "Game/Render/MaterialSources.hpp"
#include "Game/System/NebulaArena.hpp"

#include <cstdio>
#include <cstring>

namespace {
    int sFailures;

    void expect(bool ok, const char* pWhat) {
        if (!ok) {
            printf("FAIL %s\n", pWhat);
            sFailures++;
        }
    }

    bool same4(const f32* pA, const f32* pB) {
        return memcmp(pA, pB, sizeof(f32) * 4) == 0;
    }

    // A colour setter: another value marks and is read back; the same value marks nothing.
    template < typename Set, typename Get >
    void checkColour(MaterialSources& rSources, Set set, Get get, const char* pKind) {
        char what[160];
        const f32 value[4] = {0.25f, -1.0f, 3.0f, 0.5f};
        u32 stamp = rSources.getStamp();
        set(value);
        snprintf(what, sizeof(what), "%s: another value marks the material", pKind);
        expect(rSources.getStamp() != stamp, what);
        snprintf(what, sizeof(what), "%s: the value is read back", pKind);
        expect(same4(get(), value), what);
        stamp = rSources.getStamp();
        set(value);
        snprintf(what, sizeof(what), "%s: the same value marks nothing", pKind);
        expect(rSources.getStamp() == stamp, what);
    }

    // A matrix setter: after a settled calc, another value makes the matrix pending, calcMatrices makes it again and
    // marks the material, and the next calcMatrices reports nothing; the same value leaves it settled.
    template < typename Set >
    void checkMatrixSetter(MaterialSources& rSources, u32 slot, Set set, const char* pKind) {
        char what[160];
        rSources.calcMatrices();
        snprintf(what, sizeof(what), "%s: a settled matrix makes nothing again", pKind);
        expect(!rSources.calcMatrices(), what);
        CoordMatrix* pMatrix = rSources.getCoordMatrix(slot);
        set(*pMatrix);
        snprintf(what, sizeof(what), "%s: another value makes the matrix pending", pKind);
        expect(pMatrix->isPending(), what);
        const u32 stamp = rSources.getStamp();
        snprintf(what, sizeof(what), "%s: calc reports the matrix made again", pKind);
        expect(rSources.calcMatrices(), what);
        snprintf(what, sizeof(what), "%s: and marks the material", pKind);
        expect(rSources.getStamp() != stamp, what);
        snprintf(what, sizeof(what), "%s: the next calc reports nothing", pKind);
        expect(!rSources.calcMatrices() && !pMatrix->isPending(), what);
        set(*pMatrix);
        snprintf(what, sizeof(what), "%s: the same value leaves it settled", pKind);
        expect(!pMatrix->isPending(), what);
    }
}  // namespace

int main() {
    NebulaArena* const pRoot = NebulaArena::create(nullptr);

    // The console's forms convert exactly both ways.
    bool bytesExact = true;
    for (u32 v = 0; v < 256; v++) {
        const NebulaColor8 c = {static_cast< u8 >(v), static_cast< u8 >(255 - v), static_cast< u8 >(v / 2), static_cast< u8 >(v)};
        f32 f[4];
        colorFromBytes(c, f);
        const NebulaColor8 back = colorBytes(f);
        bytesExact = bytesExact && back.r == c.r && back.g == c.g && back.b == c.b && back.a == c.a && f[0] == v / 255.0f;
    }
    expect(bytesExact, "a byte colour's floats give the same bytes back");
    // A register in 255ths rounds to its step and back exactly, over the signed 16 bits the clips and calls once rounded to.
    bool stepsExact = true;
    for (s32 v = -32768; v <= 32767; v++) {
        const f32 f[4] = {v / 255.0f, (-v - 1) / 255.0f, 0.0f, v / 255.0f};
        stepsExact = stepsExact && colorStep(f[0], -32768, 32767) == v && colorStep(f[1], -32768, 32767) == -v - 1 &&
                     colorStep(f[2], -32768, 32767) == 0 && colorStep(f[3], -32768, 32767) == v;
    }
    expect(stepsExact, "a register's floats give the same step back");

    MaterialSources sources;
    sources.growSlots(3);

    for (u32 n = 0; n < MaterialSources::cRegisters; n++) {
        checkColour(sources, [&](const f32* p) { sources.setRegister(n, p); }, [&] { return sources.getRegister(n); }, "register");
    }
    for (u32 n = 0; n < MaterialSources::cConstants; n++) {
        checkColour(sources, [&](const f32* p) { sources.setConstant(n, p); }, [&] { return sources.getConstant(n); }, "constant");
    }
    for (u32 n = 0; n < MaterialSources::cColors; n++) {
        checkColour(sources, [&](const f32* p) { sources.setMaterialColor(n, p); }, [&] { return sources.getMaterialColor(n); },
                    "material colour");
        checkColour(sources, [&](const f32* p) { sources.setAmbientColor(n, p); }, [&] { return sources.getAmbientColor(n); },
                    "ambient colour");
    }

    // The fog: its rows as Material::fillSource reads them, its FogInfo back as it was written (but the alpha, not held).
    {
        FogInfo fog;
        fog.mType = 2;
        fog.mStartZ = 10.0f;
        fog.mEndZ = 900.0f;
        fog.mNearZ = 1.0f;
        fog.mFarZ = 5000.0f;
        fog.mColor = {12, 200, 255, 0};
        u32 stamp = sources.getStamp();
        sources.setFog(fog);
        expect(sources.getStamp() != stamp, "fog: another value marks the material");
        const f32 row0[4] = {10.0f, 900.0f, 1.0f, 5000.0f};
        const f32 row1[4] = {12 / 255.0f, 200 / 255.0f, 255 / 255.0f, 2.0f};
        expect(same4(sources.getFogRow(0), row0) && same4(sources.getFogRow(1), row1), "fog: its rows are the fill's");
        const FogInfo back = sources.getFog();
        expect(back.mType == 2 && back.mStartZ == 10.0f && back.mEndZ == 900.0f && back.mNearZ == 1.0f && back.mFarZ == 5000.0f &&
                   back.mColor.r == 12 && back.mColor.g == 200 && back.mColor.b == 255 && sources.getFogType() == 2,
               "fog: read back as written");
        stamp = sources.getStamp();
        sources.setFog(fog);
        expect(sources.getStamp() == stamp, "fog: the same value marks nothing");
        fog.mColor.g = 201;
        sources.setFog(fog);
        expect(sources.getStamp() != stamp, "fog: another colour marks the material");
        stamp = sources.getStamp();
        fog.mType = 4;
        sources.setFog(fog);
        expect(sources.getStamp() != stamp, "fog: another type marks the material");
    }

    // A map's texture: the material and the maps' table.
    {
        u32 stamp = sources.getStamp();
        u32 textures = sources.getTextureStamp();
        sources.setTextureIndex(1, 7);
        expect(sources.getStamp() != stamp && sources.getTextureStamp() != textures && sources.getTextureIndex(1) == 7,
               "map: another texture marks the material and the table");
        stamp = sources.getStamp();
        textures = sources.getTextureStamp();
        sources.setTextureIndex(1, 7);
        expect(sources.getStamp() == stamp && sources.getTextureStamp() == textures, "map: the same texture marks nothing");
        sources.setTextureIndex(5, 3);
        expect(sources.getSlotCount() == 6 && sources.getTextureIndex(5) == 3 && sources.getTextureIndex(4) == NEBULA_NONE32,
               "map: a slot past the others grows them");
    }

    // A coordinate and its matrix place.
    {
        u32 stamp = sources.getStamp();
        const MaterialCoord coord = {NEBULA_COORD_INPUT_UV0 + 1, 2, NEBULA_COORD_IDENTITY};
        sources.setCoord(0, coord);
        expect(sources.getStamp() != stamp && sources.findCoord(0)->mInput == NEBULA_COORD_INPUT_UV0 + 1 &&
                   !sources.findCoord(0)->readsPosition(),
               "coordinate: another value marks the material");
        stamp = sources.getStamp();
        sources.setCoord(0, coord);
        expect(sources.getStamp() == stamp, "coordinate: the same value marks nothing");
        sources.setCoordMatrixPlace(0, 0);
        expect(sources.getStamp() != stamp && sources.findCoord(0)->mMatrix == 0, "matrix place: another place marks the material");
        stamp = sources.getStamp();
        sources.setCoordMatrixPlace(0, 0);
        expect(sources.getStamp() == stamp, "matrix place: the same place marks nothing");
    }

    // A coordinate matrix in a slot, copied from another.
    {
        CoordMatrix source;
        TextureTransform srt = source.getInfo().mSRT;
        srt.mTranslationX = 0.5f;
        source.setSRT(srt);
        u32 stamp = sources.getStamp();
        sources.setCoordMatrix(0, source);
        expect(sources.getStamp() != stamp && sources.getCoordMatrix(0) != nullptr, "coordinate matrix: a new matrix marks the material");
        expect(sources.calcMatrices(), "coordinate matrix: made at the next calc");
        stamp = sources.getStamp();
        source.calc();
        sources.setCoordMatrix(0, source);
        expect(sources.getStamp() == stamp && !sources.calcMatrices(), "coordinate matrix: the same matrix marks nothing");
        CoordMatrix unmade;  // a controller's own matrix (TexMtxCtrl): the same values, never made
        unmade.setInfo(source.getInfo());
        sources.setCoordMatrix(0, unmade);
        expect(sources.getStamp() == stamp && !sources.calcMatrices(), "coordinate matrix: the same values not yet made mark nothing");
        expect(memcmp(sources.getCoordMatrix(0)->getMtx(), source.getMtx(), sizeof(Mtx)) == 0 &&
                   sources.getCoordMatrix(0)->getMtx()[0][3] != 0.0f,
               "coordinate matrix: made from its values (the SRT's translation)");
        srt.mTranslationX = 0.25f;
        source.setSRT(srt);
        sources.setCoordMatrix(0, source);
        expect(sources.getStamp() != stamp, "coordinate matrix: another matrix marks the material");
        expect(sources.calcMatrices() && sources.getCoordMatrix(0)->getMtx()[0][3] != source.getMtx()[0][3],
               "coordinate matrix: another matrix is made at the next calc");
    }

    // Each of a matrix's own setters.
    checkMatrixSetter(sources, 0, [](CoordMatrix& rMatrix) {
        TextureTransform srt = rMatrix.getInfo().mSRT;
        srt.mRotation = 0.75f;
        rMatrix.setSRT(srt);
    }, "matrix SRT");
    checkMatrixSetter(sources, 0, [](CoordMatrix& rMatrix) {
        const Vec center = {0.5f, 0.5f, 0.0f};
        rMatrix.setCenter(center);
    }, "matrix centre");
    checkMatrixSetter(sources, 0, [](CoordMatrix& rMatrix) { rMatrix.setOrder(1); }, "matrix SRT order");
    checkMatrixSetter(sources, 0, [](CoordMatrix& rMatrix) {
        Mtx effect;
        NebulaMtxIdentity(effect);
        effect[0][3] = 2.0f;
        rMatrix.setEffectMtx(effect);
    }, "matrix effect 3x4");
    checkMatrixSetter(sources, 0, [](CoordMatrix& rMatrix) {
        Mtx44 effect;
        NebulaMtx44Identity(effect);
        effect[3][2] = -1.0f;
        rMatrix.setEffectMtx44(effect);
    }, "matrix effect 4x4");
    checkMatrixSetter(sources, 0, [](CoordMatrix& rMatrix) {
        CoordMatrixInfo info = rMatrix.getInfo();
        info.mMode = CoordMatrixMode_Projmap;
        info.mProjection = 0;
        rMatrix.setInfo(info);
    }, "matrix info");
    expect(sources.getCoordMatrix(0)->getMode() == CoordMatrixMode_Projmap && sources.getCoordMatrix(0)->followsView(),
           "matrix info: its mode is read back");

    // Reads mark nothing (P-173).
    {
        const u32 stamp = sources.getStamp();
        const u32 textures = sources.getTextureStamp();
        const MaterialSources& rRead = sources;
        f32 sum = 0.0f;
        for (u32 n = 0; n < MaterialSources::cRegisters; n++) {
            sum += rRead.getRegister(n)[0] + rRead.getConstant(n)[0];
        }
        sum += rRead.getMaterialColor(0)[0] + rRead.getAmbientColor(1)[0] + rRead.getFogRow(0)[0] + rRead.getFog().mStartZ;
        sum += static_cast< f32 >(rRead.getTextureIndex(1) + rRead.findCoord(0)->mMatrix + rRead.getFogType());
        sum += rRead.getCoordMatrix(0)->getMtx()[0][0] + rRead.getCoordMatrix(0)->getInfo().mSRT.mRotation;
        (void)sum;
        expect(sources.getStamp() == stamp && sources.getTextureStamp() == textures, "reads mark nothing");
    }

    // A model's own copy (Model::ownMaterial): the same values, its own matrices.
    {
        MaterialSources own(sources);
        expect(same4(own.getRegister(2), sources.getRegister(2)) && own.getTextureIndex(1) == 7 &&
                   own.getCoordMatrix(0) != sources.getCoordMatrix(0) &&
                   memcmp(own.getCoordMatrix(0)->getMtx(), sources.getCoordMatrix(0)->getMtx(), sizeof(Mtx)) == 0,
               "a copy holds the same values and its own matrices");
        const u32 stamp = sources.getStamp();
        const f32 value[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        own.setConstant(1, value);
        expect(sources.getStamp() == stamp && !same4(sources.getConstant(1), value), "a copy's write marks the copy only");
    }

    // P-343: a material made in a scene's arena grows its slots, makes a matrix and is copied while the arena that lasts
    // the game is current (as at a draw or a step): all of it lies in the scene's arena, so it goes with the scene.
    {
        NebulaArena* const pScene = NebulaArena::create(pRoot);
        NebulaArena* const pLasting = NebulaArena::create(pRoot);
        MaterialSources* const pMade = new (pScene, 0) MaterialSources();
        pLasting->makeCurrent();
        pMade->growSlots(2);
        CoordMatrix matrix;
        pMade->setCoordMatrix(5, matrix);
        expect(NebulaArena::findFromRoot(const_cast< MaterialCoord* >(pMade->findCoord(5))) == pScene,
               "slots grown while another arena is current lie in the material's arena");
        expect(NebulaArena::findFromRoot(pMade->getCoordMatrix(5)) == pScene, "a matrix made then lies in the material's arena");
        MaterialSources* const pCopy = new (pScene, 0) MaterialSources(*pMade);
        expect(NebulaArena::findFromRoot(const_cast< MaterialCoord* >(pCopy->findCoord(5))) == pScene &&
                   NebulaArena::findFromRoot(pCopy->getCoordMatrix(5)) == pScene,
               "a copy's slots and matrices lie in its arena too");
        pRoot->makeCurrent();
    }

    if (sFailures == 0) {
        printf("material sources: all passed\n");
    }
    return sFailures == 0 ? 0 : 1;
}
