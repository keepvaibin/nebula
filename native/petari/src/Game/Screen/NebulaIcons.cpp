#include "Game/Screen/IconAButtonPictures.hpp"
#include "Game/Screen/IconShapes.hpp"
#include "Game/Screen/NebulaIcons.hpp"
#include <nebula_module.h>
#include "Game/Render/RenderTexture.hpp"

#include "Game/Screen/LayoutActor.hpp"
#include "Game/Screen/LayoutManager.hpp"
#include "Game/Screen/NebulaUi.hpp"
#include "Game/System/GameSystem.hpp"
#include "Game/System/GameSystemFontHolder.hpp"
#include "Game/System/Arenas.hpp"
#include "Game/Util/SingletonHolder.hpp"
#include "Game/System/NebulaArena.hpp"
#include <cstdio>
#include <cstring>
#include <nebula_cooked_texture.h>
#include <nebula_game_api.h>
#include <Game/Ui/Layout.hpp>
#include <Game/Ui/Material.hpp>
#include <Game/Ui/Picture.hpp>
#include <Game/Ui/ResFont.hpp>
#include "Game/System/NebulaClock.hpp"
#include "Game/System/NebulaHost.hpp"
#include "Game/Util/StringUtil.hpp"

// Nebula's icons are shapes the glyph writer's material draws (Ui::IconInk), never textures: the picture font gains
// glyphs after its own (each controller family's icons and the keyboard's keys, all made when the font is loaded) and
// code ranges that send each icon's code to the glyph the controller shows, so another controller in the player's hands
// changes which glyph a code names and draws nothing anew. The A bubble's two pictures are ours only while it draws. The
// game's own icons keep their textures and their names (a texture pack's replacements of them still apply).
namespace {
    // The picture font's code of each icon, in NEBULA_BUTTON_ICONS' order (A, B, C, Z, 1, 2, Plus, Minus, HOME, Control
    // Pad); the code map we put first covers them all.
    const u16 cCodes[NEBULA_BUTTON_ICONS] = {0x30, 0x31, 0x32, 0x49, 0x35, 0x36, 0x48, 0x47, 0x46, 0x43};
    enum { IconPlus = 6, IconMinus = 7, IconHome = 8, IconPad = 9 };
    const u16 cMapFirst = 0x30;
    const u16 cMapLast = 0x49;
    struct Rgba {
        f32 r, g, b, a;
    };

    Rgba rgba(u32 color) {
        const Rgba c = {(color >> 24 & 0xFF) / 255.0f, (color >> 16 & 0xFF) / 255.0f, (color >> 8 & 0xFF) / 255.0f,
                        (color & 0xFF) / 255.0f};
        return c;
    }

    // A picture being drawn, straight alpha.
    struct Canvas {
        Rgba* mPixels;
        s32 mWidth;
        s32 mHeight;

        void clear() { memset(mPixels, 0, sizeof(Rgba) * mWidth * mHeight); }

        // Straight alpha over what is drawn, `cover` of a pixel.
        void blend(s32 x, s32 y, const Rgba& rColor, f32 cover) {
            cover *= rColor.a;
            if (cover <= 0.0f) {
                return;
            }
            Rgba& rDst = mPixels[y * mWidth + x];
            const f32 a = cover + rDst.a * (1.0f - cover);
            const f32 keep = rDst.a * (1.0f - cover);
            rDst.r = (rColor.r * cover + rDst.r * keep) / a;
            rDst.g = (rColor.g * cover + rDst.g * keep) / a;
            rDst.b = (rColor.b * cover + rDst.b * keep) / a;
            rDst.a = a;
        }
    };

    // A circle (half width = half height = radius) or a rounded box, centred on (x, y).
    struct Shape {
        f32 mX;
        f32 mY;
        f32 mHalfWidth;
        f32 mHalfHeight;
        f32 mRadius;

        // Negative inside, in pixels.
        f32 distance(f32 x, f32 y) const {
            const f32 qx = __builtin_fabsf(x - mX) - (mHalfWidth - mRadius);
            const f32 qy = __builtin_fabsf(y - mY) - (mHalfHeight - mRadius);
            const f32 ox = qx > 0.0f ? qx : 0.0f;
            const f32 oy = qy > 0.0f ? qy : 0.0f;
            const f32 inside = qx > qy ? qx : qy;
            return __builtin_sqrtf(ox * ox + oy * oy) + (inside < 0.0f ? inside : 0.0f) - mRadius;
        }
    };

    f32 coverOf(f32 distance) {
        return NebulaUi::clamp(0.5f - distance, 0.0f, 1.0f);
    }

    // The distance from (x, y) to the segment from a to b.
    f32 segmentDistance(f32 x, f32 y, f32 ax, f32 ay, f32 bx, f32 by) {
        const f32 dx = bx - ax;
        const f32 dy = by - ay;
        const f32 t = NebulaUi::clamp(((x - ax) * dx + (y - ay) * dy) / (dx * dx + dy * dy), 0.0f, 1.0f);
        const f32 ex = x - ax - dx * t;
        const f32 ey = y - ay - dy * t;
        return __builtin_sqrtf(ex * ex + ey * ey);
    }

    // A key whose picture follows the player's layout or bindings (the layout keys, the Control Pad, the named keys).
    bool keyFollows(s32 slot) {
        return slot >= IconShapes::cKeyPad ||
               (slot >= NEBULA_KEY_LAYOUT_FIRST && slot < NEBULA_KEY_LAYOUT_FIRST + NEBULA_KEY_LAYOUT_KEYS);
    }

    // NEBULA_KEY_OTHER has no cell: an icon shows its own named one.
    bool keyHasCell(s32 slot) {
        return slot != NEBULA_KEY_OTHER;
    }

    // A picture of ours: a texture record (one level of RGBA8 rows) `width` x `height`, its texels cleared.
    void initRecord(u8* pRecord, s32 width, s32 height) {
        nebula_texture_init(pRecord, static_cast< u16 >(width), static_cast< u16 >(height), 1, NEBULA_TEXTURE_RGBA8,
                            0);
        memset(pRecord + NEBULA_TEXTURE_HEADER, 0, static_cast< size_t >(width) * height * 4);
    }

    // A record's texels (RGBA8 rows).
    u8* texelsOf(u8* pRecord) {
        return pRecord + NEBULA_TEXTURE_HEADER;
    }

    // The canvas into a record's texels (`width` wide) at (x, y); a clear texel is all zero (the same bytes wherever
    // nothing is drawn).
    void paintInto(const Canvas& rCanvas, u8* pRecord, s32 width, s32 x, s32 y) {
        u8* pTexels = texelsOf(pRecord);
        for (s32 py = 0; py < rCanvas.mHeight; py++) {
            for (s32 px = 0; px < rCanvas.mWidth; px++) {
                const Rgba& c = rCanvas.mPixels[py * rCanvas.mWidth + px];
                u8* pOut = pTexels + ((y + py) * width + x + px) * 4;
                const u8 a = static_cast< u8 >(NebulaUi::clamp(c.a, 0.0f, 1.0f) * 255.0f + 0.5f);
                pOut[0] = a == 0 ? 0 : static_cast< u8 >(NebulaUi::clamp(c.r, 0.0f, 1.0f) * 255.0f + 0.5f);
                pOut[1] = a == 0 ? 0 : static_cast< u8 >(NebulaUi::clamp(c.g, 0.0f, 1.0f) * 255.0f + 0.5f);
                pOut[2] = a == 0 ? 0 : static_cast< u8 >(NebulaUi::clamp(c.b, 0.0f, 1.0f) * 255.0f + 0.5f);
                pOut[3] = a;
            }
        }
    }

    // Each family's icons, one to a glyph: face buttons by place, shoulders, triggers, sticks, Start, Back, the rarer
    // buttons, then the ones only a model of the family draws (IconShapes::button makes none of another family's).
    const s32 cFamilies = 3;  // Xbox, Nintendo, PlayStation: NEBULA_ICON_STYLE_* - 1
    struct AtlasIcon {
        u8 mGlyph;
        u8 mPlace;
        u8 mModel = 0;
    };
    const AtlasIcon cAtlas[] = {
        {NEBULA_ICON_FACE, 0},     // south
        {NEBULA_ICON_FACE, 1},     // east
        {NEBULA_ICON_FACE, 2},     // west
        {NEBULA_ICON_FACE, 3},     // north
        {NEBULA_ICON_SHOULDER, 0}, // left
        {NEBULA_ICON_SHOULDER, 1}, // right
        {NEBULA_ICON_TRIGGER, 0},  // left
        {NEBULA_ICON_TRIGGER, 1},  // right
        {NEBULA_ICON_STICK, 0},    // left
        {NEBULA_ICON_STICK, 1},    // right
        {NEBULA_ICON_START, 0},
        {NEBULA_ICON_BACK, 0},
        {NEBULA_ICON_CAPTURE, 0},
        {NEBULA_ICON_CHAT, 0},
        {NEBULA_ICON_GRIP, 0},     // left
        {NEBULA_ICON_GRIP, 1},     // right
        {NEBULA_ICON_GRIP, 2},     // left 2
        {NEBULA_ICON_GRIP, 3},     // right 2
        {NEBULA_ICON_TRACKPAD, 0}, // left
        {NEBULA_ICON_TRACKPAD, 1}, // right
        {NEBULA_ICON_STICK_AXIS, 0}, // left up
        {NEBULA_ICON_STICK_AXIS, 1}, // left down
        {NEBULA_ICON_STICK_AXIS, 2}, // left left
        {NEBULA_ICON_STICK_AXIS, 3}, // left right
        {NEBULA_ICON_STICK_AXIS, 4}, // right up
        {NEBULA_ICON_STICK_AXIS, 5}, // right down
        {NEBULA_ICON_STICK_AXIS, 6}, // right left
        {NEBULA_ICON_STICK_AXIS, 7}, // right right
        {NEBULA_ICON_DPAD, 0},     // up
        {NEBULA_ICON_DPAD, 1},     // down
        {NEBULA_ICON_DPAD, 2},     // left
        {NEBULA_ICON_DPAD, 3},     // right
        // The ones only a model draws:
        {NEBULA_ICON_START, 0, NEBULA_ICON_MODEL_SIXAXIS},        // start
        {NEBULA_ICON_BACK, 0, NEBULA_ICON_MODEL_SIXAXIS},         // select
        {NEBULA_ICON_SHOULDER, 0, NEBULA_ICON_MODEL_GAMECUBE},    // ZL
        {NEBULA_ICON_SHOULDER, 1, NEBULA_ICON_MODEL_GAMECUBE},    // Z
        {NEBULA_ICON_TRIGGER, 0, NEBULA_ICON_MODEL_GAMECUBE},     // L
        {NEBULA_ICON_TRIGGER, 1, NEBULA_ICON_MODEL_GAMECUBE},     // R
        {NEBULA_ICON_START, 0, NEBULA_ICON_MODEL_GAMECUBE},       // start
        {NEBULA_ICON_STICK, 1, NEBULA_ICON_MODEL_GAMECUBE},       // C stick
        {NEBULA_ICON_FACE, 0, NEBULA_ICON_MODEL_GAMECUBE},        // B
        {NEBULA_ICON_FACE, 1, NEBULA_ICON_MODEL_GAMECUBE},        // A
        {NEBULA_ICON_FACE, 2, NEBULA_ICON_MODEL_GAMECUBE},        // Y
        {NEBULA_ICON_FACE, 3, NEBULA_ICON_MODEL_GAMECUBE},        // X
        {NEBULA_ICON_HOME, 0, NEBULA_ICON_MODEL_STEAM},           // Steam button
        {NEBULA_ICON_CAPTURE, 0, NEBULA_ICON_MODEL_STEAM},        // quick access
        {NEBULA_ICON_GRIP, 0, NEBULA_ICON_MODEL_STEAM},           // L4
        {NEBULA_ICON_GRIP, 1, NEBULA_ICON_MODEL_STEAM},           // R4
        {NEBULA_ICON_GRIP, 2, NEBULA_ICON_MODEL_STEAM},           // L5
        {NEBULA_ICON_GRIP, 3, NEBULA_ICON_MODEL_STEAM},           // R5
        {NEBULA_ICON_TRACKPAD, 0, NEBULA_ICON_MODEL_STEAM},       // left trackpad
        {NEBULA_ICON_TRACKPAD, 1, NEBULA_ICON_MODEL_STEAM},       // right trackpad
        {NEBULA_ICON_GRIP, 0, NEBULA_ICON_MODEL_DUALSENSE_EDGE},  // left paddle
        {NEBULA_ICON_GRIP, 1, NEBULA_ICON_MODEL_DUALSENSE_EDGE},  // right paddle
        {NEBULA_ICON_GRIP, 4, NEBULA_ICON_MODEL_DUALSENSE_EDGE},  // left Fn
        {NEBULA_ICON_GRIP, 5, NEBULA_ICON_MODEL_DUALSENSE_EDGE},  // right Fn
    };
    const s32 cAtlasIcons = sizeof(cAtlas) / sizeof(cAtlas[0]);

    s32 atlasSlot(s32 glyph, s32 place, s32 model) {
        // A model's own, where it has one.
        for (s32 k = 0; model != NEBULA_ICON_MODEL_STANDARD && k < cAtlasIcons; k++) {
            if (cAtlas[k].mModel == model && cAtlas[k].mGlyph == glyph && cAtlas[k].mPlace == place) {
                return k;
            }
        }
        switch (glyph) {
        case NEBULA_ICON_FACE:
            return place & 3;
        case NEBULA_ICON_SHOULDER:
            return 4 + (place & 1);
        case NEBULA_ICON_TRIGGER:
            return 6 + (place & 1);
        case NEBULA_ICON_STICK:
            return 8 + (place & 1);
        case NEBULA_ICON_START:
            return 10;
        case NEBULA_ICON_BACK:
            return 11;
        case NEBULA_ICON_CAPTURE:
            return 12;
        case NEBULA_ICON_CHAT:
            return 13;
        case NEBULA_ICON_GRIP:
            return 14 + (place & 3);
        case NEBULA_ICON_TRACKPAD:
            return 18 + (place & 1);
        case NEBULA_ICON_STICK_AXIS:
            return 20 + (place & 7);
        case NEBULA_ICON_DPAD:
            return 28 + (place & 3);
        default:
            return -1;
        }
    }

    // An icon's rows where they are kept.
    struct IconRow {
        f32 mValues[4];
    };
    typedef MR::GrowBuffer< IconRow > IconRows;

    void keepIcon(const Ui::IconInk& rInk, IconRows& rRows, Ui::Icon& rIcon) {
        rIcon = rInk.icon();
        IconRow* const pRows = rRows.room(rIcon.rowNum);
        memcpy(pRows, rInk.icon().pRows, rIcon.rowNum * sizeof(IconRow));
        rIcon.pRows = &pRows->mValues;
        if (!rInk.whole()) {
            nebula_log("NebulaIcons: an icon has more shapes than an icon holds; the rest are left out\n");
        }
    }

    // The picture font as we extend it: its own glyphs, the families' (cAtlasIcons each), then the keyboard's.
    const s32 cIcons = cFamilies * cAtlasIcons + IconShapes::cKeyCells;
    struct Font {
        Ui::ResFont* mFont;
        Ui::GlyphIndex* mSlot[NEBULA_BUTTON_ICONS];  // each icon code's glyph entry (ResFontBase::GlyphSlot)
        u32 mFirst;                                  // the first glyph of ours
        f32 mGlyphWidth;                             // every icon of ours, as A's cell has it
        f32 mGlyphHeight;
        Ui::Icon* mIcons;  // cIcons of them: what is drawn for each glyph of ours
        IconRows* mRows;   // their rows
        bool mKeysFollowing;  // the following keys made for mKeyLayout, mKeyPad and mKeyNames
        u16 mKeyLayout[NEBULA_KEY_LAYOUT_KEYS];
        u8 mKeyPad[4];
        char mKeyNames[NEBULA_BUTTON_ICONS][NEBULA_KEY_NAME_CHARS];
        Ui::GlyphIndex mOriginal[cMapLast - cMapFirst + 1];  // each code's own glyph
        Ui::GlyphIndex* mSpinSlot;                           // NebulaIcons::cSpinCode's entry
    };
    Font sFont;
    enum { FontUnread, FontReady, FontUnusable };
    s32 sFontState = FontUnread;
    NebulaButtonIcons sShown;  // zero: the game's own
    bool sSpinShown = false;   // cSpinCode names the spin's input, not the remote

    Ui::GlyphIndex originalGlyph(s32 icon) {
        return sFont.mOriginal[cCodes[icon] - cMapFirst];
    }

    s32 familyIcon(s32 family, s32 slot) {
        return family * cAtlasIcons + slot;
    }

    s32 keyIcon(s32 slot) {
        return cFamilies * cAtlasIcons + slot;
    }

    Ui::GlyphIndex glyphOf(s32 icon) {
        return static_cast< Ui::GlyphIndex >(sFont.mFirst + static_cast< u32 >(icon));
    }

    // The picture font's Wii Remote (its code 0x33, the game's text's picture tag 3).
    const u16 cRemoteCode = 0x33;
    Ui::GlyphIndex remoteGlyph() {
        return sFont.mOriginal[cRemoteCode - cMapFirst];
    }

    void makeKey(s32 slot, const u16* pLayout, const u8* pPadKeys, const char* pName) {
        Ui::IconInk ink(sFont.mGlyphWidth, sFont.mGlyphHeight);
        IconShapes::key(ink, slot, IconShapes::LookText, pLayout, pPadKeys, pName);
        keepIcon(ink, sFont.mRows[keyIcon(slot)], sFont.mIcons[keyIcon(slot)]);
    }

    // The picture font gains our glyphs and codes, once it is loaded: larger copies of its tables (its own first), handed
    // to it. A font without every icon's code (a mod's) keeps its own icons.
    s32 install() {
        GameSystem* pSystem = SingletonHolder< GameSystem >::get();
        Ui::ResFont* pFont = pSystem != nullptr && pSystem->mFontHolder != nullptr ? pSystem->mFontHolder->mPictureFont : nullptr;
        if (pFont == nullptr || pFont->GetFile() == nullptr) {
            return FontUnread;
        }
        const Ui::FontFile& rFile = *pFont->GetFile();
        const Ui::ResFont::Tables& rOld = pFont->GetTables();
        bool usable = rFile.cellWidth > 0 && rFile.cellHeight > 0 && rOld.glyphNum + cIcons < Ui::cNoGlyph;
        for (s32 i = 0; i < NEBULA_BUTTON_ICONS && usable; i++) {
            usable = pFont->HasGlyph(cCodes[i]);
        }
        const Ui::CharWidths widths = pFont->GetCharWidthsFromIndex(pFont->GetGlyphIndex(cCodes[0]));
        if (!usable || widths.glyphWidth == 0) {
            nebula_log("NebulaIcons: the picture font lacks some of the icons' codes; its icons stay its own\n");
            return FontUnusable;
        }
        Font& f = sFont;
        f.mFont = pFont;
        f.mFirst = rOld.glyphNum;
        f.mGlyphWidth = static_cast< f32 >(widths.glyphWidth < rFile.cellWidth ? widths.glyphWidth : rFile.cellWidth);
        f.mGlyphHeight = static_cast< f32 >(rFile.cellHeight);
        for (Ui::CharCode code = cMapFirst; code <= cMapLast; code++) {
            f.mOriginal[code - cMapFirst] = pFont->FindGlyphIndex(code);
        }
        // The codes ours need an entry for, whether or not the font has them: the icons' (cMapFirst on) and the keys'
        // (cKeyCodeFirst on).
        // And the spin's (cSpinCode): the Wii Remote's own glyph until a spin input shows.
        static_assert(NebulaIcons::cSpinCode >= NebulaIcons::cKeyCodeFirst + IconShapes::cKeyCells, "the spin's code is past the keys'");
        const Ui::ResFont::CodeSpan spans[3] = {{cMapFirst, cMapLast},
                                                {NebulaIcons::cKeyCodeFirst, NebulaIcons::cKeyCodeFirst + IconShapes::cKeyCells - 1},
                                                {NebulaIcons::cSpinCode, NebulaIcons::cSpinCode}};
        // What lasts the game (the permanent arena): the glyphs, the code ranges and their entries, and the icons.
        const u32 glyphs = f.mFirst + cIcons;
        const u32 glyphBytes = (glyphs * static_cast< u32 >(sizeof(Ui::FontGlyph)) + 3u) & ~3u;
        u8* const pBlock = static_cast< u8* >(NebulaArena::alloc(glyphBytes + pFont->WidenedCodeBytes(spans, 3), 16, Arenas::permanent()));
        Ui::FontGlyph* const pGlyphs = reinterpret_cast< Ui::FontGlyph* >(pBlock);
        memcpy(pGlyphs, rOld.pGlyphs, rOld.glyphNum * sizeof(Ui::FontGlyph));
        for (u32 index = f.mFirst; index < glyphs; index++) {
            pGlyphs[index] = rOld.pGlyphs[0];
            pGlyphs[index].widths = widths;
        }
        f.mIcons = new (Arenas::permanent(), 0) Ui::Icon[cIcons];
        f.mRows = static_cast< IconRows* >(NebulaArena::alloc(sizeof(IconRows) * cIcons, 16, Arenas::permanent()));
        memset(static_cast< void* >(f.mRows), 0, sizeof(IconRows) * cIcons);
        // Every family's icons and the keyboard's fixed keys, so that a controller in the player's hands only names them.
        for (s32 family = 0; family < cFamilies; family++) {
            for (s32 k = 0; k < cAtlasIcons; k++) {
                Ui::IconInk ink(f.mGlyphWidth, f.mGlyphHeight);
                if (IconShapes::button(ink, family + 1, cAtlas[k].mGlyph, cAtlas[k].mPlace, IconShapes::LookText, cAtlas[k].mModel)) {
                    keepIcon(ink, f.mRows[familyIcon(family, k)], f.mIcons[familyIcon(family, k)]);
                }
            }
        }
        for (s32 slot = 0; slot < IconShapes::cKeyCells; slot++) {
            if (!keyFollows(slot) && keyHasCell(slot)) {
                makeKey(slot, nullptr, nullptr, nullptr);
            }
        }
        // The code ranges first, from the font's own: then the glyphs it reads are handed over.
        pFont->WidenCodes(spans, 3, pBlock + glyphBytes);
        Ui::ResFont::Tables tables = pFont->GetTables();
        tables.pGlyphs = pGlyphs;
        tables.glyphNum = glyphs;
        pFont->SetTables(tables);
        pFont->SetIcons(f.mFirst, f.mIcons);
        // The keys' codes (the menu's own keys) and the icons' (their own glyphs until a family shows).
        for (s32 slot = 0; slot < IconShapes::cKeyCells; slot++) {
            *pFont->GlyphSlot(NebulaIcons::cKeyCodeFirst + slot) = glyphOf(keyIcon(keyHasCell(slot) ? slot : IconShapes::cKeyNamed));
        }
        for (s32 i = 0; i < NEBULA_BUTTON_ICONS; i++) {
            f.mSlot[i] = pFont->GlyphSlot(cCodes[i]);
            *f.mSlot[i] = originalGlyph(i);
        }
        f.mSpinSlot = pFont->GlyphSlot(NebulaIcons::cSpinCode);
        *f.mSpinSlot = remoteGlyph();
        return FontReady;
    }

    // The keys that follow the layout, the Control Pad and the named keys made again when these change (a US layout, the
    // arrows and no named key until the host says otherwise).
    void followKeys(const u16* pLayout, const u8* pPadKeys, const char (*pNames)[NEBULA_KEY_NAME_CHARS]) {
        static const u8 cArrows[4] = {NEBULA_KEY_UP, NEBULA_KEY_DOWN, NEBULA_KEY_LEFT, NEBULA_KEY_RIGHT};
        static const u16 cNoLayout[NEBULA_KEY_LAYOUT_KEYS] = {0};
        static const char cNoNames[NEBULA_BUTTON_ICONS][NEBULA_KEY_NAME_CHARS] = {{0}};
        const u16* pShownLayout = pLayout != nullptr ? pLayout : cNoLayout;
        const u8* pShownPad = pPadKeys != nullptr ? pPadKeys : cArrows;
        const char (*pShownNames)[NEBULA_KEY_NAME_CHARS] = pNames != nullptr ? pNames : cNoNames;
        if (sFont.mKeysFollowing && memcmp(sFont.mKeyLayout, pShownLayout, sizeof(sFont.mKeyLayout)) == 0 &&
            memcmp(sFont.mKeyPad, pShownPad, sizeof(sFont.mKeyPad)) == 0 &&
            memcmp(sFont.mKeyNames, pShownNames, sizeof(sFont.mKeyNames)) == 0) {
            return;
        }
        memcpy(sFont.mKeyLayout, pShownLayout, sizeof(sFont.mKeyLayout));
        memcpy(sFont.mKeyPad, pShownPad, sizeof(sFont.mKeyPad));
        memcpy(sFont.mKeyNames, pShownNames, sizeof(sFont.mKeyNames));
        sFont.mKeysFollowing = true;
        for (s32 slot = 0; slot < IconShapes::cKeyCells; slot++) {
            if (keyFollows(slot) && keyHasCell(slot)) {
                makeKey(slot, sFont.mKeyLayout, sFont.mKeyPad, slot >= IconShapes::cKeyNamed ? sFont.mKeyNames[slot - IconShapes::cKeyNamed] : nullptr);
            }
        }
    }

    // The glyph icon `icon` shows on the keyboard: its key's (a key without its own icon: the icon's named cell), the
    // Control Pad's four keys, or its own.
    Ui::GlyphIndex keyboardGlyph(s32 icon, s32 glyph, s32 place) {
        if (glyph == NEBULA_ICON_KEY && place < NEBULA_KEYS) {
            return glyphOf(keyIcon(keyHasCell(place) ? place : IconShapes::cKeyNamed + icon));
        }
        if (glyph == NEBULA_ICON_DPAD) {
            return glyphOf(keyIcon(IconShapes::cKeyPad));
        }
        return originalGlyph(icon);
    }

    // The glyph icon `icon` shows: ours, the game's icon in its place (Plus, Minus, HOME or the Control Pad, which a Nintendo
    // controller's look like), or its own.
    Ui::GlyphIndex shownGlyph(s32 family, s32 icon, s32 glyph, s32 place, s32 model = NEBULA_ICON_MODEL_STANDARD) {
        if (family < 0 || glyph == NEBULA_ICON_KEEP) {
            return originalGlyph(icon);
        }
        const s32 slot = atlasSlot(glyph, place, model);
        if (slot >= 0 && sFont.mIcons[familyIcon(family, slot)].rowNum != 0) {
            return glyphOf(familyIcon(family, slot));
        }
        return originalGlyph(glyph == NEBULA_ICON_START ? IconPlus : glyph == NEBULA_ICON_BACK ? IconMinus : glyph == NEBULA_ICON_HOME ? IconHome
                                                                         : glyph == NEBULA_ICON_DPAD ? IconPad : icon);
    }

    // The A button over people and signs: IconAButton's two pictures (the button up, 48 pixels square, and pressed, 40;
    // small) give way to ours while it draws: the icon at A's code in the bubble's two looks, or the game's own glyph where
    // the style borrows that.
    const s32 cPictureSizes[2] = {48, 40};
    const s32 cPictureLooks[2] = {IconShapes::LookUp, IconShapes::LookPressed};
    Ui::Icon sPictureIcons[2];
    IconRows sPictureRows[2];
    Ui::Glyph sPictures[2];
    bool sPicturesShown = false;

    void makePicture(s32 k, s32 family, const NebulaButtonIcons& rIcons) {
        const f32 size = static_cast< f32 >(cPictureSizes[k]);
        Ui::IconInk ink(size, size);
        bool made = true;
        if (family == cFamilies) {
            const bool named = !keyHasCell(rIcons.places[0]);
            IconShapes::key(ink, named ? IconShapes::cKeyNamed : rIcons.places[0], cPictureLooks[k], sFont.mKeyLayout, sFont.mKeyPad,
                            named ? sFont.mKeyNames[0] : nullptr);
        } else {
            made = IconShapes::button(ink, family + 1, rIcons.glyphs[0], rIcons.places[0], cPictureLooks[k], rIcons.model);
        }
        sFont.mFont->GetGlyphFromIndex(&sPictures[k], made ? glyphOf(0) : shownGlyph(family, 0, rIcons.glyphs[0], rIcons.places[0], rIcons.model));
        if (made) {
            keepIcon(ink, sPictureRows[k], sPictureIcons[k]);
            sPictures[k].pIcon = &sPictureIcons[k];
        }
    }

    // The Pair Joy-Con picture: each half a texture of Nebula's own (a record of RGBA8 rows): a Joy-Con's front drawn simply, in the
    // reference drawing's style (thin dark outlines, its colour, dark grey parts: its rail, its shoulder over the top
    // curve, its stick, four plain buttons, Minus or Plus, Capture or HOME), a little raised off the page (a soft shadow
    // under it and its buttons, a highlight down its round side). A half's body is 12.07 x 37.1 units in the middle of
    // its picture's cJoyConBox, its parts where the drawing has them. Its looks: not connected (grey), in its colour, and
    // its shoulder held (clicked down). Painted at the screen's pixels per unit on each axis (as its 2D layer draws it),
    // so drawn without scaling and without mipmaps, a band of rows at a time.
    const f32 cJcBodyWidth = NebulaIcons::cJoyConBody[0];
    const f32 cJcBodyHeight = NebulaIcons::cJoyConBody[1];
    const f32 cJcOutline = 0.12f;
    const s32 cJcMaxSide = 65532;  // the largest texture (TexMap's sizes are 16-bit, whole tiles): past it, a picture is a little magnified
    const s32 cJcBand = 16;  // rows painted at once (whole 4 x 4 tiles)
    const s32 cJcPictures = 2 * NebulaIcons::JoyConLooks;
    const s32 cJcOrder[NebulaIcons::JoyConLooks] = {NebulaIcons::JoyConShown, NebulaIcons::JoyConAway, NebulaIcons::JoyConHeld};
    const s32 cJcSteady = 3;  // a density asked for this many frames running before a set is painted for it

    // One density's pictures, every half in every look (painted in cJcOrder, both halves of a look in turn), in the
    // game's image.
    struct JoyConSet {
        u8* mBlock;  // the pictures' records, in the root arena
        u8* mTexels[2][NebulaIcons::JoyConLooks];
        Ui::TexMap mMaps[2][NebulaIcons::JoyConLooks];
        s32 mWidth;  // each picture's texels
        s32 mHeight;
        f32 mPixelsX;  // its pixels per unit
        f32 mPixelsY;
        s32 mNext;  // the picture being painted (cJcPictures: all are)
        s32 mRow;   // its rows painted
        s64 mSpent;  // nanoseconds
        s32 mCalls;
        u32 mBytes;  // mBlock's
    };
    JoyConSet sJoyConSets[2];
    s32 sJoyConShown = -1;  // the set whose pictures the screen shows, or -1
    s32 sJoyConWidth = 0;   // the density asked for, as each picture's texels (0: none yet)
    s32 sJoyConHeight = 0;
    f32 sJoyConPixelsX = 0.0f;
    f32 sJoyConPixelsY = 0.0f;
    s32 sJoyConAsked = 0;  // the frames running it has been asked for
    MR::GrowBuffer< Rgba > sJoyConBand;

    // Where a band of a half's picture is painted: pixels per unit on each axis, the pixels per unit an edge is smoothed
    // over, the body's place in the picture (units, centred) and the band's first row in it.
    struct JcFrame {
        f32 mPixelsX;
        f32 mPixelsY;
        f32 mEdge;
        f32 mLeft;
        f32 mTop;
        s32 mRow;
    };

    Rgba mix(const Rgba& rA, const Rgba& rB, f32 t) {
        const Rgba c = {rA.r + (rB.r - rA.r) * t, rA.g + (rB.g - rA.g) * t, rA.b + (rB.b - rA.b) * t, rA.a + (rB.a - rA.a) * t};
        return c;
    }

    Rgba shaded(const Rgba& rColour, f32 light) {
        const Rgba white = {1.0f, 1.0f, 1.0f, rColour.a};
        const Rgba black = {0.0f, 0.0f, 0.0f, rColour.a};
        return light >= 0.0f ? mix(rColour, white, light) : mix(rColour, black, -light);
    }

    // Every pixel of the band whose centre lies in units (u0, v0)-(u1, v1) of the half: coloured by `colour(u, v, d)`
    // where `distance(u, v)` (units, negative inside) puts it in the shape, anti-aliased over a pixel.
    template < typename Distance, typename Colour >
    void fillUnits(Canvas& rCanvas, const JcFrame& rFrame, f32 u0, f32 v0, f32 u1, f32 v1, Distance distance, Colour colour) {
        const f32 rowFirst = static_cast< f32 >(rFrame.mRow);
        const f32 rowEnd = static_cast< f32 >(rFrame.mRow + rCanvas.mHeight);
        const s32 x0 = static_cast< s32 >(NebulaUi::clamp((rFrame.mLeft + u0) * rFrame.mPixelsX - 1.0f, 0.0f, static_cast< f32 >(rCanvas.mWidth)));
        const s32 x1 = static_cast< s32 >(NebulaUi::clamp((rFrame.mLeft + u1) * rFrame.mPixelsX + 2.0f, 0.0f, static_cast< f32 >(rCanvas.mWidth)));
        const s32 y0 = static_cast< s32 >(NebulaUi::clamp((rFrame.mTop + v0) * rFrame.mPixelsY - 1.0f, rowFirst, rowEnd));
        const s32 y1 = static_cast< s32 >(NebulaUi::clamp((rFrame.mTop + v1) * rFrame.mPixelsY + 2.0f, rowFirst, rowEnd));
        for (s32 py = y0; py < y1; py++) {
            const f32 v = (py + 0.5f) / rFrame.mPixelsY - rFrame.mTop;
            for (s32 px = x0; px < x1; px++) {
                const f32 u = (px + 0.5f) / rFrame.mPixelsX - rFrame.mLeft;
                const f32 d = distance(u, v);
                const f32 cover = coverOf(d * rFrame.mEdge);
                if (cover > 0.0f) {
                    rCanvas.blend(px, py - rFrame.mRow, colour(u, v, d), cover);
                }
            }
        }
    }

    f32 circleDistance(f32 u, f32 v, f32 cu, f32 cv, f32 radius) {
        return __builtin_sqrtf((u - cu) * (u - cu) + (v - cv) * (v - cv)) - radius;
    }

    // A box centred on (cx, cy), `hx` x `hy` from its middle, its corners round `radius` (as Shape, for any corners).
    f32 boxDistance(f32 u, f32 v, f32 cx, f32 cy, f32 hx, f32 hy, f32 radius) {
        const Shape box = {cx, cy, hx, hy, radius};
        return box.distance(u, v);
    }

    // A half's shapes in `o`, units from its outer side (the left half's left, the right half's right) toward its rail.
    // Its body: a box whose outer corners are round (the top 6.3, the foot 8, more than half its width, as drawn) and
    // inner ones nearly square. Each corner's arc is centred `radius` in from both its sides, so it meets them where it
    // turns into them; within the square between that centre and the corner, the distance is the arc's.
    f32 bodyDistance(f32 o, f32 v) {
        const f32 w = cJcBodyWidth;
        const f32 h = cJcBodyHeight;
        const f32 dx = -o > o - w ? -o : o - w;
        const f32 dy = -v > v - h ? -v : v - h;
        f32 d = dx > 0.0f && dy > 0.0f ? __builtin_sqrtf(dx * dx + dy * dy) : (dx > dy ? dx : dy);
        const f32 inner = 0.25f;
        const f32 radii[4] = {6.3f, 8.0f, inner, inner};  // outer top, outer foot, inner top, inner foot
        for (s32 i = 0; i < 4; i++) {
            const f32 r = radii[i];
            const f32 cu = i < 2 ? r : w - r;
            const f32 cv = (i & 1) == 0 ? r : h - r;
            const bool zone = (i < 2 ? o < cu : o > cu) && ((i & 1) == 0 ? v < cv : v > cv);
            if (zone) {
                d = __builtin_sqrtf((o - cu) * (o - cu) + (v - cv) * (v - cv)) - r;
            }
        }
        return d;
    }

    // Its rail along the inner side, with its foot.
    f32 railDistance(f32 o, f32 v) {
        const f32 half = NebulaIcons::cJoyConRail * 0.5f;
        const f32 rail = boxDistance(o, v, cJcBodyWidth + half, 17.57f, half, 15.63f, 0.35f);
        const f32 foot = boxDistance(o, v, cJcBodyWidth + 0.88f, 32.9f, 0.5f, 0.7f, 0.25f);
        return rail < foot ? rail : foot;
    }

    // Its shoulder: a band over the top curve, outside the body, its ends cut square.
    f32 shoulderDistance(f32 o, f32 v) {
        const f32 d = bodyDistance(o, v);
        const f32 out = d - NebulaIcons::cJoyConShoulder;
        const f32 band = -d > out ? -d : out;
        const f32 end = o - (cJcBodyWidth - 2.07f);
        const f32 ends = v - 4.7f > end ? v - 4.7f : end;
        return band > ends ? band : ends;
    }

    void paintJoyCon(Canvas& rCanvas, const JcFrame& rFrame, s32 half, s32 look) {
        const bool left = half == 0;
        const bool shown = look != NebulaIcons::JoyConAway;
        const bool held = look == NebulaIcons::JoyConHeld;
        const Rgba body = rgba(shown ? NebulaIcons::cJoyConColours[half] : NEBULA_RGBA(0xD3, 0xD8, 0xE1, 0xFF));
        const Rgba outline = rgba(shown ? 0x1E2024FF : NEBULA_RGBA(0x8D, 0x93, 0x9E, 0xFF));
        const Rgba part = rgba(shown ? 0x43464BFF : 0xAAB0BAFF);  // the rail, the shoulder, the buttons
        const Rgba white = rgba(0xFFFFFFFF);
        // The half's own coordinates: `o` from its outer side.
        const auto outer = [left](f32 u) { return left ? u : cJcBodyWidth - u; };
        const f32 uMin = left ? -0.5f : -2.0f;
        const f32 uMax = left ? cJcBodyWidth + 2.0f : cJcBodyWidth + 0.5f;
        rCanvas.clear();
        // Held, the shoulder sits a little lower and thinner (clicked down).
        const f32 press = held ? 0.22f : 0.0f;
        const auto shoulderShape = [&](f32 u, f32 v) {
            return shoulderDistance(outer(u), v - press) + press * 0.5f;
        };
        const auto whole = [&](f32 u, f32 v) {
            const f32 o = outer(u);
            const f32 a = bodyDistance(o, v);
            const f32 b = railDistance(o, v);
            const f32 c = shoulderDistance(o, v);
            const f32 ab = a < b ? a : b;
            return ab < c ? ab : c;
        };
        // A soft shadow under the whole half, down and to the right.
        fillUnits(rCanvas, rFrame, uMin, -1.0f, uMax + 1.0f, cJcBodyHeight + 1.5f,
                  [&](f32 u, f32 v) { return whole(u - 0.35f, v - 0.45f) - 0.6f; },
                  [&](f32, f32, f32 d) {
                      Rgba c = rgba(0x1E2A44FF);
                      c.a = 0.2f * NebulaUi::clamp(-d / 1.2f, 0.0f, 1.0f);
                      return c;
                  });
        // A shape in a colour with its outline.
        const auto outlined = [&](f32 u0, f32 v0, f32 u1, f32 v1, auto distance, auto colour) {
            fillUnits(rCanvas, rFrame, u0, v0, u1, v1, distance,
                      [&](f32 u, f32 v, f32 d) { return d > -cJcOutline ? outline : colour(u, v, d); });
        };
        // The rail, the shoulder (dark grey; darker pressed), then the body: a highlight down its round side, a little
        // darker toward the rail.
        outlined(uMin, 1.5f, uMax, 34.0f, [&](f32 u, f32 v) { return railDistance(outer(u), v); },
                 [&](f32, f32, f32) { return part; });
        outlined(uMin, -1.0f, uMax, 6.5f, shoulderShape,
                 [&](f32, f32, f32) { return held ? shaded(part, -0.25f) : part; });
        outlined(0.0f, 0.0f, cJcBodyWidth, cJcBodyHeight, [&](f32 u, f32 v) { return bodyDistance(outer(u), v); },
                 [&](f32 u, f32 v, f32 d) {
                     const f32 o = outer(u);
                     const f32 shine = NebulaUi::clamp(1.0f - __builtin_fabsf(o - 1.7f) / 1.5f, 0.0f, 1.0f) *
                                       NebulaUi::clamp(-(d + cJcOutline) / 0.5f, 0.0f, 1.0f);
                     const f32 shade = NebulaUi::clamp((o - (cJcBodyWidth - 2.57f)) / 2.5f, 0.0f, 1.0f) * 0.07f;
                     return shaded(mix(body, white, shine * 0.16f), -shade - 0.03f * v / cJcBodyHeight);
                 });
        // A raised part: its shadow under it, its face lit from above.
        const auto raised = [&](f32 cu, f32 cv, f32 reach, auto distance, const Rgba& rFace) {
            fillUnits(rCanvas, rFrame, cu - reach, cv - reach, cu + reach + 0.3f, cv + reach + 0.3f,
                      [&](f32 u, f32 v) { return distance(u - 0.1f, v - 0.16f) - 0.05f; },
                      [&](f32, f32, f32) {
                          Rgba c = rgba(0x000000FF);
                          c.a = 0.22f;
                          return c;
                      });
            outlined(cu - reach, cv - reach, cu + reach, cv + reach, distance,
                     [&, cv, reach](f32, f32 v, f32) { return shaded(rFace, 0.1f * (cv - v) / reach); });
        };
        // The stick: its ring and its cap (the stick and the buttons a little toward the outer side, as drawn).
        const f32 middle = cJcBodyWidth * 0.5f + (left ? 0.335f : -0.385f);
        const f32 su = middle;
        const f32 sv = left ? 9.58f : 19.66f;
        raised(su, sv, 2.9f, [=](f32 u, f32 v) { return circleDistance(u, v, su, sv, 2.88f); }, part);
        outlined(su - 2.3f, sv - 2.3f, su + 2.3f, sv + 2.3f,
                 [=](f32 u, f32 v) { return circleDistance(u, v, su, sv, 2.27f); },
                 [&](f32 u, f32 v, f32) {
                     const f32 t = NebulaUi::clamp((u - su + v - sv) / 4.5f + 0.5f, 0.0f, 1.0f);
                     return shaded(part, 0.08f - 0.14f * t);
                 });
        // Four plain buttons: the direction buttons on the left, the face buttons on the right.
        const f32 gu = middle;
        const f32 gv = left ? 20.0f : 9.41f;
        const f32 du[4] = {0.0f, 0.0f, -1.0f, 1.0f};
        const f32 dv[4] = {-1.0f, 1.0f, 0.0f, 0.0f};
        for (s32 i = 0; i < 4; i++) {
            const f32 cu = gu + du[i] * 2.77f;
            const f32 cv = gv + dv[i] * 2.77f;
            raised(cu, cv, 1.3f, [=](f32 u, f32 v) { return circleDistance(u, v, cu, cv, 1.3f); }, part);
        }
        if (left) {
            // Minus, and Capture (a rounded square), placed from the rail.
            const f32 w = cJcBodyWidth;
            raised(w - 1.94f, 3.65f, 1.4f, [w](f32 u, f32 v) { return segmentDistance(u, v, w - 2.91f, 3.65f, w - 0.97f, 3.65f) - 0.33f; },
                   part);
            raised(w - 3.65f, 27.1f, 1.2f, [w](f32 u, f32 v) { return boxDistance(u, v, w - 3.65f, 27.1f, 1.05f, 1.05f, 0.33f); },
                   part);
        } else {
            // Plus, and HOME (a round button).
            raised(1.94f, 3.65f, 1.4f,
                   [](f32 u, f32 v) {
                       const f32 a = segmentDistance(u, v, 0.97f, 3.65f, 2.91f, 3.65f);
                       const f32 b = segmentDistance(u, v, 1.94f, 2.68f, 1.94f, 4.62f);
                       return (a < b ? a : b) - 0.33f;
                   },
                   part);
            raised(3.6f, 26.6f, 1.25f, [](f32 u, f32 v) { return circleDistance(u, v, 3.6f, 26.6f, 1.2f); }, part);
        }
    }

    // Set `index` made ready for the density asked for, its pictures unpainted records (each a multiple of 8 bytes, the texture record's widest member).
    void startJoyConSet(s32 index) {
        JoyConSet& rSet = sJoyConSets[index];
        // The pictures of the density before are given up once the new block is taken: their textures first, which the
        // renderer frees once the frames that drew them are done (its frame fence), then their memory, which no frame
        // reads (P-216).
        u8* const pOld = rSet.mBlock;
        const u32 oldBytes = rSet.mBytes;
        memset(&rSet, 0, sizeof(rSet));
        const u32 bytes = (NEBULA_TEXTURE_HEADER + static_cast< u32 >(sJoyConWidth * sJoyConHeight * 4) + 7u) & ~7u;
        rSet.mBlock = static_cast< u8* >(NebulaArena::alloc(bytes * cJcPictures, 16, NebulaArena::root()));
        rSet.mBytes = bytes * cJcPictures;
        if (pOld != nullptr) {
            RenderTexture::forget(reinterpret_cast< uintptr_t >(pOld), reinterpret_cast< uintptr_t >(pOld) + oldBytes);
            NebulaArena::free(pOld, NebulaArena::root());
        }
        for (s32 i = 0; i < cJcPictures; i++) {
            u8* pRecord = rSet.mBlock + bytes * i;
            initRecord(pRecord, sJoyConWidth, sJoyConHeight);
            rSet.mTexels[i % 2][cJcOrder[i / 2]] = pRecord;
        }
        rSet.mWidth = sJoyConWidth;
        rSet.mHeight = sJoyConHeight;
        rSet.mPixelsX = sJoyConPixelsX;
        rSet.mPixelsY = sJoyConPixelsY;
    }

    // The next band of rows of the set's picture being painted, painted and encoded; the picture ready once its last.
    void paintJoyConBand(JoyConSet& rSet) {
        const s32 half = rSet.mNext % 2;
        const s32 look = cJcOrder[rSet.mNext / 2];
        const s32 rows = rSet.mHeight - rSet.mRow < cJcBand ? rSet.mHeight - rSet.mRow : cJcBand;
        Canvas canvas = {sJoyConBand.room(static_cast< u32 >(rSet.mWidth * rows)), rSet.mWidth, rows};
        const JcFrame frame = {rSet.mPixelsX,
                               rSet.mPixelsY,
                               rSet.mPixelsX < rSet.mPixelsY ? rSet.mPixelsX : rSet.mPixelsY,
                               (rSet.mWidth / rSet.mPixelsX - cJcBodyWidth) * 0.5f,
                               (rSet.mHeight / rSet.mPixelsY - cJcBodyHeight) * 0.5f,
                               rSet.mRow};
        paintJoyCon(canvas, frame, half, look);
        u8* pRecord = rSet.mTexels[half][look];
        paintInto(canvas, pRecord, rSet.mWidth, 0, rSet.mRow);
        rSet.mRow += rows;
        if (rSet.mRow < rSet.mHeight) {
            return;
        }
        Ui::TexMap& rMap = rSet.mMaps[half][look];
        rMap.SetImage(pRecord);
        rMap.SetSize(static_cast< u16 >(rSet.mWidth), static_cast< u16 >(rSet.mHeight));
        rMap.SetTexelFormat(Ui::TexMap::TEXEL_RGBA8);
        rMap.SetWrapMode(NEBULA_WRAP_CLAMP, NEBULA_WRAP_CLAMP);
        rMap.SetMipMap(false);
        rMap.SetFilter(NEBULA_FILTER_LINEAR, NEBULA_FILTER_LINEAR);
        rMap.SetLOD(0.0f, 0.0f);
        rSet.mNext++;
        rSet.mRow = 0;
    }

    // The IconAButton layout's pictures of A draw our icons in their place, or their own again.
    void swapPictures(LayoutManager* pManager, bool ours) {
        const Ui::Layout::Order& rOrder = pManager->mLayout->GetOrder();
        for (u32 i = 0; i < rOrder.mNum; i++) {
            Ui::Picture* const pPicture = Ui::PaneCast< Ui::Picture >(rOrder.mPanes[i]);
            Ui::Material* const pMaterial = pPicture != nullptr ? pPicture->GetMaterial() : nullptr;
            for (u32 t = 0; pMaterial != nullptr && t < pMaterial->GetTextureNum(); t++) {
                const s32 k = aButtonPictureOf(pMaterial->GetTexMapAry()[t].GetName());
                if (k >= 0) {
                    pPicture->mpGlyph = ours ? &sPictures[k] : nullptr;
                }
            }
        }
    }
};  // namespace

namespace NebulaIcons {
    void init() {
        if (sFontState != FontUnread) {
            return;
        }
        sFontState = install();
        if (sFontState == FontUnread) {
            nebula_log("NebulaIcons: the picture font is not loaded; its icons stay the game's\n");
            sFontState = FontUnusable;
        }
    }

    void update() {
        NebulaButtonIcons now;
        memset(&now, 0, sizeof(now));
        NebulaHost::buttonIcons(&now);
        // The Wii Remote's pictures follow the remote even when the icons cannot be drawn.
        sShown.wii_remote = now.wii_remote;
        if (sFontState != FontReady || memcmp(&now, &sShown, sizeof(now)) == 0) {
            return;
        }
        const bool keyboard = now.style == NEBULA_ICON_STYLE_KEYBOARD;
        const s32 family = keyboard ? cFamilies
                                    : now.style >= NEBULA_ICON_STYLE_XBOX && now.style <= NEBULA_ICON_STYLE_PLAYSTATION ? now.style - 1 : -1;
        if (keyboard) {
            followKeys(now.layout, now.pad_keys, now.other);
        }
        for (s32 i = 0; i < NEBULA_BUTTON_ICONS; i++) {
            *sFont.mSlot[i] =
                keyboard ? keyboardGlyph(i, now.glyphs[i], now.places[i]) : shownGlyph(family, i, now.glyphs[i], now.places[i], now.model);
        }
        // The spin's input (F-001): a key with a cell of its own, or a button with this family's icon; else the remote.
        sSpinShown = false;
        Ui::GlyphIndex spin = remoteGlyph();
        if (keyboard && now.spin_glyph == NEBULA_ICON_KEY && now.spin_place < NEBULA_KEYS && keyHasCell(now.spin_place)) {
            spin = glyphOf(keyIcon(now.spin_place));
            sSpinShown = true;
        } else if (!keyboard && family >= 0 && now.spin_glyph != NEBULA_ICON_KEEP) {
            const s32 slot = atlasSlot(now.spin_glyph, now.spin_place, now.model);
            if (slot >= 0 && sFont.mIcons[familyIcon(family, slot)].rowNum != 0) {
                spin = glyphOf(familyIcon(family, slot));
                sSpinShown = true;
            }
        }
        *sFont.mSpinSlot = spin;
        // The A bubble's two frames, as the font's A.
        sPicturesShown = family >= 0 && (keyboard ? now.glyphs[0] == NEBULA_ICON_KEY : now.glyphs[0] != NEBULA_ICON_KEEP);
        for (s32 k = 0; k < 2 && sPicturesShown; k++) {
            makePicture(k, family, now);
        }
        sShown = now;
    }

    bool wiiRemoteInUse() {
        return sShown.wii_remote != 0;
    }

    u16 spinCode() {
        return sFontState == FontReady && sSpinShown && sShown.wii_remote == 0 ? cSpinCode : 0;
    }

    u16 keyCode(s32 key) {
        if (sFontState != FontReady || key < 0 || key >= NEBULA_KEYS) {
            return 0;
        }
        const bool keyboard = sShown.style == NEBULA_ICON_STYLE_KEYBOARD;
        followKeys(keyboard ? sShown.layout : nullptr, keyboard ? sShown.pad_keys : nullptr, keyboard ? sShown.other : nullptr);
        return static_cast< u16 >(cKeyCodeFirst + key);
    }

    void setJoyConDensity(f32 pixelsX, f32 pixelsY) {
        const f32 width = cJoyConBox[0] * pixelsX;
        const f32 height = cJoyConBox[1] * pixelsY;
        if (!(width >= 4.0f && height >= 4.0f)) {
            return;
        }
        f32 fit = cJcMaxSide / width < cJcMaxSide / height ? cJcMaxSide / width : cJcMaxSide / height;
        fit = fit < 1.0f ? fit : 1.0f;
        // Whole 4 x 4 tiles: a picture's few extra texels widen its box a little (joyConPictureSize), at the density.
        const s32 w = (static_cast< s32 >(__builtin_ceilf(width * fit)) + 3) & ~3;
        const s32 h = (static_cast< s32 >(__builtin_ceilf(height * fit)) + 3) & ~3;
        sJoyConAsked = w == sJoyConWidth && h == sJoyConHeight ? sJoyConAsked + 1 : 1;
        sJoyConWidth = w;
        sJoyConHeight = h;
        sJoyConPixelsX = pixelsX * fit;
        sJoyConPixelsY = pixelsY * fit;
    }

    bool paintJoyConAhead(u32 budgetMicros) {
        const auto asked = [](const JoyConSet& rSet) { return rSet.mWidth == sJoyConWidth && rSet.mHeight == sJoyConHeight; };
        if (sJoyConWidth == 0 || (sJoyConShown >= 0 && asked(sJoyConSets[sJoyConShown]))) {
            return false;
        }
        const s32 index = sJoyConShown == 0 ? 1 : 0;
        JoyConSet& rSet = sJoyConSets[index];
        const s64 start = NebulaClock::nowNs();
        if (!asked(rSet)) {
            // A density settles over a few frames (the 2D layer's scale follows the window). The set painted over is not
            // shown: its textures go at the renderer's frame fence (startJoyConSet).
            if (sJoyConAsked < cJcSteady) {
                return true;
            }
            startJoyConSet(index);
        }
        // A set painted before (the window back at an earlier size) is complete: there is nothing to paint, it is shown.
        while (rSet.mNext < cJcPictures) {
            paintJoyConBand(rSet);
            if ((NebulaClock::nowNs() - start) / 1000 >= budgetMicros) {
                break;
            }
        }
        rSet.mSpent += NebulaClock::nowNs() - start;
        rSet.mCalls++;
        if (rSet.mNext < cJcPictures) {
            return true;
        }
        nebula_log("NebulaIcons: Joy-Con pictures %d x %d painted in %d us over %d frames\n", static_cast< int >(rSet.mWidth),
                 static_cast< int >(rSet.mHeight), static_cast< int >(rSet.mSpent / 1000),
                 static_cast< int >(rSet.mCalls));
        sJoyConShown = index;
        return false;
    }

    Ui::TexMap* joyConPicture(s32 half, s32 look) {
        return sJoyConShown >= 0 ? &sJoyConSets[sJoyConShown].mMaps[half][look] : nullptr;
    }

    void joyConPictureSize(f32* pWidth, f32* pHeight) {
        const JoyConSet* pSet = sJoyConShown >= 0 ? &sJoyConSets[sJoyConShown] : nullptr;
        *pWidth = pSet != nullptr ? pSet->mWidth / pSet->mPixelsX : cJoyConBox[0];
        *pHeight = pSet != nullptr ? pSet->mHeight / pSet->mPixelsY : cJoyConBox[1];
    }

    void drawWithIcons(const LayoutActor* pActor) {
        LayoutManager* pManager = pActor->getLayoutManager();
        const bool ours = sPicturesShown && pManager != nullptr && pManager->mLayout != nullptr;
        if (ours) {
            swapPictures(pManager, true);
        }
        pActor->LayoutActor::draw();
        // The game's own pictures back: its animation and the next frame see the layout as it was.
        if (ours) {
            swapPictures(pManager, false);
        }
    }
};  // namespace NebulaIcons
