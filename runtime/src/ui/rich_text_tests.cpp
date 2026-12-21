// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Nebula Rich Text (rich_text.h) read as luma-validate reads it: each case here is one of rich.rs's own tests, with
// the same text and the same answer, so the validator and the game cannot read a description two ways.
#include "galaxy/ui/rich_text.h"

#include <chrono>
#include <iterator>
#include <cstdio>
#include <string>
#include <vector>

namespace {
int s_failures = 0;
void expect(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        ++s_failures;
    }
}

using namespace galaxy::rich_text;

std::vector<std::string> whys(const std::string& text) {
    std::vector<std::string> out;
    for (const Problem& p : parse(text).problems) out.emplace_back(p.why);
    return out;
}

bool whys_are(const std::string& text, std::vector<std::string> want) {
    const std::vector<std::string> got = whys(text);
    if (got == want) return true;
    std::fprintf(stderr, "  text: %.60s\n  got:", text.c_str());
    for (const std::string& w : got) std::fprintf(stderr, " %s", w.c_str());
    std::fprintf(stderr, "\n");
    return false;
}

Inline words(const char* text) {
    Inline run;
    run.text = text;
    return run;
}

Inline wrapped(Inline::Kind kind, std::vector<Inline> children) {
    Inline run;
    run.kind = kind;
    run.children = std::move(children);
    return run;
}

bool has(const std::vector<Inline>& runs, const Inline& want) {
    for (const Inline& run : runs) {
        if (run == want) return true;
    }
    return false;
}

void every_form_reads() {
    const Doc doc = parse(
        "# Title\n## Sub\n### Third\n\nA **bold** and *italic* and `code` and ~~gone~~ line\ncontinued.\n\n- one\n- two\n  more\n"
        "1. first\n2. second\n\n> [!TIP]\n> Try this.\n> And that.\n\n![The dome](media/dome.webp)\n---\n"
        "[badge:gold]NEW[/badge] [color:#7FD4FF]blue [Site](https://example.com/a)[/color] \\*literal\\*");
    expect(doc.problems.empty(), "every form reads without a problem");
    expect(doc.blocks.size() == 12u, "every form: 12 blocks");
    if (doc.blocks.size() != 12u) return;
    expect(doc.blocks[0].kind == Block::Kind::Heading && doc.blocks[0].level == 1u, "a level 1 heading");
    expect(doc.blocks[2].kind == Block::Kind::Heading && doc.blocks[2].level == 3u, "a level 3 heading");
    expect(doc.blocks[3].kind == Block::Kind::Paragraph, "a paragraph over two lines");
    const std::vector<Inline>& runs = doc.blocks[3].text;
    expect(has(runs, wrapped(Inline::Kind::Bold, {words("bold")})), "bold");
    expect(has(runs, wrapped(Inline::Kind::Italic, {words("italic")})), "italic");
    Inline code;
    code.kind = Inline::Kind::Code;
    code.text = "code";
    expect(has(runs, code), "code");
    expect(has(runs, wrapped(Inline::Kind::Strike, {words("gone")})), "struck through");
    expect(plain(runs) == "A bold and italic and code and gone line continued.", "the paragraph's lines joined by a space");
    expect(doc.blocks[5].kind == Block::Kind::Bullet && doc.blocks[5].text == std::vector<Inline>{words("two more")},
           "an indented line continues its item");
    expect(doc.blocks[7].kind == Block::Kind::Numbered && doc.blocks[7].number == 2u, "a numbered item keeps its number");
    expect(doc.blocks[8].kind == Block::Kind::Callout && doc.blocks[8].callout == Callout::Tip && doc.blocks[8].lines.size() == 2u,
           "a TIP card, a line each");
    expect(doc.blocks[9].kind == Block::Kind::Picture && doc.blocks[9].path == "media/dome.webp" &&
               doc.blocks[9].caption == "The dome" && doc.blocks[9].line == 18u,
           "a picture with its caption and line");
    expect(doc.blocks[10].kind == Block::Kind::Separator, "a separator");
    const std::vector<Inline>& last = doc.blocks[11].text;
    expect(!last.empty() && last[0].kind == Inline::Kind::Badge && last[0].value == 0u && last[0].text == "NEW", "a gold badge");
    expect(last.size() >= 3u && last[2].kind == Inline::Kind::Color && last[2].value == 0x7FD4FFu, "a colour");
    expect(last.size() >= 3u && last[2].children.size() == 2u && last[2].children[1].kind == Inline::Kind::Link &&
               last[2].children[1].url == "https://example.com/a" && plain(last[2].children[1].children) == "Site",
           "a link inside the colour");
    expect(!last.empty() && last.back() == words(" *literal*"), "escaped marks are plain text");
}

void markup_that_is_not_the_language_is_refused_by_name() {
    expect(whys_are("<script>alert(1)</script>", {"Rich.Html"}), "HTML");
    expect(whys_are("a <b>bold</b>", {"Rich.Html"}), "an HTML tag");
    expect(whys_are("1 < 2 and 3 > 2", {}), "a lone < is text");
    expect(whys_are("[link](javascript:alert(1))", {"Rich.Link"}), "a script link");
    expect(whys_are("[link](https://user@example.com)", {"Rich.Link"}), "a link with userinfo");
    expect(whys_are("[link](media/x.png)", {"Rich.Link"}), "a link to a file");
    expect(whys_are("**open", {"Rich.Unclosed"}), "an open bold");
    expect(whys_are("`open", {"Rich.Unclosed"}), "an open code");
    expect(whys_are("**a *b** c*", {"Rich.Crossed", "Rich.Unclosed"}), "crossed marks");
    expect(whys_are("[size:20]big", {"Rich.UnknownTag"}), "a tag the language does not have");
    expect(whys_are("[badge:pink]X[/badge]", {"Rich.BadgeColor"}), "a badge colour not in the palette");
    expect(whys_are("[color:red]x[/color]", {"Rich.Color", "Rich.CloseWithoutOpen"}), "a colour by name");
    expect(whys_are("![x](../secret.png)", {"Rich.Picture"}), "a picture outside media/");
    expect(whys_are("![x](media/a.gif)", {"Rich.Picture"}), "a GIF");
    expect(whys_are("see ![x](media/a.png) here", {"Rich.PictureAlone"}), "a picture inside a line");
    expect(whys_are("> [!DANGER]\n> x", {"Rich.CalloutKind"}), "a card kind not in the language");
    expect(whys_are("a\x07" "b", {"Rich.Control"}), "a control character");
    expect(whys_are(std::string(kMaxLine + 1u, 'x'), {"Rich.LongLine"}), "a line over the limit");
    std::string many;
    for (std::size_t i = 0; i < kMaxBlocks + 5u; ++i) many += "p\n\n";
    expect(whys_are(many, {"Rich.TooManyBlocks"}), "too many blocks");
}

void a_problem_names_its_line_and_column() {
    const Doc doc = parse("fine\n\nthen <b>\n");
    expect(doc.problems.size() == 1u && doc.problems[0].line == 3u && doc.problems[0].column == 6u &&
               std::string(doc.problems[0].why) == "Rich.Html" && doc.problems[0].found == "<b>",
           "a problem names its line and column");
    // Columns count characters, not bytes (rich.rs's chars()).
    const Doc wide = parse("\xC3\xA9\xC3\xA9 <b>");
    expect(wide.problems.size() == 1u && wide.problems[0].column == 4u, "a column counts characters");
}

void crlf_and_lf_read_alike() {
    const Doc a = parse("# T\r\n\r\n- a\r\n- b\r\n");
    const Doc b = parse("# T\n\n- a\n- b\n");
    expect(a.blocks == b.blocks && a.problems.empty() && b.problems.empty(), "CRLF and LF read alike");
}

void no_input_makes_it_fail() {
    const char* const pieces[] = {"**", "*", "~~", "`", "[", "]", "(", ")", "[badge:", "[/badge]", "[color:#", "[/color]",
                                  "![", "> ", "# ", "- ", "1. ", "\\", "<", "\n", "\xC3\xA9", "ok"};
    std::uint32_t seed = 0x12345678u;
    for (int round = 0; round < 4000; ++round) {
        std::string text;
        for (std::uint32_t k = 0; k < seed % 24u; ++k) {
            seed = seed * 1103515245u + 12345u;
            text += pieces[(seed >> 8u) % (sizeof(pieces) / sizeof(pieces[0]))];
        }
        (void)parse(text);
    }
    // Bytes that are not UTF-8 read as U+FFFD, not as a fault.
    (void)parse("\xFF\xFE\x80 **\xC3");
    expect(true, "no input makes it fail");
}

void as_a_page() {
    const Doc doc = parse(
        "# Moon Jump\n\nJump **higher** on [badge:green]low[/badge] gravity.\n\n- one\n- two\n1. first\n\n> [!WARNING]\n> Saves differ.\n"
        "\n![Dome](media/dome.png)\n---\nSee [the site](https://example.com) or https://example.com.\n\n> quoted");
    const std::string page = to_text(doc, {"Note", "Tip", "Warning"});
    expect(page == "Moon Jump\n\nJump higher on [low] gravity.\n\n- one\n- two\n1. first\n\nWarning:\nSaves differ.\n\n"
                   "See the site (https://example.com) or https://example.com.\n\nquoted",
           "a text as a page of plain lines");
    if (page.find("Dome") != std::string::npos) expect(false, "a picture is not in the page's text");
}

void as_a_styled_page() {
    const Doc doc = parse(
        "# Moon Jump\n\nJump **higher** on [badge:green]low[/badge] gravity.\n\n- one\n- *two*\n1. ~~first~~\n\n"
        "> [!WARNING]\n> Saves differ.\n> Twice.\n\n![Dome](media/dome.png)\n---\n"
        "### See [the site](https://example.com), [here](https://example.com) or `a b`.\n\n"
        "> quoted\n\n[color:#7FD4FF]blue [badge:gray]X[/badge][/color]");
    const std::string page = to_styled(doc, {"Note", "Tip", "Warning"});
    expect(page == "\x01" "1Moon Jump\n\nJump \x02" "bhigher\x03 on \x02g2low\x03 gravity.\n\n- one\n- \x02itwo\x03\n"
                   "1. \x02sfirst\x03\n\n\x01WWarning\n\x01wSaves differ.\n\x01wTwice.\n\n\x01-\n\n"
                   "\x01" "3See \x02lthe site\x03 (https://example.com), \x02lhere\x03 (https://example.com) or \x02" "ca b\x03.\n\n"
                   "\x01qquoted\n\n\x02k7FD4FFblue \x02g6X\x03\x03",
           "a text as a styled page: its marks for the game's ABOUT window");
    if (page.find("Dome") != std::string::npos) expect(false, "a picture is not in the styled page's text");
    // Without marks it reads as the plain page does, but for the card's label (no colon) and the line across the page.
    std::string bare;
    for (std::size_t i = 0; i < page.size(); ++i) {
        const char c = page[i];
        if (c == '\x01' || (c == '\x02' && i + 1 < page.size())) {
            const char what = page[++i];
            if (c == '\x02' && what == 'k') i += 6;
            if (c == '\x02' && what == 'g') ++i;
            if (c == '\x01' && what == '-') bare += "---";
            continue;
        }
        if (c != '\x03') bare += c;
    }
    expect(bare.find("Jump higher on low gravity.") != std::string::npos && bare.find("Warning\nSaves differ.") != std::string::npos,
           "the marks hold the plain page's words");
}

void links_and_pictures() {
    expect(link_ok("https://example.com/a?b#c") && link_ok("http://a.b:8080/x"), "web links");
    expect(!link_ok("https://example") && !link_ok("https://-a.com") && !link_ok("https://a.com:") &&
               !link_ok("https://a.com:123456") && !link_ok("https://a .com") && !link_ok("ftp://a.com"),
           "links the game does not open");
    expect(picture_path_ok("media/a.PNG") && picture_path_ok("media/b.jpeg") && !picture_path_ok("media/.png") &&
               !picture_path_ok("media/x/a.png") && !picture_path_ok("a.png"),
           "picture paths");
}
}  // namespace

void write(const std::vector<Inline>& runs, std::string* out) {
    for (const Inline& run : runs) {
        *out += std::to_string(static_cast<int>(run.kind)) + "|" + run.text + "|" + run.url + "|" + std::to_string(run.value) + "{";
        write(run.children, out);
        *out += "}";
    }
}

// Random texts read as they did when each mark searched the rest of its paragraph: the number is that reading's.
void marks_found_once_read_as_marks_searched_for() {
    constexpr const char* kPieces[] = {"**",      "*",       "~~",       "`",  "[",    "](", ")",    "[badge:gold]", "[badge:", "[/badge]", "[color:#112233]",
                                       "[color:", "[/color]", "![", "\\", "]", "word", "\xC3\xA9"};
    std::uint32_t seed = 0x0badcafeu;
    std::uint64_t sum = 0xcbf29ce484222325ull;
    for (int i = 0; i < 3000; ++i) {
        std::string text;
        for (int k = 0; k < 20; ++k) {
            seed = seed * 1103515245u + 12345u;
            text += kPieces[(seed >> 8u) % std::size(kPieces)];
        }
        const Doc doc = parse(text);
        std::string said;
        for (const auto& block : doc.blocks) write(block.text, &said);
        for (const auto& problem : doc.problems) said += std::string(problem.why) + std::to_string(problem.column) + problem.found;
        for (const char c : said) sum = (sum ^ static_cast<unsigned char>(c)) * 0x100000001b3ull;
    }
    char found[17];
    std::snprintf(found, sizeof(found), "%016llx", static_cast<unsigned long long>(sum));
    expect(std::string(found) == "8dbe05c9732eee2e", found);
}

// C-43: the longest text of open marks.
void open_marks_do_not_search_the_rest_each_time() {
    for (const char* const mark : {"[", "![", "`", "[color:", "[badge:", "[a"}) {
        std::string text;
        while (text.size() < kMaxText - 300u) {
            for (int i = 0; i < 30; ++i) text += mark;
            text += '\n';
        }
        const auto began = std::chrono::steady_clock::now();
        (void)parse(text);
        expect(std::chrono::steady_clock::now() - began < std::chrono::milliseconds(300), mark);
    }
}

int main() {
    every_form_reads();
    markup_that_is_not_the_language_is_refused_by_name();
    a_problem_names_its_line_and_column();
    crlf_and_lf_read_alike();
    no_input_makes_it_fail();
    marks_found_once_read_as_marks_searched_for();
    open_marks_do_not_search_the_rest_each_time();
    links_and_pictures();
    as_a_page();
    as_a_styled_page();
    if (s_failures != 0) {
        std::fprintf(stderr, "rich text tests FAILED (%d)\n", s_failures);
        return 1;
    }
    std::puts("rich text tests passed");
    return 0;
}
