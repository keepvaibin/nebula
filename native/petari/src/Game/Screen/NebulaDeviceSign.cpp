#include "Game/Screen/NebulaDeviceSign.hpp"
#include "Game/Screen/NebulaFrameCounter.hpp"
#include "Game/System/LumaModLog.hpp"
#include "Game/System/NebulaHost.hpp"
#include "Game/Ui/Font.hpp"
#include "Game/Ui/Rect.hpp"
#include "Game/Ui/UiCommon.hpp"
#include "Game/Ui/WideTextWriter.hpp"
#include "Game/Util/DrawUtil.hpp"
#include "Game/Util/ScreenUtil.hpp"
#include "Game/Util/StringUtil.hpp"
#include "Game/Util/SystemUtil.hpp"
#include "Game/Util/TextRuns.hpp"
#include <nebula_game_api.h>
#include <nebula_module.h>

namespace {
    const f32 cSize = 18.0f;    // a line, in the screen's units (the screen is 456 lines high at 16:9), as the frame counter's
    const f32 cStep = 22.0f;    // from one line to the next
    const f32 cMargin = 10.0f;  // from the safe area's edges
    const u32 cLines = 8;       // a mod holds few devices; the Mods page lists all of them
    const u32 cRoom = 512;      // bytes of a line (a mod's name is cut at 40 characters)

    u32 sTold = 0;  // the lines the last fact told (file scope: the module has no run-time initialisation)
    bool sNoticeTold = false;

    // A line as the host gives it, its code points and its fact: near a page together, so not on the stack (the module
    // has no stack probe: nebula_runtime_win.c). The sign is drawn on the game thread only.
    char sLine[cRoom];
    char32_t sCodes[cRoom];
    char sJson[2u * cRoom + 3u];

    // The text's code points from UTF-8 into pOut (at most `room`); how many. A broken byte ends it.
    u32 codesOf(char32_t* pOut, u32 room, const char* pText) {
        u32 n = 0;
        for (const unsigned char* p = reinterpret_cast< const unsigned char* >(pText); *p != 0 && n < room;) {
            const u32 more = *p < 0x80u ? 0u : (*p & 0xE0u) == 0xC0u ? 1u : (*p & 0xF0u) == 0xE0u ? 2u : (*p & 0xF8u) == 0xF0u ? 3u : 4u;
            if (more == 4u) {
                break;
            }
            u32 code = more == 0u ? *p : *p & (0x3Fu >> more);
            p++;
            for (u32 i = 0; i < more; i++, p++) {
                if ((*p & 0xC0u) != 0x80u) {
                    return n;
                }
                code = code << 6 | (*p & 0x3Fu);
            }
            pOut[n++] = static_cast< char32_t >(code);
        }
        return n;
    }
    // A line, `x` from the left (the text's middle with `centred`) and `y` from the top: a black edge on every side, then
    // the words over it, readable over whatever lies there.
    void drawLine(Ui::Font* pFont, const char* pLine, f32 x, f32 y, const Color8& words, bool centred) {
        Ui::WideTextWriter writer;
        writer.SetFont(*pFont);
        const f32 fontHeight = static_cast< f32 >(pFont->GetHeight());
        writer.SetScale(fontHeight > 0.0f ? cSize / fontHeight : 1.0f);
        writer.SetDrawFlag(centred ? Ui::WideTextWriter::VERTICAL_ORIGIN_TOP | Ui::WideTextWriter::HORIZONTAL_ALIGN_CENTER |
                                         Ui::WideTextWriter::HORIZONTAL_ORIGIN_CENTER
                                   : Ui::WideTextWriter::VERTICAL_ORIGIN_TOP);
        const f32 mtx[3][4] = {{1.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f, 0.0f}};
        Ui::detail::SetDrawMtx(mtx);
        const u32 length = codesOf(sCodes, cRoom, pLine);
        PlainRuns plain;
        const TextRuns text = plain.view(sCodes, length);
        for (s32 pass = 0; pass < 9; pass++) {
            const s32 at = pass < 4 ? pass : pass == 8 ? 4 : pass + 1;  // the middle of the 3 by 3 places last
            Color8 tint;
            if (at == 4) {
                tint = words;
            } else {
                tint.set(0, 0, 0, 255);
            }
            writer.SetTextColor(tint);
            writer.Setup();
            writer.SetCursor(x + static_cast< f32 >(at % 3 - 1) * 1.5f, y + static_cast< f32 >(at / 3 - 1) * 1.5f);
            (void)writer.PrintRuns(text, TextRunReader::begin(), TextRunReader::end(text));
        }
    }
}  // namespace

namespace NebulaDeviceSign {
    void draw() {
        const NebulaHostServices* const host = nebula_host();
        if (host->device_sign(host->user, 0u, sLine, sizeof(sLine)) == 0u) {
            sTold = 0u;
            return;
        }
        Ui::Font* const pFont = MR::getFontOnCurrentLanguage();
        if (pFont == nullptr) {
            return;
        }
        const f32 width = static_cast< f32 >(MR::getScreenWidth());
        const f32 height = static_cast< f32 >(MR::getScreenHeight());
        f32 top;
        f32 left;
        NebulaFrameCounter::safeInsets(NebulaHost::option(NEBULA_OPTION_SAFE_TOP_LEFT), width, height, &top, &left);

        MR::setupScreen2D();
        Color8 gold;
        gold.set(255, 214, 92, 255);
        u32 shown = 0;
        do {
            drawLine(pFont, sLine, left + cMargin, top + cMargin + cStep * static_cast< f32 >(shown), gold, false);
            if (shown >= sTold && luma::modlog::facts()) {
                luma::modlog::jsonString(sJson, sizeof(sJson), sLine);
                luma::modlog::fact("mods.device_sign", sJson);
            }
            shown++;
        } while (shown < cLines && host->device_sign(host->user, shown, sLine, sizeof(sLine)) != 0u);
        sTold = shown;
    }

    void drawNotice() {
        const NebulaHostServices* const host = nebula_host();
        if (host->device_sign(host->user, NEBULA_DEVICE_SIGN_SCREENSHOT, sLine, sizeof(sLine)) == 0u) {
            sNoticeTold = false;
            return;
        }
        Ui::Font* const pFont = MR::getFontOnCurrentLanguage();
        if (pFont == nullptr) {
            return;
        }
        const f32 width = static_cast< f32 >(MR::getScreenWidth());
        const f32 height = static_cast< f32 >(MR::getScreenHeight());
        f32 top;
        f32 left;
        NebulaFrameCounter::safeInsets(NebulaHost::option(NEBULA_OPTION_SAFE_TOP_LEFT), width, height, &top, &left);

        MR::setupScreen2D();
        Color8 white;
        white.set(255, 255, 255, 255);
        drawLine(pFont, sLine, width * 0.5f, top + cMargin, white, true);
        if (!sNoticeTold && luma::modlog::facts()) {
            luma::modlog::jsonString(sJson, sizeof(sJson), sLine);
            luma::modlog::fact("screenshot.notice", sJson);
        }
        sNoticeTold = true;
    }
}  // namespace NebulaDeviceSign
