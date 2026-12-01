#include "Game/Animation/BpkPlayer.hpp"
#include "Game/System/ResourceHolder.hpp"
#include "Game/Render/Model.hpp"
#include "Game/Render/Material.hpp"
#include "Game/Render/ModelData.hpp"

BpkPlayer::BpkPlayer(const ResourceHolder* pResourceHolder, ModelData* pModelData)
    : MaterialAnmPlayerBase(pResourceHolder->mBpkResTable, pModelData) {
}

void BpkPlayer::apply(Clip* pClip, Model* pModel) {
    const u32 num = pClip->getEntryCount();
    for (u32 i = 0; i < num; i++) {
        if (pClip->hasMaterial(i)) {
            f32 color[4];
            pClip->getColor(i, color);
            pModel->ownMaterial(pClip->getMaterial(i))->mSources.setMaterialColor(0, color);
        }
    }
}
