// Game/System/LumaTable.hpp: a mod's cooked table checked cell by cell before it is read (M-088). Before it, a .luma's
// hand-made .subs or .events whose text cell pointed past its words was read as is: a movie's subtitle or a clip's
// event name read from outside the file, in host code.
#include "Game/System/LumaTable.hpp"

#include <cstdio>
#include <cstring>
#include <vector>

namespace {
    int failures = 0;

    void expect(bool ok, const char* what) {
        if (!ok) {
            std::printf("FAIL: %s\n", what);
            failures++;
        }
    }

    // A table of `rows` rows: an int column "frame" and a text column "event", words "a\0bb\0".
    std::vector< unsigned char > table(u32 rows, u32 textCell) {
        const u32 columns = 2;
        const u32 rowsAt = sizeof(TableData) + columns * sizeof(TableColumn);
        const char words[] = "a\0bb";  // with its NUL: 5 bytes
        const u32 textAt = rowsAt + rows * columns * 4u;
        std::vector< unsigned char > out(textAt + sizeof(words), 0);
        TableData head = {};
        std::memcpy(head.mMagic, "NTBL", 4);
        head.mRows = rows;
        head.mColumns = columns;
        head.mRowsAt = rowsAt;
        head.mTextAt = textAt;
        head.mTextSize = sizeof(words);
        std::memcpy(out.data(), &head, sizeof(head));
        TableColumn column[2] = {};
        column[0].mKind = TableKind_Int;
        column[0].mWidth = 32;
        column[1].mKind = TableKind_Text;
        std::memcpy(out.data() + sizeof(TableData), column, sizeof(column));
        for (u32 r = 0; r < rows; r++) {
            const u32 cells[2] = {r * 10u, r + 1u == rows ? textCell : 2u};
            std::memcpy(out.data() + rowsAt + r * 8u, cells, 8u);
        }
        std::memcpy(out.data() + textAt, words, sizeof(words));
        return out;
    }

    bool fits(const std::vector< unsigned char >& file) {
        return luma::tableFits(file.data(), static_cast< u32 >(file.size()));
    }
}  // namespace

int main() {
    expect(fits(table(3, 0)), "the cook's table: every cell inside");
    expect(fits(table(3, 4)), "a text cell at the last NUL: an empty text, inside");
    expect(!fits(table(3, 5)), "a text cell at the words' end: outside");
    expect(!fits(table(3, 0xFFFFFF00u)), "a text cell far past the file (the audit's 0xFFFFFF00)");
    expect(fits(table(0, 0)), "no rows: nothing to read");
    {
        std::vector< unsigned char > file = table(3, 0);
        TableData head;
        std::memcpy(&head, file.data(), sizeof(head));
        head.mRows = 1000000u;
        std::memcpy(file.data(), &head, sizeof(head));
        expect(!fits(file), "rows past the file");
    }
    {
        std::vector< unsigned char > file = table(3, 0);
        file[file.size() - 1u] = 'x';
        expect(!fits(file), "words without their last NUL");
    }
    {
        std::vector< unsigned char > file = table(3, 0);
        expect(!fits(std::vector< unsigned char >(file.begin(), file.end() - 1)), "a file cut short");
        file[0] = 'X';
        expect(!fits(file), "not NTBL");
    }
    {
        std::vector< unsigned char > file = table(2, 0);
        TableData head;
        std::memcpy(&head, file.data(), sizeof(head));
        head.mTextSize = 0;
        std::memcpy(file.data(), &head, sizeof(head));
        expect(!fits(file), "a text column with no words");
    }
    expect(!luma::tableFits(nullptr, 100u), "no file");
    if (failures == 0) {
        std::printf("cooked table checks: all passed\n");
    }
    return failures == 0 ? 0 : 1;
}
