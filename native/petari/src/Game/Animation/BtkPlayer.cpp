#include "Game/Animation/BtkPlayer.hpp"
#include "Game/System/ResourceHolder.hpp"
#include "Game/Render/Model.hpp"
#include "Game/Render/Material.hpp"
#include "Game/Render/ModelData.hpp"

BtkPlayer::BtkPlayer(const ResourceHolder* pResourceHolder, ModelData* pModelData)
    : MaterialAnmPlayerBase(pResourceHolder->mBtkResTable, pModelData) {
}

void BtkPlayer::apply(Clip* pClip, Model* pModel) {
    const u32 num = pClip->getEntryCount();
    for (u32 no = 0; no < num; no++) {
        const u8 texMtxID = pClip->getSlot(no);
        if (!pClip->hasMaterial(no) || texMtxID == 0xFF) {
            continue;
        }
        Material* pMaterial = pModel->ownMaterial(pClip->getMaterial(no));
        if (pMaterial->getCoordMatrix(texMtxID) == nullptr) {
            pMaterial->setCoordMatrix(texMtxID, CoordMatrix());
        }
        pMaterial->mSources.setCoordMatrixPlace(texMtxID, texMtxID);
        CoordMatrix* pMatrix = pMaterial->getCoordMatrix(texMtxID);
        pMatrix->setOrder(pClip->getCoordMode());
        const f32* pCenter = pClip->getCenter(no);
        const Vec center = {pCenter[0], pCenter[1], pCenter[2]};
        pMatrix->setCenter(center);
        TextureTransform srt;
        pClip->getTextureTransform(no, &srt);
        pMatrix->setSRT(srt);
    }
}
