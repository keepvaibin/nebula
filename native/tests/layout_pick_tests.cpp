// R10.3: a layout's language panes marked one per child however many it has (P-200), and the A button's pictures found
// by their textures' names (P-210). R10.4: square layout units (P-197). Header only: LayoutLanguage.hpp,
// IconAButtonPictures.hpp, PaneUnits.hpp.
#include "Game/Screen/IconAButtonPictures.hpp"
#include "Game/Screen/LayoutLanguage.hpp"
#include "Game/Ui/PaneUnits.hpp"

#include <cstdio>
#include <string>
#include <vector>

namespace {
    int sFailures;

    void check(bool ok, const char* pWhat) {
        if (!ok) {
            printf("FAIL %s\n", pWhat);
            sFailures++;
        }
    }

    const char* const cPrefixes[] = {"usEn", "usSp", "usFr", "euEn", "jpJa"};
    const u32 cPrefixCount = sizeof(cPrefixes) / sizeof(cPrefixes[0]);

    // A pane of 200 children, as a layout added by content may have: plain panes, then each language's pane of a
    // text past the 128th child, the console's limit.
    void TestManyChildren() {
        std::vector< std::string > names;
        for (u32 i = 0; i < 150; i++) {
            names.push_back("Pane" + std::to_string(i));
        }
        for (u32 i = 0; i < 50; i++) {
            names.push_back("Text" + std::to_string(i) + "_" + cPrefixes[i % cPrefixCount]);
        }
        std::vector< LayoutLanguage::Mark > marks;
        bool anyCurrent = false;
        for (const std::string& rName : names) {
            marks.push_back(LayoutLanguage::markOf(rName.c_str(), cPrefixes, cPrefixCount, "euEn"));
            anyCurrent = anyCurrent || marks.back() == LayoutLanguage::MARK_CURRENT;
        }
        check(marks.size() == 200, "a mark for each of 200 children");
        bool plain = true;
        for (u32 i = 0; i < 150; i++) {
            plain = plain && marks[i] == LayoutLanguage::MARK_NONE;
        }
        check(plain, "a plain pane is no language's");
        u32 kept = 0;
        u32 removedOther = 0;
        for (u32 i = 150; i < 200; i++) {
            const bool current = (i - 150) % cPrefixCount == 3;
            check(marks[i] == (current ? LayoutLanguage::MARK_CURRENT : LayoutLanguage::MARK_OTHER), "a language's pane past the 128th child is marked");
            if (LayoutLanguage::removes(marks[i], anyCurrent)) {
                removedOther += current ? 0 : 1;
            } else {
                kept += current ? 1 : 0;
            }
        }
        check(anyCurrent && kept == 10 && removedOther == 40, "past the 128th child the shown language stays and the others go");
        check(LayoutLanguage::removes(LayoutLanguage::MARK_NONE, true) && !LayoutLanguage::removes(LayoutLanguage::MARK_NONE, false),
              "a plain pane goes only beside a pane of the shown language");
        check(LayoutLanguage::markOf("Ab", cPrefixes, cPrefixCount, "euEn") == LayoutLanguage::MARK_NONE, "a name under four characters");
    }

    void TestAButtonPictures() {
        check(aButtonPictureOf("MyIconAButton00.tpl") == 0 && aButtonPictureOf("MyIconAButton01.tpl") == 1, "the A button's two pictures");
        check(aButtonPictureOf("myiconabutton01.TPL") == 1, "a name in another case");
        // Another picture of the console's sizes and format is not the A button's; the A's pictures are found by name
        // whatever their size.
        check(aButtonPictureOf("MyAButtonPlate.tpl") == -1 && aButtonPictureOf("MyIconBButton00.tpl") == -1, "another picture");
        check(aButtonPictureOf("MyIconAButton00.tp") == -1 && aButtonPictureOf("MyIconAButton00.tplx") == -1, "a name only alike");
        check(aButtonPictureOf(nullptr) == -1, "a picture set in code (no name)");
    }

    // A chain of panes from the root's child down, each flagged or not: how wide one of its own units is on the square
    // canvas (the root's world takes the authored width, Pane::CalculateMtxSelf).
    f32 unitWidth(const bool* pFlagged, u32 depth, bool adjusts) {
        f32 width = Ui::cAuthoredToSquare;
        bool authored = true;
        for (u32 i = 0; i < depth; i++) {
            f32 scaleX = 1.0f;
            authored = Ui::branchUnits(authored, adjusts && pFlagged[i], &scaleX);
            width *= scaleX;
        }
        return width;
    }

    void TestSquareUnits() {
        const bool plain[] = {false, false};
        const bool flagged[] = {true};
        const bool flaggedTwice[] = {true, true};  // DPDPointer's arrows under its flagged pointer
        const bool plainUnderFlagged[] = {true, false};
        const bool flaggedUnderPlain[] = {false, true};
        check(unitWidth(plain, 2, true) == Ui::cAuthoredToSquare, "a plain branch keeps the authored width");
        check(unitWidth(flagged, 1, true) == 1.0f, "a flagged pane is square");
        check(unitWidth(flaggedTwice, 2, true) == 1.0f, "a flagged pane under a flagged one is square, not narrowed again");
        check(unitWidth(plainUnderFlagged, 2, true) == 1.0f, "a plain pane under a flagged one is square");
        check(unitWidth(flaggedUnderPlain, 2, true) == 1.0f, "a flagged pane deeper in a plain branch is square");
        check(unitWidth(flagged, 1, false) == Ui::cAuthoredToSquare, "a DrawInfo that does not adjust leaves the authored width");
        check(Ui::cAuthoredToSquare * Ui::cSquareToAuthored == 1.0f, "the two widths undo each other exactly");
    }
}  // namespace

int main() {
    TestManyChildren();
    TestAButtonPictures();
    TestSquareUnits();
    if (sFailures != 0) {
        printf("%d failures\n", sFailures);
        return 1;
    }
    printf("layout_pick: all passed\n");
    return 0;
}
