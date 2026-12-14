#include "Game/Screen/AssistMarks.hpp"
#include "Game/Screen/IconShapes.hpp"
#include "Game/System/PlayOptions.hpp"
#include "Game/Ui/Font.hpp"
#include "Game/Ui/Picture.hpp"
#include "Game/Util/LayoutUtil.hpp"
#include <cstring>

namespace {
    const s32 cComets = 5;
    const s32 cPointerMark = cComets;
    const f32 cCometShare = 0.8f;    // of the comet's picture
    const f32 cPointerShare = 1.5f;  // of the star's
    const f32 cPointerScale = 1.25f;

    struct Mark {
        f32 mRows[Ui::IconInk::cMaxRows][4];
        Ui::Icon mIcon;
        Ui::Glyph mGlyph;
        bool mMade;
    };
    Mark sMarks[cComets + 1];

    const Ui::Glyph* markOf(s32 index) {
        Mark& rMark = sMarks[index];
        if (!rMark.mMade) {
            Ui::IconInk ink(IconShapes::cMarkSize, IconShapes::cMarkSize);
            if (index == cPointerMark) {
                IconShapes::pointer(ink);
            } else {
                IconShapes::comet(ink, index);
            }
            rMark.mIcon = ink.icon();
            memcpy(rMark.mRows, ink.icon().pRows, rMark.mIcon.rowNum * sizeof(rMark.mRows[0]));
            rMark.mIcon.pRows = rMark.mRows;
            rMark.mGlyph.pIcon = &rMark.mIcon;
            rMark.mMade = true;
        }
        return &rMark.mGlyph;
    }

    Ui::Picture* pictureOf(LayoutActor* pActor, const char* pName) {
        Ui::Pane* const pPane = MR::getPane(pActor, pName);
        return pPane != nullptr ? Ui::PaneCast< Ui::Picture >(pPane) : nullptr;
    }

    void put(Ui::Picture* pPicture, const Ui::Glyph* pMark, f32 share) {
        if (pPicture != nullptr) {
            pPicture->mpMark = pMark;
            pPicture->mMarkShare = share;
        }
    }
}  // namespace

void AssistMarks::comet(LayoutActor* pIcon, s32 cometId) {
    const bool shown = PlayOptionsOf::now().mCometBadges && cometId >= 0 && cometId < cComets;
    put(pictureOf(pIcon, "PicIconComet"), shown ? markOf(cometId) : nullptr, cCometShare);
}

void AssistMarks::pointer(LayoutActor* pPointer) {
    const bool clear = PlayOptionsOf::now().mClearPointer;
    put(pictureOf(pPointer, "PicPointer"), clear ? markOf(cPointerMark) : nullptr, cPointerShare);
    // The hand: its light parts yellow, the dark lines round its fingers as they are.
    if (Ui::Picture* const pHand = pictureOf(pPointer, "PicHand")) {
        const Color8 color = clear ? Color8(0xFF, 0xE0, 0x00, 0xFF) : Color8(0xFF, 0xFF, 0xFF, 0xFF);
        for (u32 i = 0; i < 4; i++) {
            pHand->SetVtxColor(i, color);
        }
    }
    if (Ui::Pane* const pShape = MR::getPane(pPointer, "DPDPointer")) {
        const f32 scale = clear ? cPointerScale : 1.0f;
        pShape->mScale = Vec2f(scale, scale);
    }
}
