#include "Game/Screen/NebulaModPanels.hpp"
#include <nebula_module.h>

#include "Game/Screen/LayoutActor.hpp"
#include "Game/Screen/LayoutManager.hpp"
#include "Game/Screen/NebulaHomeMenu.hpp"
#include "Game/Screen/NebulaPanelFit.hpp"
#include "Game/Screen/NebulaPanelKeys.hpp"
#include "Game/Screen/NebulaPaneKit.hpp"
#include "Game/Screen/NebulaSettingsMenu.hpp"
#include "Game/Screen/NebulaUi.hpp"
#include "Game/System/Arenas.hpp"
#include "Game/System/LumaLoader.hpp"
#include "Game/System/LumaModLog.hpp"
#include "Game/System/LumaUi.hpp"
#include "Game/System/NebulaHost.hpp"
#include "Game/System/NebulaArena.hpp"
#include "Game/System/NebulaFrameClock.hpp"
#include <Game/Ui/Layout.hpp>
#include <cstring>
#include <luma_ui.h>
#include <nebula_format.h>

using namespace NebulaUi;

// The mods' corner panels (ui 1.4). What each panel shows is the service's (luma::ui::panels); this screen only lays it
// out and draws it, so a scene change loses nothing: the next scene's screen shows the same panels.

namespace {
    // Screen units (NebulaUi::readScreen): text sizes, the frame's padding, the space a row takes, the margins from the
    // screen's edges (the bottom ones above the game's bottom row of HUD, as the mod log's notice), the gap between
    // stacked panels, and the one width every panel has, whatever its rows say (cWidestShare of a narrow screen's width at
    // the most): fitted to its rows a card grew and shrank as a text changed.
    const f32 cTitleSize = 17.0f;
    const f32 cRowSize = 15.0f;
    const f32 cPadX = 14.0f;
    const f32 cPadY = 10.0f;
    const f32 cTitleHeight = 26.0f;
    const f32 cRowHeight = 22.0f;
    const f32 cSeparatorHeight = 9.0f;
    const f32 cEdge = 18.0f;
    const f32 cBottom = 88.0f;
    const f32 cStackGap = 10.0f;
    const f32 cWidth = 285.0f;
    const f32 cWidestShare = 0.32f;
    const f32 cColumnGap = 14.0f;     // between a row's left and right texts
    const f32 cBarLeast = 70.0f;      // a bar's shortest track
    const f32 cBarHeight = 7.0f;
    const f32 cKeyHeight = 18.0f;     // a keycap's height
    const f32 cCapSize = 12.0f;       // its letters
    const f32 cCapPad = 6.0f;
    const f32 cCapGap = 4.0f;
    const f32 cShadowOffset = 3.0f;

    constexpr u32 rgba(u32 r, u32 g, u32 b, u32 a) { return r << 24 | g << 16 | b << 8 | a; }
    const u32 cFill = rgba(16, 20, 34, 228);
    const u32 cRing = rgba(86, 104, 150, 220);
    const u32 cShadow = rgba(0, 0, 0, 96);
    const u32 cLabel = rgba(236, 240, 252, 255);
    const u32 cValue = rgba(190, 202, 232, 255);
    const u32 cTitleValue = rgba(255, 213, 74, 255);  // gold
    const u32 cBarFill = rgba(79, 216, 255, 255);     // cyan
    const u32 cTrack = rgba(255, 255, 255, 40);
    const u32 cSeparator = rgba(255, 255, 255, 44);
    const u32 cCapFill = rgba(54, 62, 88, 255);
    const u32 cCapRing = rgba(150, 164, 200, 255);

    const s32 cShown = 6;  // panels drawn at once; more open than that wait for room
    const s32 cRows = LUMA_UI_PANEL_ROWS_MOST;
    const s32 cCaps = 4;   // keycaps a KEYS row shows
    const u32 cLabelRoom = luma::ui::panels::cLabelMost + 1;
    const u32 cValueRoom = luma::ui::panels::cValueMost + 1;
    const u32 cCapRoom = 32;

    // The mouse buttons' keycaps.
    const char* const cMouseNames[][2] = {{"left", "LMB"}, {"right", "RMB"}, {"middle", "MMB"}, {"x1", "M4"}, {"x2", "M5"}, {"wheel", "WHEEL"}};

    f32 widthOf(TextBox* pText) {
        f32 width;
        f32 height;
        measure(pText, 4000.0f, &width, &height);
        return width;
    }

    // A row text's fit (NebulaPanelFit, MODQA-026): its whole width as filled, the room it was last fitted to, and the
    // width it is drawn at there.
    struct Fit {
        f32 full;
        f32 room;
        f32 drawn;
    };

    // `pText` (at most cLabelRoom units) in pBox, in `room`: whole, narrowed down to cLeastSqueeze, or its longest start
    // that fits so with an ellipsis; nothing at all when not even the ellipsis fits. Only when the room changed.
    void fitText(TextBox* pBox, const char16_t* pText, Fit& rFit, f32 room) {
        if (room == rFit.room) {
            return;
        }
        rFit.room = room;
        setText(pBox, pText);
        NebulaPanelFit::Squeeze squeeze = NebulaPanelFit::squeeze(rFit.full, room);
        f32 width = rFit.full;
        if (squeeze.cut) {
            char16_t cut[cLabelRoom + 1];
            s32 total = 0;
            while (total < static_cast< s32 >(cLabelRoom) - 1 && pText[total] != 0) {
                total++;
            }
            // The first `length` units, no space at their end, and an ellipsis.
            auto shorten = [&](s32 length) {
                s32 i = 0;
                for (; i < length; i++) {
                    cut[i] = pText[i];
                }
                while (i > 0 && cut[i - 1] == u' ') {
                    i--;
                }
                cut[i++] = 0x2026;
                cut[i] = 0;
            };
            s32 fits = 0;
            s32 longest = total - 1;
            while (fits < longest) {
                const s32 length = (fits + longest + 1) / 2;
                shorten(length);
                setText(pBox, cut);
                if (widthOf(pBox) * NebulaPanelFit::cLeastSqueeze <= room) {
                    fits = length;
                } else {
                    longest = length - 1;
                }
            }
            shorten(fits);
            setText(pBox, cut);
            width = widthOf(pBox);
            squeeze = NebulaPanelFit::squeeze(width, room);
            if (squeeze.cut) {
                setText(pBox, u"");
                width = 0.0f;
                squeeze.scale = 1.0f;
            }
        }
        pBox->mScale = Vec2f(squeeze.scale, 1.0f);
        rFit.drawn = width * squeeze.scale;
    }

    // One part of a keys item, its shown text appended to pOut at `at`: "key:f5" F5, "mouse:middle" MMB, "pad:a" (or a
    // chord's bare "a") the player's binding of that game input on the controller in use, "action:jump" the mod's action
    // as the player presses it now (F5 on the keyboard, MINUS+PLUS on a pad: the host's mod_action_keys), else its key
    // in capitals (JUMP). "action:<mod id>/jump" is that mod's: a kit (LumaKit) draws the panel of the mod that asked
    // it, whose action it names (MODQA-023). Upper case.
    u32 capPart(const char* pItem, u32 length, char16_t* pOut, u32 at, const LumaMod* pMod) {
        const char* pName = pItem;
        u32 nameLength = length;
        for (u32 i = 0; i < length; i++) {
            if (pItem[i] == ':') {
                pName = pItem + i + 1;
                nameLength = length - i - 1;
                break;
            }
        }
        const bool mouse = length > 6 && strncmp(pItem, "mouse:", 6) == 0;
        const bool action = length > 7 && strncmp(pItem, "action:", 7) == 0;
        const bool pad = !action && !mouse && (pName == pItem || strncmp(pItem, "pad:", 4) == 0);
        const char* pShown = pName;
        u32 shownLength = nameLength;
        char bound[cCapRoom];
        if (action && pMod != nullptr && nameLength < cCapRoom * 4) {
            const NebulaPanelKeys::Action named = NebulaPanelKeys::action(pName, nameLength);
            pShown = named.pKey;
            shownLength = named.keyLength;
            char key[cCapRoom * 4];
            memcpy(key, named.pKey, named.keyLength);
            key[named.keyLength] = 0;
            char other[cCapRoom * 4];
            memcpy(other, named.pMod, named.modLength);
            other[named.modLength] = 0;
            const char* const pModId = named.modLength != 0 ? other : luma::modId(pMod);
            const u32 got = pModId != nullptr ? NebulaHost::modActionKeys(pModId, key, bound, sizeof(bound)) : 0;
            if (got != 0) {
                pShown = bound;
                shownLength = got;
            }
        }
        if (pad && nameLength < cCapRoom) {
            // No mod named: the host shows the game input of that name as the player has it.
            char input[cCapRoom];
            memcpy(input, pName, nameLength);
            input[nameLength] = 0;
            const u32 got = NebulaHost::modActionKeys("", input, bound, sizeof(bound));
            if (got != 0) {
                pShown = bound;
                shownLength = got;
            }
        }
        if (mouse) {
            for (const auto& rName : cMouseNames) {
                if (strlen(rName[0]) == nameLength && strncmp(pName, rName[0], nameLength) == 0) {
                    pShown = rName[1];
                    shownLength = static_cast< u32 >(strlen(rName[1]));
                }
            }
        }
        for (u32 i = 0; i < shownLength && at + 1 < cCapRoom; i++) {
            const char c = pShown[i];
            pOut[at++] = static_cast< char16_t >(c >= 'a' && c <= 'z' ? c - 'a' + 'A' : c);
        }
        return at;
    }

    // A keys item's keycap text: its part's, or a chord's joined by '+' in one cap. At most cCapRoom - 1 units.
    void capText(const char* pItem, u32 length, char16_t* pOut, const LumaMod* pMod) {
        u32 at = 0;
        u32 from = 0;
        while (from < length) {
            bool bare;
            u32 size = NebulaPanelKeys::part(pItem + from, &bare);
            size = size == 0 || size > length - from ? length - from : size;
            if (from != 0 && at + 1 < cCapRoom) {
                pOut[at++] = u'+';
            }
            at = capPart(pItem + from, size, pOut, at, pMod);
            from += size + 1;
        }
        pOut[at] = 0;
    }

    // The 2D layer at the window's resolution is asked while panels show (file scope: a scene's screen goes with its
    // scene, the ask must not).
    bool sSharpOn = false;

    void sharp(bool on) {
        if (on != sSharpOn) {
            sSharpOn = on;
            setSharp(SharpPanels, on);
        }
    }

    bool hostMenuOpen() {
        return NebulaSettingsMenu::isShown() || NebulaHomeMenu::view() >= 0;
    }
};  // namespace

class NebulaModPanelsScreen : public LayoutActor {
public:
    NebulaModPanelsScreen() : LayoutActor("NebulaModPanels", true), mBuilt(false), mRoot(nullptr), mAny(false) {
        mKits.mText = &mTextKit;
        mKits.mWindow = &mWindowKit;
        mKits.mButton = nullptr;
        memset(mPanels, 0, sizeof(mPanels));
    }

    virtual void init(const TableIter& /*rIter*/) {
        initLayoutManager("InformationWindow", 0);
        LayoutManager* pManager = getLayoutManager();
        static const char cLayoutName[] = "NebulaModPanels";
        delete[] pManager->mLayoutName;
        pManager->mLayoutName = new char[sizeof(cLayoutName)];
        memcpy(pManager->mLayoutName, cLayoutName, sizeof(cLayoutName));
        mBuilt = build();
        if (!mBuilt) {
            nebula_log("NebulaModPanels: a layout or pane is missing; the mods' corner panels are not shown\n");
            return;
        }
        LayoutActor::appear();
    }

    void step() {
        if (!mBuilt) {
            return;
        }
        mAny = place();
        sharp(mAny && !hostMenuOpen());
        if (mAny) {
            movement();
            calcAnim();
        }
    }

    void drawScreen() const {
        if (mBuilt && mAny && !hostMenuOpen() && !getLayoutManager()->mIsScreenHidden) {
            draw();
        }
    }

private:
    struct RowPanes {
        Pane* group;
        TextBox* label;
        TextBox* value;
        Window* track;
        Window* fill;
        Window* cap[cCaps];
        TextBox* capText[cCaps];
        u32 capsSeen;  // its keycaps' texts as last filled (keysHash): an action's changes with the controller in use
        Fit labelFit;
        Fit valueFit;
    };
    struct PanelPanes {
        Pane* group;
        Window* shadow;
        Window* frame;
        RowPanes rows[cRows];
        LumaHandle handle;  // the panel shown here (0: none)
        u32 revision;       // its rows as last filled
    };

    bool build() {
        LayoutManager* pManager = getLayoutManager();
        Pane* pRoot = pManager->mLayout->mpRootPane;
        if (pRoot == nullptr || !mTextKit.init(pManager->mLayoutHolder, "InformationWindow", pManager->mLayout)) {
            return false;
        }
        if (!mWindowKit.init("SysInfoWindowMini", pManager->mLayout)) {
            mKits.mWindow = &mTextKit;
        }
        for (Ui::Pane* pChild : pRoot->GetChildList()) {
            pChild->SetVisible(false);
        }
        mRoot = makeScreenRoot(pRoot, "MpRoot");
        if (mRoot == nullptr) {
            return false;
        }
        char name[24];
        for (s32 p = 0; p < cShown; p++) {
            PanelPanes& rPanel = mPanels[p];
            nebula_snprintf(name, sizeof(name), "MpP%d", p);
            rPanel.group = makeGroup(mRoot, name);
            if (rPanel.group == nullptr) {
                return false;
            }
            nebula_snprintf(name, sizeof(name), "MpS%d", p);
            rPanel.shadow = makeWindow(mKits, rPanel.group, name);
            nebula_snprintf(name, sizeof(name), "MpF%d", p);
            rPanel.frame = makeWindow(mKits, rPanel.group, name);
            if (rPanel.shadow == nullptr || rPanel.frame == nullptr) {
                return false;
            }
            paint(rPanel.shadow, cShadow, cShadow);
            paint(rPanel.frame, cFill, cRing);
            for (s32 r = 0; r < cRows; r++) {
                RowPanes& rRow = rPanel.rows[r];
                nebula_snprintf(name, sizeof(name), "MpP%dR%d", p, r);
                rRow.group = makeGroup(rPanel.group, name);
                if (rRow.group == nullptr) {
                    return false;
                }
                nebula_snprintf(name, sizeof(name), "MpP%dR%dT", p, r);
                rRow.track = makeWindow(mKits, rRow.group, name);
                nebula_snprintf(name, sizeof(name), "MpP%dR%dF", p, r);
                rRow.fill = makeWindow(mKits, rRow.group, name);
                nebula_snprintf(name, sizeof(name), "MpP%dR%dL", p, r);
                rRow.label = makeText(mKits, rRow.group, name, cLabelRoom);
                nebula_snprintf(name, sizeof(name), "MpP%dR%dV", p, r);
                rRow.value = makeText(mKits, rRow.group, name, cValueRoom);
                if (rRow.track == nullptr || rRow.fill == nullptr || rRow.label == nullptr || rRow.value == nullptr) {
                    return false;
                }
                for (s32 c = 0; c < cCaps; c++) {
                    nebula_snprintf(name, sizeof(name), "MpP%dR%dK%d", p, r, c);
                    rRow.cap[c] = makeWindow(mKits, rRow.group, name);
                    nebula_snprintf(name, sizeof(name), "MpP%dR%dC%d", p, r, c);
                    rRow.capText[c] = makeText(mKits, rRow.group, name, cCapRoom);
                    if (rRow.cap[c] == nullptr || rRow.capText[c] == nullptr) {
                        return false;
                    }
                    paint(rRow.cap[c], cCapFill, cCapRing);
                    setTextStyle(rRow.capText[c], cCapSize, cLabel, cLabel, 4);
                }
            }
            rPanel.group->SetVisible(false);
        }
        setInfluencedAlphaRecursive(mRoot, 0);
        return true;
    }

    // The open panels in drawing order: by corner, then the Mods list's order (the first nearest its corner), then the
    // order they were opened. At most cShown.
    s32 gather(const luma::ui::panels::Panel** ppOut) {
        s32 count = 0;
        const u32 high = luma::ui::panels::high();
        for (u32 i = 0; i < high && count < cShown; i++) {
            const luma::ui::panels::Panel* const pPanel = luma::ui::panels::at(i);
            if (pPanel == nullptr || (!pPanel->on && luma::ui::panels::alpha(*pPanel) <= 0.0f)) {
                continue;
            }
            s32 at = count++;
            while (at > 0) {
                const luma::ui::panels::Panel* const pBefore = ppOut[at - 1];
                const bool after = pBefore->corner < pPanel->corner ||
                                   (pBefore->corner == pPanel->corner &&
                                    (pBefore->order < pPanel->order || (pBefore->order == pPanel->order && pBefore->handle < pPanel->handle)));
                if (after) {
                    break;
                }
                ppOut[at] = ppOut[at - 1];
                at--;
            }
            ppOut[at] = pPanel;
        }
        return count;
    }

    // A row's texts into its panes when the panel's rows changed; its height.
    f32 rowHeight(u32 kind) const {
        return kind == LUMA_UI_ROW_TITLE ? cTitleHeight : kind == LUMA_UI_ROW_SEPARATOR ? cSeparatorHeight : cRowHeight;
    }

    // A KEYS row's keycap texts (at most cCaps) into `pTexts`; their count. `pHash`: a hash of them all.
    s32 keyCaps(const luma::ui::panels::Row& rData, const LumaMod* pMod, char16_t (*pTexts)[cCapRoom], u32* pHash) {
        s32 caps = 0;
        u32 hash = 2166136261u;
        const char* p = rData.keys;
        while (*p != 0 && caps < cCaps) {
            const char* pEnd = p;
            while (*pEnd != 0 && *pEnd != ',') {
                pEnd++;
            }
            capText(p, static_cast< u32 >(pEnd - p), pTexts[caps], pMod);
            for (const char16_t* q = pTexts[caps]; *q != 0; q++) {
                hash = (hash ^ *q) * 16777619u;
            }
            hash = (hash ^ 0xFFFFu) * 16777619u;
            caps++;
            p = *pEnd == ',' ? pEnd + 1 : pEnd;
        }
        *pHash = hash;
        return caps;
    }

    void fillRow(RowPanes& rRow, const luma::ui::panels::Row& rData, const LumaMod* pMod) {
        const bool title = rData.kind == LUMA_UI_ROW_TITLE;
        const f32 size = title ? cTitleSize : cRowSize;
        const u32 valueColour = rData.accent != 0u ? rData.accent : title ? cTitleValue : cValue;
        setTextStyle(rRow.label, size, cLabel, cLabel, 3);
        setTextStyle(rRow.value, size, valueColour, valueColour, 5);
        setText(rRow.label, rData.label);
        setText(rRow.value, rData.value);
        rRow.labelFit = Fit{widthOf(rRow.label), -1.0f, 0.0f};
        rRow.valueFit = Fit{rData.value[0] != 0 ? widthOf(rRow.value) : 0.0f, -1.0f, 0.0f};
        s32 caps = 0;
        rRow.capsSeen = 0;
        if (rData.kind == LUMA_UI_ROW_KEYS) {
            char16_t texts[cCaps][cCapRoom];
            caps = keyCaps(rData, pMod, texts, &rRow.capsSeen);
            for (s32 c = 0; c < caps; c++) {
                setText(rRow.capText[c], texts[c]);
            }
        }
        for (s32 c = 0; c < cCaps; c++) {
            rRow.cap[c]->SetVisible(c < caps);
            rRow.capText[c]->SetVisible(c < caps);
        }
    }

    // Every panel's place and look this frame. False: none to draw.
    bool place() {
        const luma::ui::panels::Panel* shown[cShown];
        const s32 count = gather(shown);
        f32 screenWidth;
        f32 screenHeight;
        readScreen(&screenWidth, &screenHeight);
        const f32 width = screenWidth * cWidestShare < cWidth ? screenWidth * cWidestShare : cWidth;
        f32 stacked[4] = {0.0f, 0.0f, 0.0f, 0.0f};  // each corner's height taken so far
        for (s32 p = 0; p < cShown; p++) {
            PanelPanes& rPanes = mPanels[p];
            if (p >= count) {
                rPanes.group->SetVisible(false);
                rPanes.handle = 0;
                continue;
            }
            const luma::ui::panels::Panel& rPanel = *shown[p];
            if (rPanes.handle != rPanel.handle || rPanes.revision != rPanel.revision) {
                rPanes.handle = rPanel.handle;
                rPanes.revision = rPanel.revision;
                for (u32 r = 0; r < rPanel.rowCount; r++) {
                    fillRow(rPanes.rows[r], rPanel.rows[r], rPanel.mod);
                }
            } else {
                // A mod's action keycap follows the controller in use and the player's bindings.
                for (u32 r = 0; r < rPanel.rowCount; r++) {
                    const luma::ui::panels::Row& rData = rPanel.rows[r];
                    if (rData.kind != LUMA_UI_ROW_KEYS || strstr(rData.keys, "action:") == nullptr) {
                        continue;
                    }
                    char16_t texts[cCaps][cCapRoom];
                    u32 hash;
                    keyCaps(rData, rPanel.mod, texts, &hash);
                    if (hash != rPanes.rows[r].capsSeen) {
                        fillRow(rPanes.rows[r], rData, rPanel.mod);
                    }
                }
            }
            f32 height = cPadY * 2.0f;
            for (u32 r = 0; r < rPanel.rowCount; r++) {
                height += rowHeight(rPanel.rows[r].kind);
            }
            if (rPanel.rowCount == 0) {
                height = cPadY * 2.0f + cRowHeight * 0.5f;
            }
            const bool right = rPanel.corner == LUMA_UI_TOP_RIGHT || rPanel.corner == LUMA_UI_BOTTOM_RIGHT;
            const bool bottom = rPanel.corner == LUMA_UI_BOTTOM_LEFT || rPanel.corner == LUMA_UI_BOTTOM_RIGHT;
            const f32 left = right ? screenWidth * 0.5f - cEdge - width : -screenWidth * 0.5f + cEdge;
            // Screen units run up: the top edge is +height/2.
            f32 top;
            if (bottom) {
                top = -screenHeight * 0.5f + cBottom + stacked[rPanel.corner] + height;
            } else {
                top = screenHeight * 0.5f - cEdge - stacked[rPanel.corner];
            }
            stacked[rPanel.corner] += height + cStackGap;
            const f32 midX = left + width * 0.5f;
            const f32 midY = top - height * 0.5f;
            shape(rPanes.shadow, midX + cShadowOffset, midY - cShadowOffset, width, height, 10.0f);
            shape(rPanes.frame, midX, midY, width, height, 10.0f);
            f32 y = top - cPadY;
            const f32 inner = width - cPadX * 2.0f;
            for (s32 r = 0; r < cRows; r++) {
                RowPanes& rRow = rPanes.rows[r];
                if (r >= static_cast< s32 >(rPanel.rowCount)) {
                    rRow.group->SetVisible(false);
                    continue;
                }
                const luma::ui::panels::Row& rData = rPanel.rows[r];
                const f32 h = rowHeight(rData.kind);
                const f32 rowMid = y - h * 0.5f;
                y -= h;
                rRow.group->SetVisible(true);
                const f32 size = rData.kind == LUMA_UI_ROW_TITLE ? cTitleSize : cRowSize;
                const bool texts = rData.kind != LUMA_UI_ROW_SEPARATOR;
                rRow.label->SetVisible(texts);
                rRow.value->SetVisible(texts && rData.kind != LUMA_UI_ROW_KEYS && rData.kind != LUMA_UI_ROW_TEXT && rData.value[0] != 0);
                rRow.track->SetVisible(rData.kind == LUMA_UI_ROW_BAR || rData.kind == LUMA_UI_ROW_SEPARATOR);
                rRow.fill->SetVisible(rData.kind == LUMA_UI_ROW_BAR && rData.fill > 0.0f);
                // Each text in its room (NebulaPanelFit): nothing of the row past the inner edges (MODQA-026).
                const f32 innerRight = left + width - cPadX;
                f32 labelX = left + cPadX;
                f32 labelRoom = inner;
                if (rData.kind == LUMA_UI_ROW_KEYS) {
                    f32 capsFull = 0.0f;
                    for (s32 c = 0; c < cCaps; c++) {
                        if (rRow.cap[c]->IsVisible()) {
                            capsFull += widthOf(rRow.capText[c]) + cCapPad * 2.0f + cCapGap;
                        }
                    }
                    const f32 capScale = NebulaPanelFit::capsScale(capsFull - cCapGap, inner);
                    f32 x = left + cPadX;
                    bool any = false;
                    for (s32 c = 0; c < cCaps; c++) {
                        if (!rRow.cap[c]->IsVisible()) {
                            continue;
                        }
                        const f32 capWidth = (widthOf(rRow.capText[c]) + cCapPad * 2.0f) * capScale;
                        const bool fits = x + capWidth <= innerRight + 0.5f;
                        rRow.cap[c]->SetAlpha(fits ? 1.0f : 0.0f);
                        rRow.capText[c]->SetAlpha(fits ? 1.0f : 0.0f);
                        if (!fits) {
                            continue;
                        }
                        any = true;
                        shape(rRow.cap[c], x + capWidth * 0.5f, rowMid, capWidth, cKeyHeight, 5.0f);
                        rRow.capText[c]->mTranslate = Vec3f(x + capWidth * 0.5f, textCentre(rowMid, cCapSize), 0.0f);
                        rRow.capText[c]->mScale = Vec2f(capScale, 1.0f);
                        x += capWidth + cCapGap * capScale;
                    }
                    labelX = any ? x + cColumnGap * 0.5f - cCapGap * capScale : x;
                    labelRoom = innerRight - labelX;
                    fitText(rRow.label, rData.label, rRow.labelFit, labelRoom > 0.0f ? labelRoom : 0.0f);
                } else if (texts) {
                    const f32 middle = rData.kind == LUMA_UI_ROW_BAR ? cBarLeast : 0.0f;
                    const f32 valueFull = rData.kind == LUMA_UI_ROW_TEXT ? 0.0f : rRow.valueFit.full;
                    const NebulaPanelFit::Rooms rooms =
                        NebulaPanelFit::rooms(inner, rRow.labelFit.full, valueFull, cColumnGap, middle, 0.5f);
                    fitText(rRow.label, rData.label, rRow.labelFit, rooms.label);
                    if (valueFull > 0.0f) {
                        fitText(rRow.value, rData.value, rRow.valueFit, rooms.value);
                    }
                }
                rRow.label->mTranslate = Vec3f(labelX, textCentre(rowMid, size), 0.0f);
                rRow.value->mTranslate = Vec3f(innerRight, textCentre(rowMid, size), 0.0f);
                if (rData.kind == LUMA_UI_ROW_SEPARATOR) {
                    paint(rRow.track, cSeparator, cSeparator);
                    shape(rRow.track, midX, rowMid, inner, 2.0f, 1.0f);
                } else if (rData.kind == LUMA_UI_ROW_BAR) {
                    const f32 from = left + cPadX + rRow.labelFit.drawn + cColumnGap;
                    const f32 to = innerRight - (rData.value[0] != 0 ? rRow.valueFit.drawn + cColumnGap : 0.0f);
                    const f32 track = to - from > 1.0f ? to - from : 1.0f;
                    paint(rRow.track, cTrack, cTrack);
                    shape(rRow.track, from + track * 0.5f, rowMid, track, cBarHeight, cBarHeight * 0.5f);
                    const u32 fillColour = rData.accent != 0u ? rData.accent : cBarFill;
                    paint(rRow.fill, fillColour, fillColour);
                    const f32 filled = track * rData.fill < cBarHeight ? cBarHeight : track * rData.fill;
                    shape(rRow.fill, from + filled * 0.5f, rowMid, filled, cBarHeight, cBarHeight * 0.5f);
                }
            }
            rPanes.group->SetAlpha(luma::ui::panels::alpha(rPanel));
            rPanes.group->SetVisible(true);
        }
        return count > 0;
    }

    bool mBuilt;
    NebulaPaneKit mTextKit;    // InformationWindow: the message font
    NebulaPaneKit mWindowKit;  // SysInfoWindowMini: the window with a ring
    Kits mKits;
    Pane* mRoot;
    PanelPanes mPanels[cShown];
    bool mAny;
};

namespace {
    NebulaModPanelsScreen* sScreen = nullptr;
    // Star Select's own: the stage behind it makes its screen (make) while Star Select still shows.
    NebulaModPanelsScreen* sStarSelectScreen = nullptr;
    u32 sSteppedFrame = 0;
    u32 sStarSelectSteppedFrame = 0;

    // Once a frame, by the frame clock (Nebula's own screens are never moved by the world clock).
    void stepOncePerFrame(NebulaModPanelsScreen* pScreen, u32& rSteppedFrame) {
        const u32 frame = NebulaFrameClock::count();
        if (frame != rSteppedFrame) {
            rSteppedFrame = frame;
            pScreen->step();
        }
    }
};  // namespace

namespace NebulaModPanels {
    void make() {
        // The last scene's screen went with its scene: never touched again.
        sharp(false);
        sScreen = nullptr;
        if (luma::modlog::wanted()) {
            sScreen = new NebulaModPanelsScreen();
            sScreen->initWithoutIter();
        }
    }

    void update() {
        if (sScreen != nullptr) {
            stepOncePerFrame(sScreen, sSteppedFrame);
        }
    }

    void draw() {
        if (sScreen != nullptr) {
            stepOncePerFrame(sScreen, sSteppedFrame);
            sScreen->drawScreen();
        }
    }

    void starSelectUpdate() {
        if (sStarSelectScreen == nullptr) {
            if (luma::ui::panels::high() == 0) {
                return;  // no panel was ever opened
            }
            // With the scene's other layouts: it goes with the arena of the stage behind Star Select.
            const NebulaArena::CurrentScope scope(Arenas::scene());
            sStarSelectScreen = new NebulaModPanelsScreen();
            sStarSelectScreen->initWithoutIter();
        }
        stepOncePerFrame(sStarSelectScreen, sStarSelectSteppedFrame);
    }

    void starSelectDraw() {
        if (sStarSelectScreen != nullptr) {
            sStarSelectScreen->drawScreen();
        }
    }

    // Never touched again: its memory goes with the scene's.
    void starSelectEnd() {
        if (sStarSelectScreen != nullptr) {
            sharp(false);
            sStarSelectScreen = nullptr;
        }
    }
};  // namespace NebulaModPanels
