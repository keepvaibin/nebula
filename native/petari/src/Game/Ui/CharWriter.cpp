#include "Game/Ui/CharWriter.hpp"
#include "Game/Render/RenderTexture.hpp"
#include "Game/Render/TypedDraw.hpp"
#include "Game/Render/FrameList.hpp"
#include "Game/Ui/UiCommon.hpp"
#include "Game/Ui/Font.hpp"
#include "Game/Util/Array.hpp"

namespace {
    // The text writer's state while a writer of lists draws text (G3.6: each its own, Frame::local).
    struct WriterState {
        // The writer's native material (runtime/src/render/materials/font_text.hlsl) as Setup set it, with the glyph sheet
        // LoadTexture binds. Blended by alpha, no depth, no culling.
        SiteMaterial mMaterial;
        // The run of glyphs not yet sent: one sheet, one material, one matrix, one instance per glyph
        // (runtime/src/render/materials/glyph_instances.hlsl). A glyph's quad blends over the ones before it in the run as it
        // would over a draw before it, so a run draws what a draw a glyph drew.
        MR::GrowBuffer< NebulaGlyphInstance > mRun;
        u32 mRunGlyphs;
        // The rows of the run's icons (Ui::IconInk), listed after its glyphs.
        struct IconRow {
            f32 values[4];
        };
        MR::GrowBuffer< IconRow > mIconRows;
        u32 mIconRowNum;
        f32 mRunMtx[3][4];
    };

    WriterState& drawerState() {
        return Frame::local< WriterState >(Frame::Local_TextWriter);
    }


    void SendRun() {
        WriterState& rLocal = drawerState();
        if (rLocal.mRunGlyphs == 0) {
            return;
        }
        u32 first;
        const u32 glyphRows = rLocal.mRunGlyphs * static_cast< u32 >(sizeof(NebulaGlyphInstance) / 16);
        for (u32 i = 0; rLocal.mIconRowNum != 0 && i < rLocal.mRunGlyphs; i++) {
            // An icon names its rows from the run's first (glyph_instances.hlsl).
            rLocal.mRun[i].s0 += static_cast< f32 >(glyphRows);
        }
        u8* const pRows = static_cast< u8* >(FrameRing::instanceRows(glyphRows + rLocal.mIconRowNum, &first));
        memcpy(pRows, rLocal.mRun.mItems, rLocal.mRunGlyphs * sizeof(NebulaGlyphInstance));
        if (rLocal.mIconRowNum != 0) {
            memcpy(pRows + glyphRows * 16, rLocal.mIconRows.mItems, rLocal.mIconRowNum * 16);
        }
        TypedDraw site = TypedDraw::eyeSpace(rLocal.mMaterial, rLocal.mRunMtx);
        site.drawGlyphs(first, rLocal.mRunGlyphs);
        rLocal.mRunGlyphs = 0;
        rLocal.mIconRowNum = 0;
    }

    // The next glyph's instance; the run is sent first when the matrix moved. The glyph's plane z is the
    // matrix's: its translation moved along the third column (z 0 leaves it as it is).
    NebulaGlyphInstance* RunGlyph(const f32 (*pMtx)[4], f32 z) {
        WriterState& rLocal = drawerState();
        f32 mtx[3][4];
        for (u32 r = 0; r < 3; r++) {
            mtx[r][0] = pMtx[r][0];
            mtx[r][1] = pMtx[r][1];
            mtx[r][2] = pMtx[r][2];
            mtx[r][3] = pMtx[r][3] + pMtx[r][2] * z;
        }
        if (rLocal.mRunGlyphs != 0) {
            bool same = true;
            for (u32 i = 0; same && i < 12; i++) {
                same = __builtin_bit_cast(u32, (&mtx[0][0])[i]) == __builtin_bit_cast(u32, (&rLocal.mRunMtx[0][0])[i]);
            }
            if (!same) {
                SendRun();
            }
        }
        if (rLocal.mRunGlyphs == 0) {
            memcpy(rLocal.mRunMtx, mtx, sizeof(rLocal.mRunMtx));
        }
        NebulaGlyphInstance* const pRun = rLocal.mRun.room(rLocal.mRunGlyphs + 1);
        return &pRun[rLocal.mRunGlyphs++];
    }

    u32 ColorWord(Color8 color) {
        return static_cast< u32 >(color.r) << 24 | static_cast< u32 >(color.g) << 16 | static_cast< u32 >(color.b) << 8 | color.a;
    }

    // `range`: the font's distance range in sheet texels, 0 for sheets that are images.
    // How a glyph's sheet is drawn, the part of font_text.hlsl's constants the glyph decides.
    struct SheetForm {
        f32 params[4];  // an intensity font; its distance range, 0 a picture; how far the letter grows; its ring
        f32 form[4];    // 1 fields made from outlines, 2 icons of shapes; the sheet's width and height; what its quad is widened by
    };

    void SetForm(WriterState& rLocal, const SheetForm& rForm) {
        memcpy(rLocal.mMaterial.constants + 8, &rForm, sizeof(rForm));
    }

    void SetupMaterial(Color8 min, Color8 max, bool intensity, u8 range) {
        WriterState& rLocal = drawerState();
        SendRun();
        rLocal.mMaterial.init(NEBULA_SHADER_FONT_TEXT, SiteMaterial::BLEND_ALPHA, NEBULA_COMPARE_ALWAYS, false,
                           NEBULA_CULL_NONE);
        rLocal.mMaterial.mState.depth_test = 0;
        rLocal.mMaterial.mState.depth_func = NEBULA_COMPARE_NEVER;
        rLocal.mMaterial.setColor(0, min.r, min.g, min.b, min.a);
        rLocal.mMaterial.setColor(4, max.r, max.g, max.b, max.a);
        SetForm(rLocal, SheetForm{{intensity ? 1.0f : 0.0f, static_cast< f32 >(range), 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f}});
    }

    // The material as Setup chooses it for a font whose sheets are the glyph's (a mod font's fallback glyph and a letter
    // drawn from its outline come from another): when it differs from the run's, the run so far is sent first.
    void UseSheet(const Ui::Glyph& glyph, bool mapped) {
        WriterState& rLocal = drawerState();
        bool intensity = false;
        u8 range = glyph.fieldRange;
        if (!mapped) {
            intensity = glyph.sheetKind == Ui::SHEET_INTENSITY;
            range = glyph.sheetKind == Ui::SHEET_COLOUR ? 0 : range;
        }
        SheetForm want = {{intensity ? 1.0f : 0.0f, static_cast< f32 >(range), 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f}};
        if (glyph.pIcon != nullptr) {
            want = SheetForm{{0.0f, 0.0f, 0.0f, 0.0f}, {2.0f, 0.0f, 0.0f, 0.0f}};
        } else if (glyph.sheetKind == Ui::SHEET_FIELDS) {
            want.params[2] = glyph.grow;
            want.params[3] = glyph.ring;
            want.form[0] = 1.0f;
            want.form[1] = static_cast< f32 >(glyph.texWidth);
            want.form[2] = static_cast< f32 >(glyph.texHeight);
            // The field ends half its range outside the outline, at its cell's edge: ink past that, and the pixel its
            // edge takes, need a wider quad.
            const f32 past = glyph.grow + glyph.ring + 1.0f - static_cast< f32 >(range) * 0.5f;
            want.form[3] = glyph.ring > 0.0f && past > 0.0f ? past : 0.0f;
        }
        if (memcmp(rLocal.mMaterial.constants + 8, &want, sizeof(want)) != 0) {
            SendRun();
            SetForm(rLocal, want);
        }
    }

    // A colour of the text times the glyph's own there.
    u32 TintedWord(Color8 color, Color8 tint) {
        return ColorWord(Color8(static_cast< u8 >(color.r * tint.r / 255), static_cast< u8 >(color.g * tint.g / 255),
                                static_cast< u8 >(color.b * tint.b / 255), color.a));
    }

    // What a glyph's instance takes from its sheet: its cell's corners in the sheet's own size (source pixels: a distance
    // sheet's texels are finer, its coordinates the same), or an icon's rows, their number and its size.
    void SetSource(NebulaGlyphInstance* pInstance, const Ui::Glyph& rGlyph) {
        if (rGlyph.pIcon != nullptr) {
            WriterState& rLocal = drawerState();
            const Ui::Icon& rIcon = *rGlyph.pIcon;
            WriterState::IconRow* const pRows = rLocal.mIconRows.room(rLocal.mIconRowNum + rIcon.rowNum);
            memcpy(pRows + rLocal.mIconRowNum, rIcon.pRows, rIcon.rowNum * sizeof(WriterState::IconRow));
            // The text's colour mapping, as a picture glyph takes it (Setup put it in the material's first two colours).
            const f32* const pMapping = rLocal.mMaterial.constants + 0;
            f32 rMin[4];
            f32 rMax[4];
            memcpy(rMin, pMapping, sizeof(rMin));
            memcpy(rMax, pMapping + 4, sizeof(rMax));
            Ui::mapIconColours(reinterpret_cast< f32(*)[4] >(pRows + rLocal.mIconRowNum), rIcon.rowNum, rIcon.layerNum, rMin, rMax);
            pInstance->s0 = static_cast< f32 >(rLocal.mIconRowNum);
            pInstance->t0 = static_cast< f32 >(rIcon.layerNum);
            pInstance->s1 = rIcon.width;
            pInstance->t1 = rIcon.height;
            rLocal.mIconRowNum += rIcon.rowNum;
            return;
        }
        const f32 sheetWidth = static_cast< f32 >(rGlyph.texWidth);
        const f32 sheetHeight = static_cast< f32 >(rGlyph.texHeight);
        pInstance->s0 = rGlyph.cellX / sheetWidth;
        pInstance->t0 = rGlyph.cellY / sheetHeight;
        pInstance->s1 = (rGlyph.cellX + rGlyph.widths.glyphWidth) / sheetWidth;
        pInstance->t1 = (rGlyph.cellY + rGlyph.height) / sheetHeight;
    }
};  // namespace

namespace Ui {
    CharWriter::LoadingTexture CharWriter::mLoadingTexture;
    GlyphRecorder* CharWriter::sGlyphRecorder = nullptr;

    CharWriter::CharWriter() : mAlpha(255), mIsWidthFixed(false), mFixedWidth(0), mFont(NULL), mIsSilent(false) {
        mLoadingTexture.Reset();
        ResetColorMapping();
        SetGradationMode(GRADMODE_NONE);
        SetTextColor(0xFFFFFFFFu);
        SetScale(1, 1);
        SetCursor(0, 0, 0);
    }

    void CharWriter::LoadTexture(const Glyph& glyph, u8 slot) {
        // An icon of shapes made without a font (AssistMarks' comet badges and clear pointer) has no sheet: the shader
        // draws its rows (form.x 2) and reads no texture, so the slot keeps what it holds.
        if (glyph.pSheet == nullptr) {
            return;
        }
        WriterState& rLocal = drawerState();
        LoadingTexture loadInfo;

        loadInfo.slot = slot;
        loadInfo.texture = glyph.pTexture;

        if (loadInfo != mLoadingTexture) {
            SendRun();
            // The sheet as its font set it up: the sampler decided at load, the id found again only when the
            // renderer's textures moved (P-155).
            const GlyphSheet& rSheet = *glyph.pSheet;
            const u32 generation = RenderTexture::generation();
            if (rSheet.generation != generation) {
                rSheet.id = RenderTexture::idOf(rSheet.site.mImage);
                rSheet.generation = generation;
            }
            rLocal.mMaterial.setTextureId(slot, rSheet.id, rSheet.site);

            mLoadingTexture = loadInfo;
        }
    }

    CharWriter::~CharWriter() {
    }

    void CharWriter::SetupVertexFormat() {
    }

    void CharWriter::EndRun() {
        SendRun();
    }

    void CharWriter::Setup() {
        if (mIsSilent) {
            return;
        }

        ResetTextureCache();

        if ((mColorMapping.min != 0x00000000u) || (mColorMapping.max != 0xFFFFFFFFu)) {
            SetupWithColorMapping(mColorMapping.min, mColorMapping.max);
        } else {
            if (mFont) {
                const u8 kind = mFont->GetSheetKind();
                if (kind == SHEET_INTENSITY) {
                    SetupForIntensity();
                } else if (kind == SHEET_COLOUR) {
                    SetupForColor();
                } else {
                    SetupDefault();
                }
            } else {
                SetupDefault();
            }
        }
    }

    u8 CharWriter::FieldRange() const {
        return mFont != nullptr ? mFont->GetFieldRange() : 0;
    }

    void CharWriter::SetupDefault() {
        SetupMaterial(0x00000000u, 0xFFFFFFFFu, false, FieldRange());
        SetupVertexFormat();
    }

    void CharWriter::SetupForIntensity() {
        SetupMaterial(0x00000000u, 0xFFFFFFFFu, true, FieldRange());
        SetupVertexFormat();
    }

    void CharWriter::SetupForColor() {
        SetupMaterial(0x00000000u, 0xFFFFFFFFu, false, 0);
        SetupVertexFormat();
    }

    void CharWriter::SetFontSize(f32 width, f32 height) {
        SetScale(width / mFont->GetWidth(), height / mFont->GetHeight());
    }

    f32 CharWriter::GetFontWidth() const {
        return mFont->GetWidth() * mScale.x;
    }

    f32 CharWriter::GetFontHeight() const {
        return mFont->GetHeight() * mScale.y;
    }

    f32 CharWriter::GetFontAscent() const {
        return mFont->GetAscent() * mScale.y;
    }

    f32 CharWriter::Print(CharCode code) {
        Glyph glyph;
        f32 width;
        f32 left;

        mFont->GetGlyph(&glyph, code);

        const GlyphWidths& widths = glyph.widths;

        if (mIsWidthFixed) {
            f32 margin = (mFixedWidth - widths.charWidth * mScale.x) / 2;

            width = mFixedWidth;
            left = margin + widths.left * mScale.x;
        } else {
            width = widths.charWidth * mScale.x;
            left = widths.left * mScale.x;
        }

        if (!mIsSilent) {
            PrintGlyph(mCursorPos.x + left, mCursorPos.y, mCursorPos.z, glyph);
        } else if (sGlyphRecorder != nullptr) {
            sGlyphRecorder->glyph(*this, code, mCursorPos.x + left, mCursorPos.y);
        }

        mCursorPos.x += width;

        return width;
    }

    void CharWriter::PrintGlyph(f32 x, f32 y, f32 z, const Glyph& glyph) {
        // A glyph without ink (a space, a key without a name) draws nothing.
        if (glyph.widths.glyphWidth <= 0.0f || (glyph.pIcon != nullptr && glyph.pIcon->rowNum == 0)) {
            return;
        }
        const f32 posLeft = x;
        const f32 posTop = y + glyph.lift * mScale.y;
        const f32 posRight = posLeft + glyph.widths.glyphWidth * glyph.scale * mScale.x;
        const f32 posBottom = posTop + glyph.height * glyph.scale * mScale.y;
        const f32 posZ = z;

        UseSheet(glyph, (mColorMapping.min != 0x00000000u) || (mColorMapping.max != 0xFFFFFFFFu));
        LoadTexture(glyph, 0);

        NebulaGlyphInstance* pGlyph = RunGlyph(detail::GetDrawMtx(), posZ);
        pGlyph->left = posLeft;
        pGlyph->top = posTop;
        pGlyph->right = posRight;
        pGlyph->bottom = posBottom;
        SetSource(pGlyph, glyph);
        pGlyph->colors[0] = TintedWord(mVertexColor.lu, glyph.top);
        pGlyph->colors[1] = TintedWord(mVertexColor.ru, glyph.top);
        pGlyph->colors[2] = TintedWord(mVertexColor.rd, glyph.bottom);
        pGlyph->colors[3] = TintedWord(mVertexColor.ld, glyph.bottom);
    }

    void CharWriter::DrawGlyphIn(const Glyph& rGlyph, const Vec2f& rBase, const Size& rSize, const Color8 (&rColors)[4], u8 alpha) {
        const f32 width = rGlyph.pIcon != nullptr ? rGlyph.pIcon->width : rGlyph.widths.glyphWidth;
        const f32 height = rGlyph.pIcon != nullptr ? rGlyph.pIcon->height : static_cast< f32 >(rGlyph.height);
        if (width <= 0.0f || height <= 0.0f || (rGlyph.pIcon != nullptr && rGlyph.pIcon->rowNum == 0)) {
            return;
        }
        const f32 scale = rSize.width / width < rSize.height / height ? rSize.width / width : rSize.height / height;
        const f32 left = rBase.x + (rSize.width - width * scale) * 0.5f;
        const f32 top = rBase.y + (rSize.height - height * scale) * 0.5f;

        CharWriter writer;
        writer.ResetTextureCache();
        SetupMaterial(0x00000000u, 0xFFFFFFFFu, false, 0);
        UseSheet(rGlyph, false);
        writer.LoadTexture(rGlyph, 0);
        NebulaGlyphInstance* const pInstance = RunGlyph(detail::GetDrawMtx(), 0.0f);
        pInstance->left = left;
        pInstance->top = top;
        pInstance->right = left + width * scale;
        pInstance->bottom = top + height * scale;
        SetSource(pInstance, rGlyph);
        constexpr u8 cCorner[4] = {0, 1, 3, 2};
        for (u32 i = 0; i < 4; i++) {
            Color8 color = rColors[cCorner[i]];
            color.a = static_cast< u8 >(color.a * alpha / 255);
            pInstance->colors[i] = ColorWord(color);
        }
        SendRun();
        writer.ResetTextureCache();
    }

    void CharWriter::UpdateVertexColor() {
        mVertexColor.lu = mTextColor.start;
        mVertexColor.ru = (mTextColor.gradationMode != GRADMODE_H) ? mTextColor.start : mTextColor.end;
        mVertexColor.ld = (mTextColor.gradationMode != GRADMODE_V) ? mTextColor.start : mTextColor.end;
        mVertexColor.rd = (mTextColor.gradationMode == GRADMODE_NONE) ? mTextColor.start : mTextColor.end;

        mVertexColor.lu.a = static_cast< u8 >(mVertexColor.lu.a * mAlpha / 255);
        mVertexColor.ru.a = static_cast< u8 >(mVertexColor.ru.a * mAlpha / 255);
        mVertexColor.ld.a = static_cast< u8 >(mVertexColor.ld.a * mAlpha / 255);
        mVertexColor.rd.a = static_cast< u8 >(mVertexColor.rd.a * mAlpha / 255);
    }

    void CharWriter::SetupWithColorMapping(Color8 min, Color8 max) {
        SetupMaterial(min, max, false, FieldRange());
        SetupVertexFormat();
    }
}  // namespace Ui
