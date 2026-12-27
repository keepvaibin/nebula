#include "Game/NPC/MiiFaceIconHolder.hpp"
#include "Game/Util/Array.hpp"
#include "Game/LiveActor/Nerve.hpp"
#include "Game/NPC/MiiFaceIcon.hpp"
#include "Game/NameObj/NameObjAdaptor.hpp"
#include "Game/Scene/SceneFunction.hpp"
#include "Game/Scene/SceneObjHolder.hpp"
#include "Game/Util/ObjUtil.hpp"
#include "Game/System/LumaCore.hpp"
#include "Game/System/NebulaHost.hpp"

MiiFaceIconHolder::MiiFaceIconHolder(u32 iconNum, const char* pName)
    : NameObj(pName), mIconNumMax(iconNum), mIconNum(0), mIcon(new MiiFaceIcon*[iconNum]) {
    lumacore::setClass(this, lumacore::kClassId< MiiFaceIconHolder >);
    MR::connectToScene(MR::createDrawAdaptor("Miiアイコン生成", MR::Functor(this, &MiiFaceIconHolder::drawIcons)), MR::MovementType_None,
                       MR::CalcAnimType_None, MR::DrawBufferType_None, MR::DrawType_MiiFaceIcon);
}

namespace {
    u32 sDevice = 0;  // the graphics device the icons are on (NEBULA_OPTION_DEVICES_REMADE)
}  // namespace

// Every icon asked for since the last draw, in the frame it was asked for; every one drawn before when its picture went
// with the graphics device.
void MiiFaceIconHolder::drawIcons() {
    const u32 device = NebulaHost::option(NEBULA_OPTION_DEVICES_REMADE);
    const bool gone = device != sDevice;
    sDevice = device;
    for (u32 i = 0; i < mIconNum; i++) {
        if (gone && mIcon[i]->mIsCreated) {
            mIcon[i]->mIsCreated = false;
            mIcon[i]->mIsRequestMakeIcon = true;
        }
        if (mIcon[i]->mIsRequestMakeIcon) {
            mIcon[i]->drawIcon();
        }
    }
}

void MiiFaceIconHolder::registerIcon(MiiFaceIcon* pIcon) {
    if (mIconNum == mIconNumMax) {
        mIcon = MR::growArray(mIcon, static_cast< s32 >(mIconNumMax));
        mIconNumMax *= 2;
    }

    mIcon[mIconNum++] = pIcon;
}

namespace MR {
    MiiFaceIconHolder* getMiiFaceIconHolder() {
        return MR::getSceneObj< MiiFaceIconHolder >(SceneObj_MiiFaceIconHolder);
    }

    void registerMiiFaceIcon(MiiFaceIcon* pIcon) {
        MR::createSceneObj(SceneObj_MiiFaceIconHolder);
        getMiiFaceIconHolder()->registerIcon(pIcon);
    }
};  // namespace MR
