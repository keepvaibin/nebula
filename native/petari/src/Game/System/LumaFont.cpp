#include "Game/System/LumaFont.hpp"

#include "Game/System/GameAssets.hpp"
#include "Game/System/LumaModLog.hpp"
#include "Game/Ui/OutlineFont.hpp"
#include "Game/Ui/ResFont.hpp"
#include "Game/Util/HashUtil.hpp"
#include "Game/Util/StringUtil.hpp"
#include "Game/Util/SystemUtil.hpp"
#include <luma_modlog.h>
#include <nebula_format.h>
#include <cstdlib>
#include <cstring>
#include <new>

namespace luma::font {
    namespace {
        const u32 cMissingFontCode = 672;  // content's block (references.md 6)
        const u32 kMostName = 200;

        // The game fonts a mod font may fall back to (the cook's <path>.fallback names one; MessageFont26 without it).
        enum FallbackFont : u8 { kMessage, kMenu, kNumber, kPicture, kCinema };
        const char* const cFallbackNames[] = {"MessageFont26", "MenuFont64", "NumberFont", "PictureFont", "CinemaFont26"};

        Ui::Font* gameFont(u8 which) {
            switch (which) {
            case kMenu:
                return MR::getMenuFont();
            case kNumber:
                return MR::getNumberFont();
            case kPicture:
                return MR::getPictureFont();
            case kCinema:
                return MR::getCinemaFont();
            default:
                return MR::getFontOnCurrentLanguage();
            }
        }

        // The mod's font, and for a code it has no glyph for, its fallback game font's glyph drawn at this font's height
        // with the baselines met (Glyph::scale, Glyph::lift); widths come in this font's pixels, so measuring and drawing
        // agree. The file is the store's, mapped read-only: the setters change nothing.
        class ModFont : public Ui::Font {
        public:
            ModFont() : mFallback(kMessage) {
            }

            virtual ~ModFont() {
            }
            virtual int GetWidth() const override {
                return mOwn.GetWidth();
            }
            virtual int GetHeight() const override {
                return mOwn.GetHeight();
            }
            virtual int GetAscent() const override {
                return mOwn.GetAscent();
            }
            virtual int GetDescent() const override {
                return mOwn.GetDescent();
            }
            virtual int GetBaselinePos() const override {
                return mOwn.GetBaselinePos();
            }
            virtual int GetCellHeight() const override {
                return mOwn.GetCellHeight();
            }
            virtual int GetCellWidth() const override {
                return mOwn.GetCellWidth();
            }
            virtual int GetMaxCharWidth() const override {
                return mOwn.GetMaxCharWidth();
            }
            virtual Type GetType() const override {
                return mOwn.GetType();
            }
            virtual u8 GetSheetKind() const override {
                return mOwn.GetSheetKind();
            }
            virtual u8 GetFieldRange() const override {
                return mOwn.GetFieldRange();
            }
            virtual int GetLineFeed() const override {
                return mOwn.GetLineFeed();
            }
            virtual const Ui::CharWidths GetDefaultCharWidths() const override {
                return mOwn.GetDefaultCharWidths();
            }
            virtual void SetDefaultCharWidths(const Ui::CharWidths& rWidths) override {
                (void)rWidths;
            }
            virtual bool SetAlternateChar(Ui::CharCode ch) override {
                (void)ch;
                return false;
            }
            virtual void SetLineFeed(int lf) override {
                (void)lf;
            }
            virtual f32 GetCharWidth(Ui::CharCode ch) const override {
                return GetCharWidths(ch).charWidth;
            }
            virtual const Ui::GlyphWidths GetCharWidths(Ui::CharCode ch) const override {
                const Ui::Font* const pLender = lender(ch);
                if (pLender == nullptr) {
                    return mOwn.GetCharWidths(ch);
                }
                return scaled(pLender->GetCharWidths(ch), scaleOf(*pLender));
            }
            virtual void GetGlyph(Ui::Glyph* pGlyph, Ui::CharCode ch) const override {
                const Ui::Font* const pLender = lender(ch);
                if (pLender == nullptr) {
                    mOwn.GetGlyph(pGlyph, ch);
                    return;
                }
                pLender->GetGlyph(pGlyph, ch);
                const f32 scale = scaleOf(*pLender);
                // Its picture stays its own cell (glyphWidth and height in the lender's sheet pixels): drawn `scale` times
                // as large, its baseline on this font's; left and advance in this font's pixels.
                // A letter the lender draws from an outline has a scale and a lift of its own.
                pGlyph->widths.left *= scale;
                pGlyph->widths.charWidth *= scale;
                pGlyph->lift = static_cast< f32 >(mOwn.GetBaselinePos()) +
                               (pGlyph->lift - static_cast< f32 >(pLender->GetBaselinePos())) * scale;
                pGlyph->scale *= scale;
            }
            virtual bool HasGlyph(Ui::CharCode c) const override {
                return mOwn.HasGlyph(c) || lender(c) != nullptr;
            }
            virtual Ui::FontEncoding GetEncoding() const override {
                return mOwn.GetEncoding();
            }
            virtual f32 GetKerning(Ui::CharCode left, Ui::CharCode right) const override {
                return static_cast< f32 >(mKerns.find(left, right));
            }

            Ui::ResFont mOwn;
            u8 mFallback;
            Ui::KernPairs mKerns;

        private:
            // The game font that draws ch for this one: null when this one has it, or neither does (this one's
            // alternate then shows, as the cook's Note at pack said).
            const Ui::Font* lender(Ui::CharCode ch) const {
                if (mOwn.HasGlyph(ch)) {
                    return nullptr;
                }
                // A no-break space draws as this font's space (ResFontBase::GetGlyphIndex).
                if ((ch == 0x00A0 || ch == 0x202F) && mOwn.HasGlyph(0x20)) {
                    return nullptr;
                }
                const Ui::Font* const pFallback = gameFont(mFallback);
                return pFallback != nullptr && pFallback != this && pFallback->HasGlyph(ch) ? pFallback : nullptr;
            }

            f32 scaleOf(const Ui::Font& rLender) const {
                const int height = rLender.GetHeight();
                return height > 0 ? static_cast< f32 >(mOwn.GetHeight()) / static_cast< f32 >(height) : 1.0f;
            }

            static Ui::GlyphWidths scaled(const Ui::GlyphWidths& rWidths, f32 scale) {
                Ui::GlyphWidths out = rWidths;
                out.left *= scale;
                out.charWidth *= scale;
                out.glyphWidth *= scale;
                return out;
            }
        };

        struct Loaded {
            Loaded* next;
            u32 hash;
            char name[kMostName];
            ModFont* font;  // null: the store lacks it or it cannot be read (said once)
        };

        Loaded* sLoaded;
        u32 sLock;
        u32 sCount;

        void lock() {
            while (__atomic_exchange_n(&sLock, 1u, __ATOMIC_ACQUIRE) != 0u) {
            }
        }

        void unlock() {
            __atomic_store_n(&sLock, 0u, __ATOMIC_RELEASE);
        }

        // "Luma/<id>/..." -> <id>; false when the name has no id.
        bool modOf(const char* pName, char* pId, u32 size) {
            const char* const pStart = pName + 5;
            const char* const pSlash = std::strchr(pStart, '/');
            const u32 length = pSlash == nullptr ? 0u : static_cast< u32 >(pSlash - pStart);
            if (length == 0 || length >= size) {
                return false;
            }
            std::memcpy(pId, pStart, length);
            pId[length] = 0;
            return true;
        }

        void sayMissing(const char* pName) {
            char id[80];
            if (!modOf(pName, id, sizeof(id))) {
                std::strcpy(id, "?");
            }
            LumaModLogEntry entry = {};
            entry.size = sizeof(entry);
            entry.source = LUMA_MODLOG_CONTENT;
            entry.level = LUMA_MODLOG_ERROR;
            entry.code = cMissingFontCode;
            entry.mod = id;
            entry.file = "";
            entry.column = MR::getHashCode(pName);
            entry.names[0] = "found";
            entry.values[0] = pName;
            entry.count = 1;
            (void)luma::modlog::add(entry, "Content.MissingFont");
        }

        // A sidecar beside the font: its path with `pEnding` for ".brfnt"; -1 without it.
        s32 sidecar(const char* pName, const char* pEnding) {
            char path[kMostName + 16];
            const u32 length = static_cast< u32 >(std::strlen(pName));
            const u32 stem = length > 6 && MR::isEqualStringCase(pName + length - 6, ".brfnt") ? length - 6 : length;
            nebula_snprintf(path, sizeof(path), "/%.*s%s", static_cast< int >(stem), pName, pEnding);
            return GameAssets::find(path);
        }

        u8 readFallback(const char* pName) {
            const s32 entry = sidecar(pName, ".fallback");
            GameAssets::File file;
            if (entry < 0 || !GameAssets::open(entry, &file) || file.mLength == 0) {
                return kMessage;
            }
            char text[32] = {};
            const s32 size = file.mLength < sizeof(text) - 1 ? static_cast< s32 >(file.mLength) : static_cast< s32 >(sizeof(text) - 1);
            GameAssets::read(&file, text, size, 0);
            u32 end = 0;
            while (end < static_cast< u32 >(size) && text[end] > ' ' && text[end] != '.') {
                end++;
            }
            text[end] = 0;
            for (u8 i = 0; i < sizeof(cFallbackNames) / sizeof(cFallbackNames[0]); i++) {
                if (MR::isEqualStringCase(text, cFallbackNames[i])) {
                    return i;
                }
            }
            return kMessage;
        }

        void readKerns(ModFont& rFont, const char* pName) {
            const s32 entry = sidecar(pName, ".kern");
            rFont.mKerns.read(entry < 0 ? nullptr : GameAssets::map(entry));
        }

        ModFont* load(const char* pName) {
            char path[kMostName + 8];
            nebula_snprintf(path, sizeof(path), "/%s", pName);
            const s32 entry = GameAssets::find(path);
            const void* const pData = entry < 0 ? nullptr : GameAssets::map(entry);
            if (pData == nullptr) {
                return nullptr;
            }
            void* const pMemory = ::malloc(sizeof(ModFont));
            if (pMemory == nullptr) {
                return nullptr;
            }
            ModFont* const pFont = new (pMemory) ModFont();
            if (!pFont->mOwn.SetResource(const_cast< void* >(pData))) {
                pFont->~ModFont();
                ::free(pMemory);
                return nullptr;
            }
            pFont->InitReaderFunc(pFont->mOwn.GetEncoding());
            pFont->mFallback = readFallback(pName);
            readKerns(*pFont, pName);
            return pFont;
        }

        void loadFact(const Loaded& rLoaded) {
            char name[kMostName + 16];
            luma::modlog::jsonString(name, sizeof(name), rLoaded.name);
            char json[kMostName + 160];
            if (rLoaded.font == nullptr) {
                nebula_snprintf(json, sizeof(json), "{\"name\":%s,\"loaded\":false}", name);
            } else {
                nebula_snprintf(json, sizeof(json), "{\"name\":%s,\"loaded\":true,\"height\":%d,\"kerns\":%u,\"fallback\":\"%s\"}", name,
                                rLoaded.font->GetHeight(), rLoaded.font->mKerns.count(), cFallbackNames[rLoaded.font->mFallback]);
            }
            char key[32];
            nebula_snprintf(key, sizeof(key), "font.%u", sCount);
            luma::modlog::fact(key, json);
        }
    }  // namespace

    Ui::Font* find(const char* pName) {
        if (pName == nullptr || std::strncmp(pName, "Luma/", 5) != 0) {
            return nullptr;
        }
        const u32 length = static_cast< u32 >(std::strlen(pName));
        const u32 hash = MR::getHashCode(pName);
        lock();
        Loaded* pLoaded = sLoaded;
        while (pLoaded != nullptr && !(pLoaded->hash == hash && std::strcmp(pLoaded->name, pName) == 0)) {
            pLoaded = pLoaded->next;
        }
        if (pLoaded == nullptr) {
            pLoaded = static_cast< Loaded* >(::malloc(sizeof(Loaded)));
            if (pLoaded == nullptr) {
                unlock();
                return MR::getFontOnCurrentLanguage();
            }
            pLoaded->hash = hash;
            nebula_snprintf(pLoaded->name, sizeof(pLoaded->name), "%s", pName);
            pLoaded->font = length < kMostName ? load(pName) : nullptr;
            pLoaded->next = sLoaded;
            sLoaded = pLoaded;
            sCount++;
            if (pLoaded->font == nullptr) {
                sayMissing(pName);
            }
            if (luma::modlog::facts()) {
                loadFact(*pLoaded);
            }
        }
        Ui::Font* const pFont = pLoaded->font;
        unlock();
        return pFont != nullptr ? pFont : MR::getFontOnCurrentLanguage();
    }
}  // namespace luma::font
