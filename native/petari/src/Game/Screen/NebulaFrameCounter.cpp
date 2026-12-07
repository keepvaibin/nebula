#include "Game/Screen/NebulaFrameCounter.hpp"
#include "Game/System/NebulaHost.hpp"
#include "Game/Ui/Font.hpp"
#include "Game/Ui/Rect.hpp"
#include "Game/Ui/UiCommon.hpp"
#include "Game/Ui/WideTextWriter.hpp"
#include "Game/Util/DrawUtil.hpp"
#include "Game/Util/ScreenUtil.hpp"
#include "Game/Util/SystemUtil.hpp"
#include "Game/Util/TextRuns.hpp"
#include <nebula_game_api.h>

namespace {
    const f32 cSize = 18.0f;    // a line, in the screen's units (the screen is 456 lines high at 16:9)
    const f32 cMargin = 10.0f;  // from the safe area's edges
    const f32 cShadow = 1.5f;
}  // namespace

namespace NebulaFrameCounter {
    void draw() {
        const u32 shown = NebulaHost::option(NEBULA_OPTION_SHOW_FPS);
        if (shown == 0u) {
            return;
        }
        Ui::Font* const pFont = MR::getFontOnCurrentLanguage();
        if (pFont == nullptr) {
            return;
        }
        char32_t codes[32];
        const u32 length = format(codes, 32u, NebulaHost::option(NEBULA_OPTION_PRESENT_RATE), shown >= 2u);
        PlainRuns plain;
        const TextRuns text = plain.view(codes, length);
        const f32 width = static_cast< f32 >(MR::getScreenWidth());
        const f32 height = static_cast< f32 >(MR::getScreenHeight());
        f32 top;
        f32 right;
        safeInsets(NebulaHost::option(NEBULA_OPTION_SAFE_TOP_RIGHT), width, height, &top, &right);

        MR::setupScreen2D();
        Ui::WideTextWriter writer;
        writer.SetFont(*pFont);
        const f32 fontHeight = static_cast< f32 >(pFont->GetHeight());
        writer.SetScale(fontHeight > 0.0f ? cSize / fontHeight : 1.0f);
        writer.SetDrawFlag(Ui::WideTextWriter::VERTICAL_ORIGIN_TOP | Ui::WideTextWriter::HORIZONTAL_ALIGN_RIGHT |
                           Ui::WideTextWriter::HORIZONTAL_ORIGIN_RIGHT);
        const f32 mtx[3][4] = {{1.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f, 0.0f}};
        Ui::detail::SetDrawMtx(mtx);
        const f32 x = width - right - cMargin;
        const f32 y = top + cMargin;
        // The shadow, then the figures over it: readable over a white sky and a black void alike.
        for (u32 pass = 0; pass < 2; pass++) {
            Color8 tint;
            if (pass == 0) {
                tint.set(0, 0, 0, 192);
            } else {
                tint.set(255, 255, 255, 255);
            }
            const f32 offset = pass == 0 ? cShadow : 0.0f;
            writer.SetTextColor(tint);
            writer.Setup();
            writer.SetCursor(x + offset, y + offset);
            (void)writer.PrintRuns(text, TextRunReader::begin(), TextRunReader::end(text));
        }
    }
}  // namespace NebulaFrameCounter
