// Nebula Rich Text: the description language of mods and modpacks (CONTRACT-M1-M2 5), read as luma-validate reads it
// (crates/luma-validate/src/rich.rs): line based and deterministic, one reading of a text in the validator and in the
// game. Anything the grammar does not name is plain text; the shapes that look like markup but are not allowed are
// problems by name (Rich.* rows of localization/NebulaText.tsv), and the game shows the text as read regardless.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace galaxy::rich_text {

// The longest text read (a description file's limit), the most blocks, the longest line in characters.
inline constexpr std::size_t kMaxText = 64u << 10u;
inline constexpr std::size_t kMaxBlocks = 400u;
inline constexpr std::size_t kMaxLine = 2000u;

// The badge colours, in the palette's order: a badge's `color` indexes this.
inline constexpr const char* kBadgeColors[7] = {"gold", "cyan", "green", "red", "purple", "blue", "gray"};

enum class Callout : std::uint8_t { Note, Tip, Warning, Quote };

struct Inline {
    enum class Kind : std::uint8_t { Text, Bold, Italic, Strike, Code, Link, Badge, Color };
    Kind kind = Kind::Text;
    std::string text;               // Text, Code, Badge: its words (UTF-8)
    std::string url;                // Link
    std::uint32_t value = 0;        // Badge: index of kBadgeColors; Color: 0xRRGGBB
    std::vector<Inline> children;   // Bold, Italic, Strike, Color; Link: its label
    bool operator==(const Inline&) const = default;
};

struct Block {
    enum class Kind : std::uint8_t { Heading, Paragraph, Bullet, Numbered, Callout, Picture, Separator };
    Kind kind = Kind::Paragraph;
    std::uint32_t level = 0;                // Heading: 1 to 3
    std::uint32_t number = 0;               // Numbered: 1 to 99
    Callout callout = Callout::Note;        // Callout
    std::vector<Inline> text;               // Heading, Paragraph, Bullet, Numbered
    std::vector<std::vector<Inline>> lines; // Callout: each a line of the card
    std::string caption;                    // Picture
    std::string path;                       // Picture: media/<name>
    std::uint32_t line = 0;                 // Picture: its line, 1-based
    bool operator==(const Block&) const = default;
};

// A reason the text is refused, where (1-based), and what was there (at most 40 characters).
struct Problem {
    std::uint32_t line = 0;
    std::uint32_t column = 0;
    const char* why = "";
    std::string found;
};

struct Doc {
    std::vector<Block> blocks;
    std::vector<Problem> problems;
};

// Reads a text (UTF-8; a byte that is not UTF-8 reads as U+FFFD). Never throws but for memory; every problem is in
// Doc::problems (none: the validator accepts it).
[[nodiscard]] Doc parse(std::string_view text);

// The links the game opens: https:// or http://, a host of ASCII letters, digits, - and ., an optional port, no
// userinfo, no space or control character, at most 2048 bytes.
[[nodiscard]] bool link_ok(std::string_view url);
// A picture the text may show: media/<name>.(png|jpg|jpeg|webp), one level.
[[nodiscard]] bool picture_path_ok(std::string_view path);

// A block's runs as plain words: a link's label, a badge's text, code as written.
[[nodiscard]] std::string plain(const std::vector<Inline>& runs);

// The words a card's kind is shown with, in the played language.
struct Labels {
    std::string note;
    std::string tip;
    std::string warning;
};
// A text as a page of plain lines, for a window that shows no styles: blocks a blank line apart (a list's items a line
// apart), "- " before a bullet, its number before a numbered item, a card's kind then its lines, a link as its label
// and its address, a badge in brackets. Pictures are left out (the page shows them on their own).
[[nodiscard]] std::string to_text(const Doc& doc, const Labels& labels);
// The same page with the marks the game's ABOUT window draws styled (native/petari/include/Game/Screen/
// NebulaRichPage.hpp: U+0001 and a line's kind at its start, U+0002 and a mark's letter to open one, U+0003 to close it):
// headings, a card's label and lines, the line across the page, bold, italic, struck, code, a link's label (its address
// after it in brackets, as to_text has it), a colour and a badge. The text itself holds no character under U+0020
// (parse refuses them; any left is dropped).
[[nodiscard]] std::string to_styled(const Doc& doc, const Labels& labels);

}  // namespace galaxy::rich_text
