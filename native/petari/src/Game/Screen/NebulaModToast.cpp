#include "Game/Screen/NebulaModToast.hpp"

#include "Game/Screen/LayoutActor.hpp"
#include "Game/Screen/LayoutManager.hpp"
#include "Game/Screen/NebulaPaneKit.hpp"
#include "Game/Screen/NebulaUi.hpp"
#include "Game/System/LumaModLog.hpp"
#include "Game/System/LumaUi.hpp"
#include "Game/System/NebulaFrameClock.hpp"
#include "Game/System/PlayOptions.hpp"
#include "Game/Render/GameTexture.hpp"
#include "Game/Ui/Layout.hpp"
#include "Game/Ui/Material.hpp"
#include "Game/Ui/Picture.hpp"
#include "Game/Ui/TexMap.hpp"
#include <cstring>
#include <nebula_format.h>
#include <nebula_module.h>

using namespace NebulaUi;

namespace {
    // Screen units (NebulaUi::readScreen).
    const f32 cWidth = 330.0f;
    const f32 cWidestShare = 0.46f;  // of the screen's width, on a narrow picture
    const f32 cEdge = 18.0f;         // from the right edge
    // What the corner displays keep at the right, at HUD scale 1: the health wheel above, the coin and Star Bit
    // counters below.
    const f32 cTop = 138.0f;
    const f32 cBottom = 118.0f;
    const f32 cPadX = 14.0f;
    const f32 cPadY = 11.0f;
    const f32 cGap = 8.0f;           // between banners
    const f32 cIconSize = 40.0f;
    const f32 cIconGap = 10.0f;
    const f32 cTitleSize = 19.0f;
    const f32 cBodySize = 16.0f;
    const f32 cTitleGap = 4.0f;
    const s32 cBodyLines = 3;
    constexpr u32 rgba(u32 r, u32 g, u32 b, u32 a) { return r << 24 | g << 16 | b << 8 | a; }
    const u32 cFill = rgba(20, 26, 44, 232);
    const u32 cRing = rgba(86, 104, 150, 220);
    const u32 cShadow = rgba(0, 0, 0, 96);
    const u32 cTitle = rgba(255, 213, 74, 255);
    const u32 cBody = rgba(236, 240, 252, 255);
    const u32 cRoom = LUMA_UI_TOAST_BODY_MOST + 1;

    f32 clamp01(f32 t) {
        return t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
    }

    // pText set into pBox broken at its spaces to `limit`, at most `lines` of them: its longest start that fits, ended
    // with an ellipsis. Its drawn size out.
    void fit(TextBox* pBox, const char16_t* pText, f32 size, f32 limit, s32 lines, f32* pWidth, f32* pHeight) {
        wrapWords(pBox, pText, limit, pWidth, pHeight);
        if (countLines(*pHeight, size) <= lines && *pWidth <= limit + 0.5f) {
            return;
        }
        char16_t cut[cRoom + 1];
        s32 length = 0;
        while (length < static_cast< s32 >(cRoom) - 1 && pText[length] != 0) {
            length++;
        }
        s32 fits = 0;
        s32 longest = length - 1;
        auto shorten = [&](s32 n) {
            if (n > 0 && pText[n - 1] >= 0xD800u && pText[n - 1] < 0xDC00u) {
                n--;
            }
            for (s32 i = 0; i < n; i++) {
                cut[i] = pText[i];
            }
            while (n > 0 && cut[n - 1] == u' ') {
                n--;
            }
            cut[n] = 0x2026;
            cut[n + 1] = 0;
        };
        while (fits < longest) {
            const s32 n = (fits + longest + 1) / 2;
            shorten(n);
            wrapWords(pBox, cut, limit, pWidth, pHeight);
            if (countLines(*pHeight, size) <= lines && *pWidth <= limit + 0.5f) {
                fits = n;
            } else {
                longest = n - 1;
            }
        }
        shorten(fits);
        wrapWords(pBox, cut, limit, pWidth, pHeight);
    }
}  // namespace

class NebulaModToastScreen : public LayoutActor {
public:
    NebulaModToastScreen() : LayoutActor("NebulaModToast", true), mBuilt(false), mRoot(nullptr), mAny(false) {
        mKits.mText = &mTextKit;
        mKits.mWindow = &mWindowKit;
        mKits.mButton = nullptr;
        memset(mBanners, 0, sizeof(mBanners));
    }

    virtual void init(const TableIter& /*rIter*/) {
        initLayoutManager("InformationWindow", 0);
        LayoutManager* pManager = getLayoutManager();
        static const char cLayoutName[] = "NebulaModToast";
        delete[] pManager->mLayoutName;
        pManager->mLayoutName = new char[sizeof(cLayoutName)];
        memcpy(pManager->mLayoutName, cLayoutName, sizeof(cLayoutName));
        mBuilt = build();
        if (!mBuilt) {
            nebula_log("NebulaModToast: a layout or pane is missing; mods' toasts are not shown\n");
            return;
        }
        LayoutActor::appear();
    }

    void step() {
        if (!mBuilt) {
            return;
        }
        const bool any = luma::ui::toasts::step() != 0;
        if (!any && !mAny) {
            return;
        }
        mAny = any;
        place();
        movement();
        calcAnim();
    }

    void drawScreen() const {
        if (mBuilt && mAny && !getLayoutManager()->mIsScreenHidden) {
            draw();
        }
    }

private:
    struct Banner {
        Pane* group;
        Window* shadow;
        Window* frame;
        Picture* icon;
        Ui::TexMap* texture;
        TextBox* title;
        TextBox* body;
        u32 serial;  // the toast filled in (0: none)
        f32 width;
        f32 height;
        f32 titleHeight;
        f32 bodyHeight;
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
        mRoot = makeScreenRoot(pRoot, "MtRoot");
        if (mRoot == nullptr) {
            return false;
        }
        for (s32 i = 0; i < luma::ui::toasts::cShown; i++) {
            Banner& rBanner = mBanners[i];
            char name[16];
            nebula_snprintf(name, sizeof(name), "MtG%d", i);
            rBanner.group = makeGroup(mRoot, name);
            if (rBanner.group == nullptr) {
                return false;
            }
            nebula_snprintf(name, sizeof(name), "MtS%d", i);
            rBanner.shadow = makeWindow(mKits, rBanner.group, name);
            nebula_snprintf(name, sizeof(name), "MtF%d", i);
            rBanner.frame = makeWindow(mKits, rBanner.group, name);
            rBanner.texture = new Ui::TexMap();
            nebula_snprintf(name, sizeof(name), "MtI%d", i);
            rBanner.icon = makePicture(rBanner.group, name, rBanner.texture);
            nebula_snprintf(name, sizeof(name), "MtT%d", i);
            rBanner.title = makeText(mKits, rBanner.group, name, cRoom);
            nebula_snprintf(name, sizeof(name), "MtB%d", i);
            rBanner.body = makeText(mKits, rBanner.group, name, cRoom);
            if (rBanner.shadow == nullptr || rBanner.frame == nullptr || rBanner.icon == nullptr || rBanner.title == nullptr ||
                rBanner.body == nullptr) {
                return false;
            }
            paint(rBanner.shadow, cShadow, cShadow);
            paint(rBanner.frame, cFill, cRing);
            setTextStyle(rBanner.title, cTitleSize, cTitle, cTitle, 0);
            setTextStyle(rBanner.body, cBodySize, cBody, cBody, 0);
            rBanner.group->SetVisible(false);
        }
        setInfluencedAlphaRecursive(mRoot, 0);
        return true;
    }

    void fill(Banner& rBanner, const luma::ui::toasts::Toast& rToast, f32 width) {
        rBanner.serial = rToast.serial;
        rBanner.width = width;
        const bool icon = rToast.icon != nullptr;
        rBanner.icon->SetVisible(icon);
        if (icon) {
            rBanner.texture->Set(rToast.icon->site());
            rBanner.icon->GetMaterial()->SetTexture(0, *rBanner.texture);
        }
        const f32 room = width - cPadX * 2.0f - (icon ? cIconSize + cIconGap : 0.0f);
        f32 wide;
        setTextStyle(rBanner.title, cTitleSize, cTitle, cTitle, 0);
        fit(rBanner.title, rToast.title, cTitleSize, room, 1, &wide, &rBanner.titleHeight);
        rBanner.bodyHeight = 0.0f;
        rBanner.body->SetVisible(rToast.body[0] != 0);
        if (rToast.body[0] != 0) {
            setTextStyle(rBanner.body, cBodySize, cBody, cBody, 0);
            fit(rBanner.body, rToast.body, cBodySize, room, cBodyLines, &wide, &rBanner.bodyHeight);
        }
        const f32 text = rBanner.titleHeight + (rBanner.bodyHeight > 0.0f ? cTitleGap + rBanner.bodyHeight : 0.0f);
        const f32 content = icon && cIconSize > text ? cIconSize : text;
        rBanner.height = content + cPadY * 2.0f;
    }

    void place() {
        f32 screenWidth;
        f32 screenHeight;
        readScreen(&screenWidth, &screenHeight);
        const f32 width = screenWidth * cWidestShare < cWidth ? screenWidth * cWidestShare : cWidth;
        // The banners stay between the two, wherever the player's HUD scale, margin and a cutout put them.
        const PlayOptions& rOptions = PlayOptionsOf::now();
        const f32 edge = cEdge + (rOptions.mHudMargin + rOptions.mSafeRight) * screenHeight;
        f32 top = screenHeight * (0.5f - rOptions.mHudMargin - rOptions.mSafeTop) - cTop * rOptions.mHudScale;
        const f32 bottom = screenHeight * (rOptions.mHudMargin + rOptions.mSafeBottom - 0.5f) + cBottom * rOptions.mHudScale;
        bool full = false;
        for (s32 i = 0; i < luma::ui::toasts::cShown; i++) {
            Banner& rBanner = mBanners[i];
            const luma::ui::toasts::Toast& rToast = luma::ui::toasts::at(i);
            if (rToast.mod == nullptr) {
                rBanner.group->SetVisible(false);
                rBanner.serial = 0;
                continue;
            }
            if (rBanner.serial != rToast.serial || rBanner.width != width) {
                fill(rBanner, rToast, width);
            }
            // One that does not fit waits, unseen, for a banner above to leave; the first always shows.
            full = full || (i > 0 && top - rBanner.height < bottom);
            luma::ui::toasts::hold(i, full);
            if (full) {
                rBanner.group->SetVisible(false);
                continue;
            }
            // In from the right edge, out the way it came.
            const f32 in = clamp01(rToast.ms / luma::ui::toasts::cInMs);
            const f32 out = clamp01((rToast.ms - luma::ui::toasts::cInMs - rToast.hold) / luma::ui::toasts::cOutMs);
            const f32 shown = easeOut(in) * (1.0f - out);
            const f32 left = screenWidth * 0.5f - (width + edge) * shown;
            const f32 midX = left + width * 0.5f;
            const f32 midY = top - rBanner.height * 0.5f;
            shape(rBanner.shadow, midX + 2.0f, midY - 2.0f, width, rBanner.height, 10.0f);
            shape(rBanner.frame, midX, midY, width, rBanner.height, 10.0f);
            f32 textLeft = left + cPadX;
            if (rToast.icon != nullptr) {
                rBanner.icon->mSize = Ui::Size(cIconSize, cIconSize);
                rBanner.icon->mTranslate = Vec3f(textLeft + cIconSize * 0.5f, top - cPadY - cIconSize * 0.5f, 0.0f);
                textLeft += cIconSize + cIconGap;
            }
            rBanner.title->mTranslate = Vec3f(textLeft, top - cPadY, 0.0f);
            rBanner.body->mTranslate = Vec3f(textLeft, top - cPadY - rBanner.titleHeight - cTitleGap, 0.0f);
            rBanner.group->SetAlpha(clamp01(shown));
            rBanner.group->SetVisible(true);
            top -= rBanner.height + cGap;
        }
    }

    bool mBuilt;
    NebulaPaneKit mTextKit;    // InformationWindow: the message font
    NebulaPaneKit mWindowKit;  // SysInfoWindowMini: the window with a ring
    Kits mKits;
    Pane* mRoot;
    Banner mBanners[luma::ui::toasts::cShown];
    bool mAny;
};

namespace {
    NebulaModToastScreen* sScreen = nullptr;
    u32 sSteppedFrame = 0;

    void stepOncePerFrame() {
        const u32 frame = NebulaFrameClock::count();
        if (frame != sSteppedFrame) {
            sSteppedFrame = frame;
            sScreen->step();
        }
    }
}  // namespace

namespace NebulaModToast {
    void make() {
        // The last scene's screen went with its scene: never touched again.
        sScreen = nullptr;
        if (luma::modlog::wanted()) {
            sScreen = new NebulaModToastScreen();
            sScreen->initWithoutIter();
        }
    }

    void update() {
        if (sScreen != nullptr) {
            stepOncePerFrame();
        }
    }

    void draw() {
        if (sScreen != nullptr) {
            stepOncePerFrame();
            sScreen->drawScreen();
        }
    }
}  // namespace NebulaModToast
