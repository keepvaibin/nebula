#include "Game/Ui/GlyphInk.hpp"
#include <nebula_cooked_texture.h>

namespace Ui {
    namespace {
        // A glyph's picture in its sheet's own texels.
        struct Picture {
            const NebulaTexture* pRecord;
            const Glyph* pGlyph;
            f32 scaleX;  // texels a font pixel of the sheet
            f32 scaleY;
            s32 x0;
            s32 y0;
            s32 x1;
            s32 y1;
            InkPart part;

            const u8* texel(s32 x, s32 y, u32 bytes) const {
                return reinterpret_cast< const u8* >(pRecord) + NEBULA_TEXTURE_HEADER +
                       (static_cast< size_t >(y) * pRecord->width + static_cast< size_t >(x)) * bytes;
            }

            // The ink at a texel, 0-255, as font_text.hlsl takes it; outside the cell nothing is drawn.
            s32 ink(s32 x, s32 y) const {
                if (x < x0 || x >= x1 || y < y0 || y >= y1) {
                    return 0;
                }
                switch (pRecord->layout) {
                case NEBULA_TEXTURE_L8:
                    return *texel(x, y, 1);
                case NEBULA_TEXTURE_LA8:
                    // Letters with a ring: the letter's field in the light, the whole's in alpha. A picture's ink is its alpha.
                    return texel(x, y, 2)[part == INK_LETTER && pGlyph->fieldRange != 0 ? 0 : 1];
                default: {
                    const u8* const pTexel = texel(x, y, 4);
                    const bool dark = pTexel[0] < 96 && pTexel[1] < 96 && pTexel[2] < 96;
                    // A picture in colours has its ring drawn dark.
                    return part == INK_LETTER && pGlyph->sheetKind == SHEET_COLOUR && dark ? 0 : pTexel[3];
                }
                }
            }

            s32 edge() const {
                return pGlyph->fieldRange != 0 ? 128 : 64;
            }

            // From an outside texel's centre toward an inside one's, a texel apart: where the edge is.
            f32 cross(s32 outside, s32 inside) const {
                return pGlyph->fieldRange != 0 && inside > outside
                           ? static_cast< f32 >(edge() - outside) / static_cast< f32 >(inside - outside)
                           : 0.5f;
            }
        };

        s32 whole(f32 value) {
            return static_cast< s32 >(value + 0.5f);
        }

        bool look(const Glyph& rGlyph, InkPart part, Picture* pOut) {
            const NebulaTexture* const pRecord = rGlyph.pTexture != nullptr ? nebula_texture_record(rGlyph.pTexture) : nullptr;
            if (rGlyph.pIcon != nullptr || pRecord == nullptr || rGlyph.texWidth == 0 || rGlyph.texHeight == 0 || rGlyph.widths.glyphWidth <= 0.0f ||
                rGlyph.height == 0 ||
                (pRecord->layout != NEBULA_TEXTURE_L8 && pRecord->layout != NEBULA_TEXTURE_LA8 && pRecord->layout != NEBULA_TEXTURE_RGBA8)) {
                return false;
            }
            Picture& r = *pOut;
            r.pRecord = pRecord;
            r.pGlyph = &rGlyph;
            r.part = part;
            r.scaleX = static_cast< f32 >(pRecord->width) / static_cast< f32 >(rGlyph.texWidth);
            r.scaleY = static_cast< f32 >(pRecord->height) / static_cast< f32 >(rGlyph.texHeight);
            r.x0 = whole(rGlyph.cellX * r.scaleX);
            r.y0 = whole(rGlyph.cellY * r.scaleY);
            r.x1 = whole((rGlyph.cellX + rGlyph.widths.glyphWidth) * r.scaleX);
            r.y1 = whole(static_cast< f32 >(rGlyph.cellY + rGlyph.height) * r.scaleY);
            r.x1 = r.x1 > static_cast< s32 >(pRecord->width) ? static_cast< s32 >(pRecord->width) : r.x1;
            r.y1 = r.y1 > static_cast< s32 >(pRecord->height) ? static_cast< s32 >(pRecord->height) : r.y1;
            return r.x1 > r.x0 && r.y1 > r.y0;
        }
    }  // namespace

    bool glyphInk(const Glyph& rGlyph, InkPart part, InkBox* pBox) {
        if (rGlyph.pIcon != nullptr) {
            // An icon's box is its shapes'.
            f32 box[4];
            if (!rGlyph.pIcon->bounds(box)) {
                return false;
            }
            pBox->left = box[0] * rGlyph.scale;
            pBox->top = box[1] * rGlyph.scale;
            pBox->right = box[2] * rGlyph.scale;
            pBox->bottom = box[3] * rGlyph.scale;
            return true;
        }
        Picture p;
        if (!look(rGlyph, part, &p)) {
            return false;
        }
        const s32 edge = p.edge();
        f32 left = 1e9f;
        f32 right = -1e9f;
        f32 top = 1e9f;
        f32 bottom = -1e9f;
        for (s32 y = p.y0; y < p.y1; y++) {
            for (s32 x = p.x0; x < p.x1; x++) {
                const s32 ink = p.ink(x, y);
                if (ink < edge) {
                    continue;
                }
                const f32 cx = static_cast< f32 >(x) + 0.5f;
                const f32 cy = static_cast< f32 >(y) + 0.5f;
                s32 next = p.ink(x - 1, y);
                if (next < edge) {
                    const f32 at = cx - 1.0f + p.cross(next, ink);
                    left = at < left ? at : left;
                }
                next = p.ink(x + 1, y);
                if (next < edge) {
                    const f32 at = cx + 1.0f - p.cross(next, ink);
                    right = at > right ? at : right;
                }
                next = p.ink(x, y - 1);
                if (next < edge) {
                    const f32 at = cy - 1.0f + p.cross(next, ink);
                    top = at < top ? at : top;
                }
                next = p.ink(x, y + 1);
                if (next < edge) {
                    const f32 at = cy + 1.0f - p.cross(next, ink);
                    bottom = at > bottom ? at : bottom;
                }
            }
        }
        if (right <= left || bottom <= top) {
            return false;
        }
        // Within the drawn cell, in the glyph's pixels.
        left = left < static_cast< f32 >(p.x0) ? static_cast< f32 >(p.x0) : left;
        top = top < static_cast< f32 >(p.y0) ? static_cast< f32 >(p.y0) : top;
        right = right > static_cast< f32 >(p.x1) ? static_cast< f32 >(p.x1) : right;
        bottom = bottom > static_cast< f32 >(p.y1) ? static_cast< f32 >(p.y1) : bottom;
        pBox->left = (left / p.scaleX - static_cast< f32 >(rGlyph.cellX)) * rGlyph.scale;
        pBox->right = (right / p.scaleX - static_cast< f32 >(rGlyph.cellX)) * rGlyph.scale;
        pBox->top = (top / p.scaleY - static_cast< f32 >(rGlyph.cellY)) * rGlyph.scale;
        pBox->bottom = (bottom / p.scaleY - static_cast< f32 >(rGlyph.cellY)) * rGlyph.scale;
        return true;
    }

    f32 glyphStroke(const Glyph& rGlyph) {
        InkBox box;
        Picture p;
        if (!glyphInk(rGlyph, INK_LETTER, &box) || !look(rGlyph, INK_LETTER, &p)) {
            return 0.0f;
        }
        const f32 top = (box.top / rGlyph.scale + static_cast< f32 >(rGlyph.cellY)) * p.scaleY;
        const f32 bottom = (box.bottom / rGlyph.scale + static_cast< f32 >(rGlyph.cellY)) * p.scaleY;
        const f32 tenth = (bottom - top) * 0.1f;
        // Widths in quarters of a texel, counted: their middle one is the stroke's.
        u16 counts[512] = {};
        const u32 most = sizeof(counts) / sizeof(counts[0]) - 1;
        u32 rows = 0;
        const s32 edge = p.edge();
        for (s32 y = whole(top + tenth); y < whole(bottom - tenth); y++) {
            f32 from = -1.0f;
            for (s32 x = p.x0; x <= p.x1; x++) {
                const s32 before = p.ink(x - 1, y);
                const s32 ink = p.ink(x, y);
                if (from < 0.0f && before < edge && ink >= edge) {
                    from = static_cast< f32 >(x) - 0.5f + p.cross(before, ink);
                } else if (from >= 0.0f && before >= edge && ink < edge) {
                    const u32 width = static_cast< u32 >((static_cast< f32 >(x) + 0.5f - p.cross(ink, before) - from) * 4.0f + 0.5f);
                    counts[width < most ? width : most]++;
                    rows++;
                    break;
                }
            }
        }
        u32 seen = 0;
        for (u32 width = 0; rows != 0 && width <= most; width++) {
            seen += counts[width];
            if (seen * 2 >= rows) {
                return static_cast< f32 >(width) * 0.25f / p.scaleX * rGlyph.scale;
            }
        }
        return 0.0f;
    }

    bool glyphColour(const Glyph& rGlyph, f32 from, f32 to, u8 least, f32 (&rColour)[3]) {
        InkBox box;
        Picture p;
        if (!glyphInk(rGlyph, INK_LETTER, &box) || !look(rGlyph, INK_LETTER, &p) || p.pRecord->layout != NEBULA_TEXTURE_RGBA8) {
            return false;
        }
        const f32 top = (box.top / rGlyph.scale + static_cast< f32 >(rGlyph.cellY)) * p.scaleY;
        const f32 height = (box.bottom - box.top) / rGlyph.scale * p.scaleY;
        u64 sums[3] = {};
        u64 count = 0;
        for (s32 y = whole(top + height * from); y < whole(top + height * to) && y < p.y1; y++) {
            for (s32 x = p.x0; x < p.x1; x++) {
                const u8* const pTexel = p.texel(x, y, 4);
                if (pTexel[3] < 192 || (pTexel[0] < least && pTexel[1] < least && pTexel[2] < least)) {
                    continue;
                }
                u32 low = pTexel[0] < pTexel[1] ? pTexel[0] : pTexel[1];
                u32 high = pTexel[0] > pTexel[1] ? pTexel[0] : pTexel[1];
                low = pTexel[2] < low ? pTexel[2] : low;
                high = pTexel[2] > high ? pTexel[2] : high;
                const u32 weight = high - low + 1;
                for (u32 c = 0; c < 3; c++) {
                    sums[c] += pTexel[c] * weight;
                }
                count += weight;
            }
        }
        if (count == 0) {
            return false;
        }
        for (u32 c = 0; c < 3; c++) {
            rColour[c] = static_cast< f32 >(sums[c]) / static_cast< f32 >(count);
        }
        return true;
    }
}  // namespace Ui
