// The loader's checks of a cooked layout, layout animation and layout texture file (UiDataCheck.hpp, P-230): a whole file
// passes, and a file built to break each check is refused. A layout past the console's limits (70,000 panes, two names
// alike in their first 16 characters, 20 bytes of user data) passes and finds the right panes (P-218). A material's
// storage block holds every part whole, each in its own place, for every count of parts (an alpha compare of five bytes).
#include "Game/Ui/MaterialStorage.hpp"
#include "Game/Ui/UiDataCheck.hpp"
#include "Game/Ui/UiTypes.hpp"

#include <cstdio>
#include <cstring>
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

    // A file being written: records appended at their alignment, read and changed in place by offset.
    struct Builder {
        std::vector< u8 > bytes;

        u32 Align(u32 n) {
            while (bytes.size() % n != 0) {
                bytes.push_back(0);
            }
            return static_cast< u32 >(bytes.size());
        }
        u32 Add(const void* pData, u32 size, u32 align) {
            const u32 at = Align(align);
            bytes.resize(at + size);
            memcpy(&bytes[at], pData, size);
            return at;
        }
        template < typename T >
        u32 Add(const T& rValue, u32 align = 4) {
            return Add(&rValue, sizeof(T), align);
        }
        template < typename T >
        T& At(u32 offset) {
            return *reinterpret_cast< T* >(&bytes[offset]);
        }
    };

    // A table over names as the cook builds it: the first index of each name plus one, linear probing.
    std::vector< u32 > NameTable(const std::vector< std::string >& rNames) {
        u32 slots = 4;
        while (slots < rNames.size() * 2) {
            slots *= 2;
        }
        std::vector< u32 > table(slots, 0);
        for (u32 i = 0; i < rNames.size(); ++i) {
            u32 slot = uiNameHash(rNames[i].c_str()) & (slots - 1);
            bool seen = false;
            while (table[slot] != 0) {
                seen = seen || rNames[table[slot] - 1] == rNames[i];
                slot = (slot + 1) & (slots - 1);
            }
            if (!seen) {
                table[slot] = i + 1;
            }
        }
        return table;
    }

    struct Layout {
        Builder file;
        u32 head, panes, materials, groups, members, picture, strings;
    };

    // `count` panes: the root, a picture under it, then plain panes, the first beside the picture and each other under
    // the one before; one material with a
    // map of the one texture, one group of the first two panes. Pane `user` has `userBytes` bytes of user data.
    Layout MakeLayout(const std::vector< std::string >& rNames, u32 user = 0, u32 userBytes = 0) {
        Layout l;
        Builder& f = l.file;
        const u32 count = static_cast< u32 >(rNames.size());
        l.head = f.Add(UiLayoutHeader{});
        std::string pool;
        std::vector< u32 > nameAt;
        for (const std::string& rName : rNames) {
            nameAt.push_back(static_cast< u32 >(pool.size()));
            pool += rName;
            pool.push_back('\0');
        }
        const u32 materialName = static_cast< u32 >(pool.size());
        pool += std::string("Mat") + '\0';
        const u32 textureName = static_cast< u32 >(pool.size());
        pool += std::string("tex.tpl") + '\0';
        l.strings = f.Add(pool.data(), static_cast< u32 >(pool.size()), 4);
        const std::vector< u32 > paneTable = NameTable(rNames);
        const u32 paneTableAt = f.Add(paneTable.data(), static_cast< u32 >(paneTable.size() * 4), 4);
        const u32 materialTable[4] = {0, 1, 0, 0};
        const u32 materialTableAt = f.Add(materialTable);
        const u32 groupTable[4] = {1, 0, 0, 0};
        const u32 groupTableAt = f.Add(groupTable);
        const u32 textures = f.Add(textureName);
        std::vector< u8 > userData(userBytes);
        for (u32 i = 0; i < userBytes; ++i) {
            userData[i] = static_cast< u8 >('a' + i % 26);
        }
        const u32 userAt = userBytes > 0 ? f.Add(userData.data(), userBytes, 1) : 0;
        UiPictureData picture = {};
        picture.mMaterial = 0;
        l.picture = f.Add(picture);
        UiMapData map = {};
        const u32 mapAt = f.Add(map);
        UiMaterialData material = {};
        material.mName = materialName;
        material.mNextSameName = cUiNone;
        material.mMaps = UiDataList{1, mapAt};
        l.materials = f.Add(material, 16);
        l.panes = f.Align(4);
        for (u32 i = 0; i < count; ++i) {
            UiPaneData pane = {};
            pane.mParent = i == 0 ? cUiNone : i <= 2 ? 0 : i - 1;
            pane.mFirstChild = i + 1 < count && i != 1 ? i + 1 : (i == 0 && count > 1 ? 1 : cUiNone);
            pane.mNextSibling = i == 1 && count > 2 ? 2 : cUiNone;
            pane.mSubtreeEnd = i == 1 ? 2 : count;
            pane.mNextSameName = cUiNone;
            pane.mKind = i == 1 ? UiPaneKind_Picture : UiPaneKind_Pane;
            pane.mName = nameAt[i];
            pane.mUserData = i == user && userBytes > 0 ? UiDataList{userBytes, userAt} : UiDataList{0, 0};
            pane.mPayload = i == 1 ? l.picture : 0;
            f.Add(pane);
        }
        const u32 members[2] = {0, 1};
        l.members = f.Add(members);
        UiGroupData group = {};
        group.mName = nameAt[0];
        group.mPaneCount = 2;
        group.mPanes = l.members;
        l.groups = f.Add(group);
        UiLayoutHeader& h = f.At< UiLayoutHeader >(l.head);
        h.mMagic = cUiLayoutMagic;
        h.mVersion = cUiDataVersion;
        h.mWidth = 640.0f;
        h.mHeight = 480.0f;
        h.mPaneCount = count;
        h.mPanes = l.panes;
        h.mMaterialCount = 1;
        h.mMaterials = l.materials;
        h.mTextureCount = 1;
        h.mTextures = textures;
        h.mGroupCount = 1;
        h.mGroups = l.groups;
        h.mStrings = l.strings;
        h.mStringBytes = static_cast< u32 >(pool.size());
        h.mPaneSlots = static_cast< u32 >(paneTable.size());
        h.mPaneTable = paneTableAt;
        h.mMaterialSlots = 4;
        h.mMaterialTable = materialTableAt;
        h.mGroupSlots = 4;
        h.mGroupTable = groupTableAt;
        return l;
    }

    bool Passes(const Builder& rFile, u32 bytes) {
        UiProblem problem;
        const bool ok = uiCheckLayout(rFile.bytes.data(), bytes, problem);
        if (!ok) {
            printf("  refused: %s\n", problem.mText);
        }
        return ok;
    }

    // The layout with one change refused, its message naming `pWant`.
    template < typename Change >
    void Refused(const char* pWhat, const char* pWant, Change change) {
        Layout l = MakeLayout({"RootPane", "Pic", "Child"});
        u32 bytes = static_cast< u32 >(l.file.bytes.size());
        change(l, bytes);
        UiProblem problem;
        const bool ok = uiCheckLayout(l.file.bytes.data(), bytes, problem);
        check(!ok, pWhat);
        if (!ok && strstr(problem.mText, pWant) == nullptr) {
            printf("FAIL %s: \"%s\" lacks \"%s\"\n", pWhat, problem.mText, pWant);
            sFailures++;
        }
    }

    UiPaneData& PaneOf(Layout& l, u32 i) {
        return l.file.At< UiPaneData >(l.panes + i * sizeof(UiPaneData));
    }

    void TestLayouts() {
        Layout good = MakeLayout({"RootPane", "Pic", "Child"});
        check(Passes(good.file, static_cast< u32 >(good.file.bytes.size())), "a whole layout passes");

        Refused("a parent after its pane", "its parent", [](Layout& l, u32&) { PaneOf(l, 2).mParent = 2; });
        Refused("a second root", "its parent", [](Layout& l, u32&) { PaneOf(l, 1).mParent = cUiNone; });
        Refused("a link past the panes", "a link past", [](Layout& l, u32&) { PaneOf(l, 0).mFirstChild = 3; });
        Refused("a subtree past the panes", "a link past", [](Layout& l, u32&) { PaneOf(l, 0).mSubtreeEnd = 4; });
        Refused("a group member past the panes", "group 0: pane 3 of 3", [](Layout& l, u32&) { l.file.At< u32 >(l.members + 4) = 3; });
        Refused("a picture's material past the list", "material 1 of 1", [](Layout& l, u32&) { l.file.At< UiPictureData >(l.picture).mMaterial = 1; });
        Refused("a map's texture past the names", "texture 1 of 1", [](Layout& l, u32&) {
            UiMaterialData& m = l.file.At< UiMaterialData >(l.materials);
            l.file.At< UiMapData >(m.mMaps.mOffset).mTexture = 1;
        });
        Refused("coordinates past the file", "coordinate sets", [](Layout& l, u32&) { l.file.At< UiPictureData >(l.picture).mCoords = UiDataList{1000, 4}; });
        Refused("user data past the file", "user data", [](Layout& l, u32&) { PaneOf(l, 2).mUserData = UiDataList{1u << 30, 4}; });
        Refused("a pane count past the file", "panes at", [](Layout& l, u32&) { l.file.At< UiLayoutHeader >(0).mPaneCount = 1u << 20; });
        Refused("a cut file", "past the file", [](Layout&, u32& bytes) { bytes -= 4; });
        Refused("strings without a terminator", "terminator", [](Layout& l, u32&) {
            UiLayoutHeader& h = l.file.At< UiLayoutHeader >(0);
            l.file.bytes[h.mStrings + h.mStringBytes - 1] = 'x';
        });
        Refused("a name past the strings", "its name", [](Layout& l, u32&) { PaneOf(l, 1).mName = 1u << 20; });
        Refused("a name table with no empty slot", "slots", [](Layout& l, u32&) { l.file.At< UiLayoutHeader >(0).mMaterialSlots = 1; });
        Refused("a name table entry past the list", "the pane table", [](Layout& l, u32&) {
            UiLayoutHeader& h = l.file.At< UiLayoutHeader >(0);
            l.file.At< u32 >(h.mPaneTable) = 4;
        });
        Refused("another version", "version", [](Layout& l, u32&) { l.file.At< UiLayoutHeader >(0).mVersion = 3; });
        Refused("a pane kind past the kinds", "kind", [](Layout& l, u32&) { PaneOf(l, 2).mKind = static_cast< UiPaneKind >(9); });

        // Past the console's limits: 70,000 panes (more than a 16-bit index holds), two names alike in their first
        // 16 characters, 20 bytes of user data. Each long name finds its own pane.
        std::vector< std::string > names = {"RootPane", "Pic"};
        for (u32 i = 2; i < 70000; ++i) {
            names.push_back("P" + std::to_string(i));
        }
        names[69998] = "SixteenCharsLongA_first";
        names[69999] = "SixteenCharsLongA_second";
        Layout big = MakeLayout(names, 69999, 20);
        check(Passes(big.file, static_cast< u32 >(big.file.bytes.size())), "a layout of 70,000 panes passes");
        const UiLayoutHeader* pBig = reinterpret_cast< const UiLayoutHeader* >(big.file.bytes.data());
        check(uiFindPane(pBig, "SixteenCharsLongA_first") == 69998, "the first long name finds its pane");
        check(uiFindPane(pBig, "SixteenCharsLongA_second") == 69999, "the second long name finds its own pane");
        check(uiFindPane(pBig, "P65537") == 65537, "a pane past 65,535 is found");
        check(uiFindPane(pBig, "SixteenCharsLongA") == cUiNone, "a name's first 16 characters find none");
        const UiPaneData& rLast = PaneOf(big, 69999);
        Ui::NameText< Ui::cNameInline > userData;
        userData.set(reinterpret_cast< const char* >(big.file.bytes.data() + rLast.mUserData.mOffset), rLast.mUserData.mCount);
        check(strcmp(userData, "abcdefghijklmnopqrst") == 0, "20 bytes of user data read back whole");
    }

    // An animation of one content: a texture pattern over two images, its keys `first` and `second`.
    Builder MakeAnimation(u32 first, u32 second, u8 step = 1) {
        Builder f;
        f.Add(UiAnimationHeader{});
        const char pool[] = "Mat\0a.tpl\0b.tpl";
        const u32 strings = f.Add(pool, sizeof(pool), 4);
        const u32 names[2] = {4, 10};
        const u32 files = f.Add(names);
        const UiStepKey keys[2] = {{0.0f, first}, {5.0f, second}};
        const u32 keysAt = f.Add(keys);
        UiAnimTargetData target = {};
        target.mStep = step;
        target.mKeyCount = 2;
        target.mKeys = keysAt;
        const u32 targets = f.Add(target);
        const UiAnimInfoData info = {UiAnimKind_TexturePattern, 1, targets};
        const u32 infos = f.Add(info);
        const UiAnimContentData content = {0, 1, 1, infos};
        const u32 contents = f.Add(content);
        UiAnimationHeader& h = f.At< UiAnimationHeader >(0);
        h.mMagic = cUiAnimationMagic;
        h.mVersion = cUiDataVersion;
        h.mFrameSize = 10;
        h.mFileCount = 2;
        h.mFiles = files;
        h.mContentCount = 1;
        h.mContents = contents;
        h.mStrings = strings;
        h.mStringBytes = sizeof(pool);
        return f;
    }

    void TestAnimations() {
        UiProblem problem;
        Builder good = MakeAnimation(0, 1);
        check(uiCheckAnimation(good.bytes.data(), static_cast< u32 >(good.bytes.size()), problem), "a whole animation passes");
        Builder key = MakeAnimation(0, 2);
        check(!uiCheckAnimation(key.bytes.data(), static_cast< u32 >(key.bytes.size()), problem) && strstr(problem.mText, "image 2 of 2"),
              "a texture-pattern key past the images is refused");
        Builder hermite = MakeAnimation(0, 1, 0);
        check(!uiCheckAnimation(hermite.bytes.data(), static_cast< u32 >(hermite.bytes.size()), problem), "a texture pattern of curve keys is refused");
        check(!uiCheckAnimation(good.bytes.data(), static_cast< u32 >(good.bytes.size()) - 4, problem), "a cut animation is refused");
        Builder many = MakeAnimation(0, 1);
        many.At< UiAnimationHeader >(0).mContentCount = 65536;
        check(!uiCheckAnimation(many.bytes.data(), static_cast< u32 >(many.bytes.size()), problem), "65,536 contents past the file are refused");
    }

    // A layout texture file of one image, its record `recordBytes` long.
    Builder MakeTextureFile() {
        Builder f;
        const UiTextureFileHeader head = {cUiTextureFileMagic, cUiTextureFileVersion, 1, 0};
        f.Add(head);
        NebulaTextureInfo info = {};
        info.magic = NEBULA_TEXTURE_INFO_MAGIC;
        info.version = NEBULA_TEXTURE_INFO_VERSION;
        info.width = 4;
        info.height = 4;
        info.levels = 1;
        info.lod_bias = -1.0f;
        const u32 infoAt = f.Add(info);
        NebulaTexture record = {};
        memcpy(record.magic, NEBULA_TEXTURE_MAGIC, 8);
        record.size = sizeof(NebulaTexture) + 64;
        const u32 recordAt = f.Add(record, 32);
        f.bytes.resize(recordAt + record.size);
        f.At< NebulaTextureInfo >(infoAt).image_at = recordAt - infoAt;
        return f;
    }

    void TestTextureFiles() {
        UiProblem problem;
        Builder good = MakeTextureFile();
        const u32 bytes = static_cast< u32 >(good.bytes.size());
        check(uiCheckTextureFile(good.bytes.data(), bytes, problem), "a whole layout texture file passes");
        check(good.At< NebulaTextureInfo >(16).lod_bias == -1.0f, "a negative bias is kept as a float");
        Builder none = MakeTextureFile();
        none.At< UiTextureFileHeader >(0).mCount = 0;
        check(!uiCheckTextureFile(none.bytes.data(), bytes, problem), "a layout texture file without an image is refused");
        Builder far = MakeTextureFile();
        far.At< NebulaTextureInfo >(16).image_at = 1u << 24;
        check(!uiCheckTextureFile(far.bytes.data(), bytes, problem), "an image's record past the file is refused");
        check(!uiCheckTextureFile(good.bytes.data(), bytes - 8, problem), "a cut record is refused");
        Builder old = MakeTextureFile();
        old.At< u32 >(0) = 2142000;
        check(!uiCheckTextureFile(old.bytes.data(), bytes, problem), "the disc's TPL is refused");
    }

    // A pane's alpha (P-218): a byte comes back unchanged, a float setter keeps its value and rounds at the draw as
    // the Nebula screens' former toAlpha did, and the clamp holds a value past either end.
    void TestPaneAlpha() {
        bool bytes = true;
        for (u32 v = 0; v < 256; v++) {
            bytes = bytes && Ui::AlphaByte(Ui::AlphaOfByte(static_cast< u8 >(v))) == v;
        }
        check(bytes, "every alpha byte comes back unchanged");
        check(Ui::AlphaClamp(0.3f) == 0.3f, "an alpha set as a float is kept whole");
        check(Ui::AlphaByte(0.62f) == 158 && Ui::AlphaByte(0.999f) == 255 && Ui::AlphaByte(0.001f) == 0,
              "the draw's byte is the float rounded");
        check(Ui::AlphaClamp(-0.5f) == 0.0f && Ui::AlphaClamp(1.5f) == 1.0f, "an alpha past either end is clamped");
    }

    // Each part of a material's block, at its offset, holds its count of whole entries (their own sizes) before the next
    // part starts, 4-aligned, and the block's bytes reach past the last: no part is written past the block or over another.
    void TestMaterialStorage() {
        using namespace Ui::detail;
        const u32 cSizes[StoragePart_End] = {sizeof(Ui::TexMap),       sizeof(Ui::TexSRT),    sizeof(Ui::TexCoordGen),
                                             sizeof(Ui::ChanCtrl),     sizeof(Color8),        sizeof(Ui::AlphaCompare),
                                             sizeof(Ui::BlendMode),    sizeof(Ui::TexSRT)};
        bool whole = true;
        for (u32 lists = 0; lists < 4 * 4 * 4 * 3; lists++) {
            for (u32 singles = 0; singles < 16; singles++) {
                const StorageNums nums = {lists % 4, lists / 4 % 4, lists / 16 % 4, lists / 64,
                                          singles & 1, singles >> 1 & 1, singles >> 2 & 1, singles >> 3 & 1};
                for (u32 part = 0; part < StoragePart_End; part++) {
                    const StoragePart p = static_cast< StoragePart >(part);
                    const u32 at = StorageOffset(nums, p);
                    const u32 end = at + StorageCount(nums, p) * cSizes[part];
                    whole = whole && at % 4 == 0 && end <= StorageOffset(nums, static_cast< StoragePart >(part + 1)) &&
                            end <= StorageBytes(nums);
                }
            }
        }
        check(whole, "every part of a material's block whole, in its own place, inside the block");
        // The title logo's star fill: an alpha compare and a blend after it; the blend inside the block.
        const StorageNums logo = {2, 2, 2, 0, 1, 1, 1, 1};
        check(StorageOffset(logo, StoragePart_BlendMode) >= StorageOffset(logo, StoragePart_AlphaCompare) + sizeof(Ui::AlphaCompare) &&
                  StorageOffset(logo, StoragePart_BlendMode) + sizeof(Ui::BlendMode) <= StorageBytes(logo),
              "a blend after an alpha compare lies inside the block");
    }
}  // namespace

int main() {
    TestLayouts();
    TestAnimations();
    TestTextureFiles();
    TestPaneAlpha();
    TestMaterialStorage();
    if (sFailures != 0) {
        printf("%d failures\n", sFailures);
        return 1;
    }
    printf("ui_data_check: all passed\n");
    return 0;
}
