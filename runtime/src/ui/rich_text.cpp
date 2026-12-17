// Nebula Rich Text (rich_text.h): rich.rs's reading, step for step, so the validator and the game read a text alike.
// The text is read as characters (Unicode scalar values), as Rust's chars() reads it; columns count characters.
#include "galaxy/ui/rich_text.h"

#include <algorithm>
#include <cstdio>
#include <iterator>
#include <optional>
#include <utility>

namespace galaxy::rich_text {
namespace {

using Chars = std::u32string;
using View = std::u32string_view;

Chars decode(std::string_view text) {
    Chars out;
    out.reserve(text.size());
    std::size_t i = 0;
    while (i < text.size()) {
        const auto byte = static_cast<unsigned char>(text[i]);
        std::size_t length = byte < 0x80u ? 1u : (byte >> 5u) == 0x6u ? 2u : (byte >> 4u) == 0xEu ? 3u : (byte >> 3u) == 0x1Eu ? 4u : 0u;
        char32_t c = length == 1u ? byte : length == 2u ? (byte & 0x1Fu) : length == 3u ? (byte & 0x0Fu) : (byte & 0x07u);
        bool good = length != 0u && i + length <= text.size();
        for (std::size_t k = 1u; good && k < length; ++k) {
            const auto next = static_cast<unsigned char>(text[i + k]);
            good = (next & 0xC0u) == 0x80u;
            c = (c << 6u) | (next & 0x3Fu);
        }
        static constexpr char32_t kLeast[5] = {0, 0, 0x80, 0x800, 0x10000};
        if (good && (c < kLeast[length] || c > 0x10FFFFu || (c >= 0xD800u && c <= 0xDFFFu))) good = false;
        if (!good) {
            out.push_back(0xFFFDu);
            ++i;
            continue;
        }
        out.push_back(c);
        i += length;
    }
    return out;
}

void append(std::string& out, char32_t c) {
    if (c < 0x80u) {
        out.push_back(static_cast<char>(c));
    } else if (c < 0x800u) {
        out.push_back(static_cast<char>(0xC0u | (c >> 6u)));
        out.push_back(static_cast<char>(0x80u | (c & 0x3Fu)));
    } else if (c < 0x10000u) {
        out.push_back(static_cast<char>(0xE0u | (c >> 12u)));
        out.push_back(static_cast<char>(0x80u | ((c >> 6u) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (c & 0x3Fu)));
    } else {
        out.push_back(static_cast<char>(0xF0u | (c >> 18u)));
        out.push_back(static_cast<char>(0x80u | ((c >> 12u) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((c >> 6u) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (c & 0x3Fu)));
    }
}

std::string encode(View text) {
    std::string out;
    out.reserve(text.size());
    for (const char32_t c : text) append(out, c);
    return out;
}

std::size_t utf8_size(View text) {
    std::size_t bytes = 0;
    for (const char32_t c : text) bytes += c < 0x80u ? 1u : c < 0x800u ? 2u : c < 0x10000u ? 3u : 4u;
    return bytes;
}

// Rust's char::is_control (general category Cc) and char::is_whitespace (White_Space).
bool is_control(char32_t c) { return c < 0x20u || (c >= 0x7Fu && c <= 0x9Fu); }
bool is_whitespace(char32_t c) {
    return (c >= 0x09u && c <= 0x0Du) || c == 0x20u || c == 0x85u || c == 0xA0u || c == 0x1680u || (c >= 0x2000u && c <= 0x200Au) ||
           c == 0x2028u || c == 0x2029u || c == 0x202Fu || c == 0x205Fu || c == 0x3000u;
}
bool ascii_alpha(char32_t c) { return (c >= U'a' && c <= U'z') || (c >= U'A' && c <= U'Z'); }
bool ascii_digit(char32_t c) { return c >= U'0' && c <= U'9'; }
bool ascii_hex(char32_t c) { return ascii_digit(c) || (c >= U'a' && c <= U'f') || (c >= U'A' && c <= U'F'); }

View trim_start(View text) {
    std::size_t from = 0;
    while (from < text.size() && is_whitespace(text[from])) ++from;
    return text.substr(from);
}
View trim_end(View text) {
    std::size_t to = text.size();
    while (to > 0 && is_whitespace(text[to - 1u])) --to;
    return text.substr(0, to);
}
View trim(View text) { return trim_end(trim_start(text)); }
bool starts_with(View text, View prefix) { return text.substr(0, prefix.size()) == prefix; }
bool contains(View text, char32_t c) { return text.find(c) != View::npos; }

constexpr View kEscapable = U"\\*_`~[]()#>!-";

struct Parser {
    Doc doc;
    std::uint32_t line = 0;

    void problem(std::size_t column, const char* why, View found) {
        // One problem of a kind per line is enough to point at it.
        for (const Problem& p : doc.problems) {
            if (p.line == line && std::string_view(p.why) == why) return;
        }
        doc.problems.push_back({line, static_cast<std::uint32_t>(column + 1u), why, encode(found.substr(0, 40u))});
    }
};

Inline text_run(Chars text) {
    Inline run;
    run.text = encode(text);
    return run;
}

enum class Frame : std::uint8_t { Root, Bold, Italic, Strike, Color };
struct Open {
    Frame frame = Frame::Root;
    std::uint32_t rgb = 0;
    std::vector<Inline> children;
    std::size_t at = 0;
};

// A block's text (its lines joined by spaces) as inline runs; `columns` maps a character's place in `text` to its
// column on its line, for problems.
std::vector<Inline> read_inline(Parser& p, View chars, const std::vector<std::size_t>& columns) {
    const auto col = [&columns](std::size_t i) { return i < columns.size() ? columns[i] : std::size_t{0}; };
    std::vector<Open> stack(1);
    Chars plain;
    const auto flush = [&] {
        if (!plain.empty()) {
            stack.back().children.push_back(text_run(std::move(plain)));
            plain.clear();
        }
    };
    const auto starts = [&chars](std::size_t i, View s) {
        for (std::size_t k = 0; k < s.size(); ++k) {
            if (i + k >= chars.size() || chars[i + k] != s[k]) return false;
        }
        return true;
    };
    // Each mark's next place is looked for once: the reading only goes forward, so a place found (or none) holds until it is passed.
    // Without it a paragraph of open brackets searched its whole rest for each (C-43).
    struct Mark {
        View mark;
        std::size_t since;
        std::size_t at;  // npos: none
    };
    std::vector<Mark> marks;
    const auto find = [&](std::size_t from, View s) -> std::optional<std::size_t> {
        Mark* known = nullptr;
        for (Mark& mark : marks) {
            if (mark.mark == s) known = &mark;
        }
        if (known == nullptr) {
            marks.push_back({s, from, chars.find(s, from)});
            known = &marks.back();
        } else if (from < known->since || (known->at != View::npos && known->at < from)) {
            *known = {s, from, chars.find(s, from)};
        }
        return known->at == View::npos ? std::nullopt : std::optional<std::size_t>(known->at);
    };
    const auto at = [&chars](std::size_t i) -> char32_t { return i < chars.size() ? chars[i] : char32_t{0xFFFFFFFFu}; };
    std::size_t i = 0;
    while (i < chars.size()) {
        const char32_t c = chars[i];
        if (c == U'\\' && i + 1u < chars.size() && contains(kEscapable, chars[i + 1u])) {
            plain.push_back(chars[i + 1u]);
            i += 2u;
            continue;
        }
        if (c == U'<' && i + 1u < chars.size() &&
            (ascii_alpha(chars[i + 1u]) || chars[i + 1u] == U'/' || chars[i + 1u] == U'!' || chars[i + 1u] == U'?')) {
            p.problem(col(i), "Rich.Html", chars.substr(i, 12u));
            plain.push_back(c);
            ++i;
            continue;
        }
        if (c == U'`') {
            if (const std::optional<std::size_t> end = find(i + 1u, U"`")) {
                flush();
                Inline code;
                code.kind = Inline::Kind::Code;
                code.text = encode(chars.substr(i + 1u, *end - i - 1u));
                stack.back().children.push_back(std::move(code));
                i = *end + 1u;
            } else {
                p.problem(col(i), "Rich.Unclosed", U"`");
                plain.push_back(c);
                ++i;
            }
            continue;
        }
        View written;
        Frame kind = Frame::Root;
        if (starts(i, U"**")) {
            written = U"**";
            kind = Frame::Bold;
        } else if (starts(i, U"~~")) {
            written = U"~~";
            kind = Frame::Strike;
        } else if (c == U'*') {
            written = U"*";
            kind = Frame::Italic;
        }
        if (kind != Frame::Root) {
            flush();
            if (stack.back().frame == kind) {
                Open done = std::move(stack.back());
                stack.pop_back();
                Inline node;
                node.kind = kind == Frame::Bold ? Inline::Kind::Bold : kind == Frame::Italic ? Inline::Kind::Italic : Inline::Kind::Strike;
                node.children = std::move(done.children);
                stack.back().children.push_back(std::move(node));
            } else if (std::any_of(stack.begin(), stack.end(), [kind](const Open& o) { return o.frame == kind; })) {
                // Closing a mark that is not the innermost one: the marks cross.
                p.problem(col(i), "Rich.Crossed", written);
                plain += written;
            } else {
                stack.push_back({kind, 0u, {}, i});
            }
            i += written.size();
            continue;
        }
        if (c == U'!' && at(i + 1u) == U'[') {
            p.problem(col(i), "Rich.PictureAlone", U"![");
            // The whole ![caption](path) is kept as text, not read again as a link.
            std::optional<std::size_t> end;
            if (const std::optional<std::size_t> mid = find(i + 2u, U"](")) end = find(*mid + 2u, U")");
            const std::size_t stop = end ? *end + 1u : i + 1u;
            plain += chars.substr(i, stop - i);
            i = stop;
            continue;
        }
        if (c == U'[') {
            // [/badge] never stands alone: a badge is read whole below. [/color] and ](url) close their frames.
            if (starts(i, U"[/color]")) {
                flush();
                if (stack.back().frame == Frame::Color) {
                    Open done = std::move(stack.back());
                    stack.pop_back();
                    Inline node;
                    node.kind = Inline::Kind::Color;
                    node.value = done.rgb;
                    node.children = std::move(done.children);
                    stack.back().children.push_back(std::move(node));
                } else {
                    p.problem(col(i), "Rich.CloseWithoutOpen", U"[/color]");
                }
                i += 8u;
                continue;
            }
            if (starts(i, U"[badge:")) {
                const std::optional<std::size_t> close = find(i, U"]");
                const std::optional<std::size_t> end = find(i, U"[/badge]");
                if (close && end && *close < *end) {
                    const View color = chars.substr(i + 7u, *close - i - 7u);
                    const View words = chars.substr(*close + 1u, *end - *close - 1u);
                    std::size_t index = std::size(kBadgeColors);
                    for (std::size_t k = 0; k < std::size(kBadgeColors); ++k) {
                        if (encode(color) == kBadgeColors[k]) index = k;
                    }
                    if (index == std::size(kBadgeColors)) {
                        p.problem(col(i), "Rich.BadgeColor", color);
                    } else if (!trim(words).empty() && words.size() <= 24u && !contains(words, U'[')) {
                        flush();
                        Inline badge;
                        badge.kind = Inline::Kind::Badge;
                        badge.value = static_cast<std::uint32_t>(index);
                        badge.text = encode(words);
                        stack.back().children.push_back(std::move(badge));
                    } else {
                        p.problem(col(i), "Rich.BadgeText", words);
                    }
                    i = *end + 8u;
                } else {
                    p.problem(col(i), "Rich.Unclosed", U"[badge:");
                    plain.push_back(c);
                    ++i;
                }
                continue;
            }
            if (starts(i, U"[color:")) {
                const std::optional<std::size_t> close = find(i, U"]");
                // A color is 7 characters: a value longer than the message shows is not taken whole.
                const View value = close ? chars.substr(i + 7u, std::min<std::size_t>(*close - i - 7u, 64u)) : View{};
                std::optional<std::uint32_t> rgb;
                if (value.size() == 7u && value[0] == U'#' && std::all_of(value.begin() + 1, value.end(), ascii_hex)) {
                    rgb = static_cast<std::uint32_t>(std::stoul(encode(value.substr(1u)), nullptr, 16));
                }
                if (close && rgb) {
                    flush();
                    stack.push_back({Frame::Color, *rgb, {}, i});
                    i = *close + 1u;
                } else {
                    p.problem(col(i), "Rich.Color", value);
                    plain.push_back(c);
                    ++i;
                }
                continue;
            }
            // Any other [word: is a tag the language does not have.
            std::size_t word = 0;
            while (i + 1u + word < chars.size() && (ascii_alpha(chars[i + 1u + word]) || chars[i + 1u + word] == U'/')) ++word;
            if (word != 0u && (at(i + 1u + word) == U':' || (chars[i + 1u] == U'/' && at(i + 1u + word) == U']'))) {
                Chars found = U"[";
                found += chars.substr(i + 1u, word);
                p.problem(col(i), "Rich.UnknownTag", found);
                plain.push_back(c);
                ++i;
                continue;
            }
            // A link: [label](url), the label read as inline text up to the ]( that closes it.
            if (const std::optional<std::size_t> mid = find(i + 1u, U"](")) {
                if (const std::optional<std::size_t> end = find(*mid + 2u, U")")) {
                    const View url = chars.substr(*mid + 2u, *end - *mid - 2u);
                    const std::string url_text = encode(url);
                    if (!link_ok(url_text)) p.problem(col(*mid + 2u), "Rich.Link", url);
                    flush();
                    std::vector<std::size_t> label_columns;
                    for (std::size_t k = i + 1u; k < *mid; ++k) label_columns.push_back(col(k));
                    Inline link;
                    link.kind = Inline::Kind::Link;
                    link.children = read_inline(p, chars.substr(i + 1u, *mid - i - 1u), label_columns);
                    link.url = url_text;
                    stack.back().children.push_back(std::move(link));
                    i = *end + 1u;
                    continue;
                }
            }
            plain.push_back(c);
            ++i;
            continue;
        }
        plain.push_back(c);
        ++i;
    }
    flush();
    // Marks left open at the block's end: said once, their text kept as written.
    while (stack.size() > 1u) {
        Open open = std::move(stack.back());
        stack.pop_back();
        const View mark = open.frame == Frame::Bold ? U"**" : open.frame == Frame::Italic ? U"*" : open.frame == Frame::Strike ? U"~~" : U"[color:";
        p.problem(col(open.at), "Rich.Unclosed", mark);
        std::vector<Inline>& parent = stack.back().children;
        parent.push_back(text_run(Chars(mark)));
        for (Inline& child : open.children) parent.push_back(std::move(child));
    }
    return std::move(stack.back().children);
}

enum class LineKind : std::uint8_t { Blank, Heading, Bullet, Numbered, Quote, Picture, Separator, Indented, Text };
struct Line {
    LineKind kind = LineKind::Text;
    View rest;
    std::size_t column = 0;
    std::uint32_t number = 0;  // Heading: level; Numbered: its number
};

Line line_of(LineKind kind, View rest = {}, std::size_t column = 0u, std::uint32_t number = 0u) {
    return Line{kind, rest, column, number};
}

Line classify(View line) {
    if (trim(line).empty()) return line_of(LineKind::Blank);
    if (trim(line) == U"---") return line_of(LineKind::Separator);
    static constexpr std::pair<std::uint32_t, View> kHeadings[3] = {{3u, U"### "}, {2u, U"## "}, {1u, U"# "}};
    for (const auto& [level, prefix] : kHeadings) {
        if (starts_with(line, prefix)) return line_of(LineKind::Heading, line.substr(prefix.size()), prefix.size(), level);
    }
    if (starts_with(line, U"- ") || starts_with(line, U"* ")) return line_of(LineKind::Bullet, line.substr(2u), 2u);
    std::size_t digits = 0;
    while (digits < line.size() && ascii_digit(line[digits])) ++digits;
    if (digits >= 1u && digits <= 2u && starts_with(line.substr(digits), U". ")) {
        std::uint32_t n = 0;
        for (std::size_t k = 0; k < digits; ++k) n = n * 10u + static_cast<std::uint32_t>(line[k] - U'0');
        if (n >= 1u && n <= 99u) return line_of(LineKind::Numbered, line.substr(digits + 2u), digits + 2u, n);
    }
    if (starts_with(line, U"> ")) return line_of(LineKind::Quote, line.substr(2u), 2u);
    if (line == U">") return line_of(LineKind::Quote, View{}, 1u);
    if (starts_with(line, U"![") && !trim_end(line).empty() && trim_end(line).back() == U')') return line_of(LineKind::Picture, trim_end(line));
    if (starts_with(line, U"  ")) {
        const View trimmed = trim_start(line);
        // rich.rs counts the indent in bytes (line.len() - trimmed.len()).
        return line_of(LineKind::Indented, trimmed, utf8_size(line) - utf8_size(trimmed));
    }
    return line_of(LineKind::Text, line, 0u);
}

// A block's text being gathered from its lines: the text, and each character's column on its line.
struct Gather {
    Chars text;
    std::vector<std::size_t> columns;
    std::uint32_t first_line = 0;

    void push(View part, std::size_t column, std::uint32_t line) {
        if (text.empty()) {
            first_line = line;
        } else {
            text.push_back(U' ');
            columns.push_back(column);
        }
        for (std::size_t k = 0; k < part.size(); ++k) {
            text.push_back(part[k]);
            columns.push_back(column + k);
        }
    }
};

enum class Opened : std::uint8_t { None, Paragraph, Bullet, Numbered, Callout };

struct State {
    Parser p;
    Opened open = Opened::None;
    std::uint32_t number = 0;
    Callout callout = Callout::Note;
    Gather gather;
    std::vector<std::vector<Inline>> callout_lines;

    void finish() {
        const std::uint32_t here = p.line;
        p.line = std::max(gather.first_line, 1u);
        Gather g = std::move(gather);
        gather = Gather{};
        const Opened was = std::exchange(open, Opened::None);
        Block block;
        switch (was) {
        case Opened::None: break;
        case Opened::Paragraph:
        case Opened::Bullet:
        case Opened::Numbered:
            block.kind = was == Opened::Paragraph ? Block::Kind::Paragraph : was == Opened::Bullet ? Block::Kind::Bullet : Block::Kind::Numbered;
            if (was == Opened::Numbered) block.number = number;
            block.text = read_inline(p, g.text, g.columns);
            p.doc.blocks.push_back(std::move(block));
            break;
        case Opened::Callout:
            if (!g.text.empty()) callout_lines.push_back(read_inline(p, g.text, g.columns));
            block.kind = Block::Kind::Callout;
            block.callout = callout;
            block.lines = std::move(callout_lines);
            callout_lines.clear();
            p.doc.blocks.push_back(std::move(block));
            break;
        }
        p.line = here;
    }
};

}  // namespace

bool link_ok(std::string_view url) {
    std::string_view rest;
    if (url.substr(0, 8u) == "https://") {
        rest = url.substr(8u);
    } else if (url.substr(0, 7u) == "http://") {
        rest = url.substr(7u);
    } else {
        return false;
    }
    if (url.size() > 2048u) return false;
    for (const char32_t c : decode(url)) {
        if (is_control(c) || is_whitespace(c)) return false;
    }
    const std::string_view authority = rest.substr(0, rest.find_first_of("/?#"));
    if (authority.find('@') != std::string_view::npos) return false;
    std::string_view host = authority;
    if (const std::size_t colon = authority.rfind(':'); colon != std::string_view::npos) {
        const std::string_view port = authority.substr(colon + 1u);
        if (port.empty() || port.size() > 5u || !std::all_of(port.begin(), port.end(), [](char c) { return c >= '0' && c <= '9'; })) {
            return false;
        }
        host = authority.substr(0, colon);
    }
    return !host.empty() && host.find('.') != std::string_view::npos && host.front() != '.' && host.front() != '-' &&
           host.back() != '.' && host.back() != '-' &&
           std::all_of(host.begin(), host.end(), [](char c) {
               return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '.';
           });
}

bool picture_path_ok(std::string_view path) {
    if (path.substr(0, 6u) != "media/") return false;
    const std::string_view name = path.substr(6u);
    std::string lower(name);
    for (char& c : lower) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    if (name.empty() || name.find('/') != std::string_view::npos || name.find('\\') != std::string_view::npos || name.front() == '.') {
        return false;
    }
    for (const std::string_view ending : {".png", ".jpg", ".jpeg", ".webp"}) {
        if (lower.size() > ending.size() && std::string_view(lower).substr(lower.size() - ending.size()) == ending) return true;
    }
    return false;
}

Doc parse(std::string_view text) {
    State s;
    if (text.size() > kMaxText) {
        s.p.line = 1u;
        s.p.problem(0u, "Rich.TooLong", decode(std::to_string(text.size())));
        return std::move(s.p.doc);
    }
    const Chars all = decode(text);
    const View whole = all;
    std::size_t from = 0;
    for (std::uint32_t index = 0;; ++index) {
        const std::size_t newline = whole.find(U'\n', from);
        View line = whole.substr(from, newline == View::npos ? View::npos : newline - from);
        s.p.line = index + 1u;
        if (!line.empty() && line.back() == U'\r') line.remove_suffix(1u);
        for (std::size_t bad = 0; bad < line.size(); ++bad) {
            if (is_control(line[bad]) && line[bad] != U'\t') {
                char found[16];
                std::snprintf(found, sizeof(found), "U+%04X", static_cast<unsigned>(line[bad]));
                s.p.problem(bad, "Rich.Control", decode(found));
                break;
            }
        }
        const bool last = newline == View::npos;
        from = last ? whole.size() : newline + 1u;
        if (line.size() > kMaxLine) {
            s.p.problem(kMaxLine, "Rich.LongLine", decode(std::to_string(line.size())));
            if (last) break;
            continue;
        }
        if (s.p.doc.blocks.size() > kMaxBlocks) {
            s.p.problem(0u, "Rich.TooManyBlocks", decode(std::to_string(kMaxBlocks)));
            break;
        }
        const std::uint32_t line_no = s.p.line;
        const Line read = classify(line);
        switch (read.kind) {
        case LineKind::Blank: s.finish(); break;
        case LineKind::Separator: {
            s.finish();
            Block block;
            block.kind = Block::Kind::Separator;
            s.p.doc.blocks.push_back(std::move(block));
            break;
        }
        case LineKind::Heading: {
            s.finish();
            std::vector<std::size_t> columns;
            for (std::size_t k = 0; k < read.rest.size(); ++k) columns.push_back(read.column + k);
            Block block;
            block.kind = Block::Kind::Heading;
            block.level = read.number;
            block.text = read_inline(s.p, read.rest, columns);
            s.p.doc.blocks.push_back(std::move(block));
            break;
        }
        case LineKind::Picture: {
            s.finish();
            const View inner = read.rest.substr(2u, read.rest.size() - 3u);
            const std::size_t mid = inner.find(U"](");
            const View caption = mid == View::npos ? View{} : inner.substr(0, mid);
            const View path = mid == View::npos ? View{} : inner.substr(mid + 2u);
            if (mid != View::npos && !contains(caption, U']') && !contains(path, U'(')) {
                const std::string path_text = encode(path);
                if (!picture_path_ok(path_text)) {
                    s.p.problem(2u + caption.size() + 2u, "Rich.Picture", path);
                } else if (caption.size() > 120u || caption.find_first_of(U"<[*`") != View::npos) {
                    s.p.problem(2u, "Rich.Caption", caption);
                }
                Block block;
                block.kind = Block::Kind::Picture;
                block.caption = encode(caption);
                block.path = path_text;
                block.line = line_no;
                s.p.doc.blocks.push_back(std::move(block));
            } else {
                s.p.problem(0u, "Rich.Picture", read.rest);
            }
            break;
        }
        case LineKind::Bullet:
        case LineKind::Numbered:
            s.finish();
            s.open = read.kind == LineKind::Bullet ? Opened::Bullet : Opened::Numbered;
            s.number = read.number;
            s.gather.push(read.rest, read.column, line_no);
            break;
        case LineKind::Quote: {
            const View head = trim(read.rest);
            std::optional<Callout> header;
            if (head == U"[!NOTE]") {
                header = Callout::Note;
            } else if (head == U"[!TIP]") {
                header = Callout::Tip;
            } else if (head == U"[!WARNING]") {
                header = Callout::Warning;
            } else if (starts_with(head, U"[!") && head.back() == U']') {
                s.p.problem(read.column, "Rich.CalloutKind", head);
                header = Callout::Note;
            }
            if (header) {
                s.finish();
                s.open = Opened::Callout;
                s.callout = *header;
            } else if (s.open == Opened::Callout) {
                // Each > line is its own line of the card; an empty > line separates nothing more.
                if (!s.gather.text.empty()) {
                    Gather g = std::move(s.gather);
                    s.gather = Gather{};
                    const std::uint32_t here = s.p.line;
                    s.p.line = g.first_line;
                    s.callout_lines.push_back(read_inline(s.p, g.text, g.columns));
                    s.p.line = here;
                }
                if (!trim(read.rest).empty()) s.gather.push(read.rest, read.column, line_no);
            } else {
                s.finish();
                s.open = Opened::Callout;
                s.callout = Callout::Quote;
                if (!trim(read.rest).empty()) s.gather.push(read.rest, read.column, line_no);
            }
            break;
        }
        case LineKind::Indented:
            if (s.open != Opened::Bullet && s.open != Opened::Numbered && s.open != Opened::Paragraph) {
                s.finish();
                s.open = Opened::Paragraph;
            }
            s.gather.push(read.rest, read.column, line_no);
            break;
        case LineKind::Text:
            if (s.open != Opened::Paragraph) {
                s.finish();
                s.open = Opened::Paragraph;
            }
            s.gather.push(read.rest, read.column, line_no);
            break;
        }
        if (last) break;
    }
    s.finish();
    if (s.p.doc.blocks.size() > kMaxBlocks) {
        s.p.doc.blocks.resize(kMaxBlocks);
        const bool said = std::any_of(s.p.doc.problems.begin(), s.p.doc.problems.end(),
                                      [](const Problem& x) { return std::string_view(x.why) == "Rich.TooManyBlocks"; });
        if (!said) {
            s.p.line = 1u;
            s.p.problem(0u, "Rich.TooManyBlocks", decode(std::to_string(kMaxBlocks)));
        }
    }
    return std::move(s.p.doc);
}

namespace {

std::string shown(const std::vector<Inline>& runs) {
    std::string out;
    for (const Inline& run : runs) {
        switch (run.kind) {
        case Inline::Kind::Text:
        case Inline::Kind::Code: out += run.text; break;
        case Inline::Kind::Badge: out += "[" + run.text + "]"; break;
        case Inline::Kind::Link: {
            const std::string label = shown(run.children);
            out += label.empty() || label == run.url ? run.url : label + " (" + run.url + ")";
            break;
        }
        default: out += shown(run.children); break;
        }
    }
    return out;
}

// A text's own words for a styled page: no character under U+0020, which would read as a mark.
std::string unmarked(const std::string& text) {
    std::string out;
    out.reserve(text.size());
    for (const char c : text) {
        if (static_cast<unsigned char>(c) >= 0x20u) out.push_back(c);
    }
    return out;
}

std::string styled(const std::vector<Inline>& runs) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    const auto mark = [&out](char what, const std::string& inside) {
        out += '\x02';
        out += what;
        out += inside;
        out += '\x03';
    };
    for (const Inline& run : runs) {
        switch (run.kind) {
        case Inline::Kind::Text: out += unmarked(run.text); break;
        case Inline::Kind::Bold: mark('b', styled(run.children)); break;
        case Inline::Kind::Italic: mark('i', styled(run.children)); break;
        case Inline::Kind::Strike: mark('s', styled(run.children)); break;
        case Inline::Kind::Code: mark('c', unmarked(run.text)); break;
        case Inline::Kind::Badge: mark('g', std::string(1, static_cast<char>('0' + (run.value < 7u ? run.value : 6u))) + unmarked(run.text)); break;
        case Inline::Kind::Color: {
            std::string hex;
            for (int shift = 20; shift >= 0; shift -= 4) hex += kHex[(run.value >> shift) & 0xFu];
            mark('k', hex + styled(run.children));
            break;
        }
        case Inline::Kind::Link: {
            const std::string label = shown(run.children);
            if (label.empty() || label == run.url) {
                mark('l', unmarked(run.url));
            } else {
                mark('l', styled(run.children));
                out += " (" + unmarked(run.url) + ")";
            }
            break;
        }
        }
    }
    return out;
}

}  // namespace

std::string to_styled(const Doc& doc, const Labels& labels) {
    std::string out;
    bool list_before = false;
    for (const Block& block : doc.blocks) {
        std::string text;
        switch (block.kind) {
        case Block::Kind::Heading:
            text = std::string("\x01") + static_cast<char>('0' + (block.level >= 1u && block.level <= 3u ? block.level : 3u)) +
                   styled(block.text);
            break;
        case Block::Kind::Paragraph: text = styled(block.text); break;
        case Block::Kind::Bullet: text = "- " + styled(block.text); break;
        case Block::Kind::Numbered: text = std::to_string(block.number) + ". " + styled(block.text); break;
        case Block::Kind::Callout: {
            const char kind = block.callout == Callout::Note ? 'n' : block.callout == Callout::Tip ? 't'
                              : block.callout == Callout::Warning                                ? 'w'
                                                                                                 : 'q';
            const std::string& label = kind == 'n' ? labels.note : kind == 't' ? labels.tip : kind == 'w' ? labels.warning
                                                                                                           : std::string();
            if (!label.empty()) text = std::string("\x01") + static_cast<char>(kind - 'a' + 'A') + unmarked(label);
            for (const std::vector<Inline>& line : block.lines) {
                text += (text.empty() ? "" : "\n") + std::string("\x01") + kind + styled(line);
            }
            break;
        }
        case Block::Kind::Separator: text = "\x01-"; break;
        case Block::Kind::Picture: break;
        }
        if (text.empty()) continue;
        const bool list = block.kind == Block::Kind::Bullet || block.kind == Block::Kind::Numbered;
        if (!out.empty()) out += list && list_before ? "\n" : "\n\n";
        out += text;
        list_before = list;
    }
    return out;
}

std::string to_text(const Doc& doc, const Labels& labels) {
    std::string out;
    bool list_before = false;
    for (const Block& block : doc.blocks) {
        std::string text;
        switch (block.kind) {
        case Block::Kind::Heading:
        case Block::Kind::Paragraph: text = shown(block.text); break;
        case Block::Kind::Bullet: text = "- " + shown(block.text); break;
        case Block::Kind::Numbered: text = std::to_string(block.number) + ". " + shown(block.text); break;
        case Block::Kind::Callout: {
            const std::string& label = block.callout == Callout::Note ? labels.note : block.callout == Callout::Tip ? labels.tip
                                       : block.callout == Callout::Warning                                          ? labels.warning
                                                                                                                    : std::string();
            if (!label.empty()) text = label + ":";
            for (const std::vector<Inline>& line : block.lines) text += (text.empty() ? "" : "\n") + shown(line);
            break;
        }
        case Block::Kind::Picture:
        case Block::Kind::Separator: break;
        }
        if (text.empty()) continue;
        const bool list = block.kind == Block::Kind::Bullet || block.kind == Block::Kind::Numbered;
        if (!out.empty()) out += list && list_before ? "\n" : "\n\n";
        out += text;
        list_before = list;
    }
    return out;
}

std::string plain(const std::vector<Inline>& runs) {
    std::string out;
    for (const Inline& run : runs) {
        switch (run.kind) {
        case Inline::Kind::Text:
        case Inline::Kind::Code:
        case Inline::Kind::Badge: out += run.text; break;
        default: out += plain(run.children); break;
        }
    }
    return out;
}

}  // namespace galaxy::rich_text
