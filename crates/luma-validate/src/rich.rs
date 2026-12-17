//! Nebula Rich Text: the description language of mods and modpacks (CONTRACT-M1-M2 5). Line based and
//! deterministic: one reading of a text, the same here and in the game's renderer (runtime/src/ui/rich_text.cpp).
//! No HTML, no scripts: anything the grammar does not name is plain text, and the few shapes that look like markup
//! but are not allowed are refused by name, so an author sees why instead of a silent difference.

use std::cell::RefCell;
use std::collections::HashMap;

/// The longest text the parser reads (a description file's limit; an inline description is 16 KiB).
pub const MAX_TEXT: usize = 64 << 10;
/// The longest inline description (luma.json `description` as text, not a path).
pub const MAX_INLINE: usize = 16 << 10;
/// The most blocks one text makes.
pub const MAX_BLOCKS: usize = 400;
/// The longest line, in characters.
pub const MAX_LINE: usize = 2000;

/// The badge colours, in the order the renderer's palette keeps them.
pub const BADGE_COLORS: [&str; 7] = ["gold", "cyan", "green", "red", "purple", "blue", "gray"];

/// The characters a backslash makes literal.
const ESCAPABLE: &str = "\\*_`~[]()#>!-";

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Callout {
    Note,
    Tip,
    Warning,
    /// `>` lines with no `[!KIND]` header: a plain quote.
    Quote,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub enum Inline {
    Text(String),
    Bold(Vec<Inline>),
    Italic(Vec<Inline>),
    Strike(Vec<Inline>),
    Code(String),
    Link { label: Vec<Inline>, url: String },
    /// `color` is an index of BADGE_COLORS.
    Badge { color: u8, text: String },
    /// `rgb` is 0xRRGGBB.
    Color { rgb: u32, children: Vec<Inline> },
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub enum Block {
    Heading { level: u8, text: Vec<Inline> },
    Paragraph(Vec<Inline>),
    Bullet(Vec<Inline>),
    Numbered { number: u32, text: Vec<Inline> },
    /// Its lines, each a paragraph of the card.
    Callout { kind: Callout, lines: Vec<Vec<Inline>> },
    /// `line` is where it stands (1-based), for the validator's finding when the file is missing.
    Picture { caption: String, path: String, line: u32 },
    Separator,
}

/// A reason the text is refused: a phrase id (`Rich.*`, localization/NebulaText.tsv) and where, 1-based.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Problem {
    pub line: u32,
    pub column: u32,
    pub why: &'static str,
    /// What was found there, as written (at most 40 characters).
    pub found: String,
}

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Doc {
    pub blocks: Vec<Block>,
    pub problems: Vec<Problem>,
}

impl Doc {
    /// Every picture the text shows, with its line, in order (the validator checks each is in the package).
    pub fn pictures(&self) -> Vec<(&str, u32)> {
        self.blocks
            .iter()
            .filter_map(|b| match b {
                Block::Picture { path, line, .. } => Some((path.as_str(), *line)),
                _ => None,
            })
            .collect()
    }
    /// Every link's address, in order.
    pub fn links(&self) -> Vec<&str> {
        fn walk<'a>(list: &'a [Inline], out: &mut Vec<&'a str>) {
            for i in list {
                match i {
                    Inline::Link { label, url } => {
                        out.push(url);
                        walk(label, out);
                    }
                    Inline::Bold(c) | Inline::Italic(c) | Inline::Strike(c) | Inline::Color { children: c, .. } => walk(c, out),
                    _ => {}
                }
            }
        }
        let mut out = Vec::new();
        for b in &self.blocks {
            match b {
                Block::Heading { text, .. } | Block::Paragraph(text) | Block::Bullet(text) | Block::Numbered { text, .. } => walk(text, &mut out),
                Block::Callout { lines, .. } => lines.iter().for_each(|l| walk(l, &mut out)),
                _ => {}
            }
        }
        out
    }
}

fn cut(text: &str) -> String {
    text.chars().take(40).collect()
}

/// Whether a link's address is one the game opens: `https://` or `http://`, a host of ASCII letters, digits, `-` and
/// `.`, an optional port, no userinfo, no space or control character, at most 2048 bytes (the links service's rule).
pub fn link_ok(url: &str) -> bool {
    let Some(rest) = url.strip_prefix("https://").or_else(|| url.strip_prefix("http://")) else { return false };
    if url.len() > 2048 || url.chars().any(|c| c.is_control() || c.is_whitespace()) {
        return false;
    }
    let authority = rest.split(['/', '?', '#']).next().unwrap_or("");
    if authority.contains('@') {
        return false;
    }
    let host = match authority.rsplit_once(':') {
        Some((h, port)) if !port.is_empty() && port.len() <= 5 && port.bytes().all(|b| b.is_ascii_digit()) => h,
        Some(_) => return false,
        None => authority,
    };
    !host.is_empty()
        && host.contains('.')
        && !host.starts_with(['.', '-'])
        && !host.ends_with(['.', '-'])
        && host.bytes().all(|b| b.is_ascii_alphanumeric() || b == b'-' || b == b'.')
}

/// A picture path the text may show: `media/<name>.(png|jpg|jpeg|webp)`, one level, no `..`.
pub fn picture_path_ok(path: &str) -> bool {
    let Some(name) = path.strip_prefix("media/") else { return false };
    let lower = name.to_ascii_lowercase();
    !name.is_empty()
        && !name.contains('/')
        && !name.contains('\\')
        && !name.starts_with('.')
        && [".png", ".jpg", ".jpeg", ".webp"].iter().any(|e| lower.ends_with(e) && lower.len() > e.len())
}

struct Parser {
    doc: Doc,
    line: u32,
}

impl Parser {
    fn problem(&mut self, column: usize, why: &'static str, found: &str) {
        // One problem of a kind per line is enough to point at it.
        if self.doc.problems.iter().any(|p| p.line == self.line && p.why == why) {
            return;
        }
        self.doc.problems.push(Problem { line: self.line, column: column as u32 + 1, why, found: cut(found) });
    }
}

/// An open mark while reading a block's inline text.
enum Frame {
    Root,
    Bold,
    Italic,
    Strike,
    Color(u32),
}

/// Reads a block's text (its lines joined by spaces) into inline runs. `columns` maps a character's place in `text`
/// to its column on its line, for problems.
fn inline(p: &mut Parser, text: &str, columns: &[usize]) -> Vec<Inline> {
    let chars: Vec<char> = text.chars().collect();
    let col = |i: usize| columns.get(i).copied().unwrap_or(0);
    let mut stack: Vec<(Frame, Vec<Inline>, usize)> = vec![(Frame::Root, Vec::new(), 0)];
    let mut plain = String::new();
    let flush = |plain: &mut String, stack: &mut Vec<(Frame, Vec<Inline>, usize)>| {
        if !plain.is_empty() {
            stack.last_mut().unwrap().1.push(Inline::Text(std::mem::take(plain)));
        }
    };
    let starts = |i: usize, s: &str| s.chars().enumerate().all(|(k, c)| chars.get(i + k) == Some(&c));
    // Each mark's next place is looked for once: the reading only goes forward, so a place found (or none) holds until it is passed.
    // Without it a paragraph of open brackets searched its whole rest for each (C-43).
    let found_at: RefCell<HashMap<&'static str, (usize, Option<usize>)>> = RefCell::new(HashMap::new());
    let find = |from: usize, s: &'static str| {
        let mut known = found_at.borrow_mut();
        if let Some(&(since, at)) = known.get(s) {
            if from >= since && at.is_none_or(|at| at >= from) {
                return at;
            }
        }
        let at = (from..chars.len()).find(|&j| starts(j, s));
        known.insert(s, (from, at));
        at
    };
    let mut i = 0;
    while i < chars.len() {
        let c = chars[i];
        if c == '\\' && chars.get(i + 1).is_some_and(|n| ESCAPABLE.contains(*n)) {
            plain.push(chars[i + 1]);
            i += 2;
            continue;
        }
        if c == '<' && chars.get(i + 1).is_some_and(|n| n.is_ascii_alphabetic() || *n == '/' || *n == '!' || *n == '?') {
            let found: String = chars[i..].iter().take(12).collect();
            p.problem(col(i), "Rich.Html", &found);
            plain.push(c);
            i += 1;
            continue;
        }
        if c == '`' {
            match find(i + 1, "`") {
                Some(end) => {
                    flush(&mut plain, &mut stack);
                    let code: String = chars[i + 1..end].iter().collect();
                    stack.last_mut().unwrap().1.push(Inline::Code(code));
                    i = end + 1;
                }
                None => {
                    p.problem(col(i), "Rich.Unclosed", "`");
                    plain.push(c);
                    i += 1;
                }
            }
            continue;
        }
        let mark = if starts(i, "**") {
            Some(("**", 0u8))
        } else if starts(i, "~~") {
            Some(("~~", 2u8))
        } else if c == '*' {
            Some(("*", 1u8))
        } else {
            None
        };
        if let Some((written, kind)) = mark {
            let same = |f: &Frame| matches!((f, kind), (Frame::Bold, 0) | (Frame::Italic, 1) | (Frame::Strike, 2));
            flush(&mut plain, &mut stack);
            if same(&stack.last().unwrap().0) {
                let (frame, children, _) = stack.pop().unwrap();
                let node = match frame {
                    Frame::Bold => Inline::Bold(children),
                    Frame::Italic => Inline::Italic(children),
                    _ => Inline::Strike(children),
                };
                stack.last_mut().unwrap().1.push(node);
            } else if stack.iter().any(|(f, _, _)| same(f)) {
                // Closing a mark that is not the innermost one: the marks cross.
                p.problem(col(i), "Rich.Crossed", written);
                plain.push_str(written);
            } else {
                let frame = match kind {
                    0 => Frame::Bold,
                    1 => Frame::Italic,
                    _ => Frame::Strike,
                };
                stack.push((frame, Vec::new(), i));
            }
            i += written.chars().count();
            continue;
        }
        if c == '!' && chars.get(i + 1) == Some(&'[') {
            p.problem(col(i), "Rich.PictureAlone", "![");
            // The whole `![caption](path)` is kept as text, not read again as a link.
            let end = find(i + 2, "](").and_then(|mid| find(mid + 2, ")"));
            let stop = end.map_or(i + 1, |e| e + 1);
            plain.extend(&chars[i..stop]);
            i = stop;
            continue;
        }
        if c == '[' {
            // [/badge] never stands alone: a badge is read whole below. [/color] and ](url) close their frames.
            if starts(i, "[/color]") {
                flush(&mut plain, &mut stack);
                if matches!(stack.last().unwrap().0, Frame::Color(_)) {
                    let (frame, children, _) = stack.pop().unwrap();
                    let Frame::Color(rgb) = frame else { unreachable!() };
                    stack.last_mut().unwrap().1.push(Inline::Color { rgb, children });
                } else {
                    p.problem(col(i), "Rich.CloseWithoutOpen", "[/color]");
                }
                i += 8;
                continue;
            }
            if starts(i, "[badge:") {
                let close = find(i, "]");
                let end = find(i, "[/badge]");
                match (close, end) {
                    (Some(close), Some(end)) if close < end => {
                        let color: String = chars[i + 7..close].iter().collect();
                        let text: String = chars[close + 1..end].iter().collect();
                        match BADGE_COLORS.iter().position(|b| *b == color) {
                            Some(index) if !text.trim().is_empty() && text.chars().count() <= 24 && !text.contains('[') => {
                                flush(&mut plain, &mut stack);
                                stack.last_mut().unwrap().1.push(Inline::Badge { color: index as u8, text });
                            }
                            Some(_) => p.problem(col(i), "Rich.BadgeText", &text),
                            None => p.problem(col(i), "Rich.BadgeColor", &color),
                        }
                        i = end + 8;
                    }
                    _ => {
                        p.problem(col(i), "Rich.Unclosed", "[badge:");
                        plain.push(c);
                        i += 1;
                    }
                }
                continue;
            }
            if starts(i, "[color:") {
                let close = find(i, "]");
                // A color is 7 characters: a value longer than the message shows is not taken whole.
                let value: String = close.map(|e| chars[i + 7..e].iter().take(64).collect()).unwrap_or_default();
                let rgb = value.strip_prefix('#').filter(|h| h.len() == 6 && h.bytes().all(|b| b.is_ascii_hexdigit())).and_then(|h| u32::from_str_radix(h, 16).ok());
                match (close, rgb) {
                    (Some(close), Some(rgb)) => {
                        flush(&mut plain, &mut stack);
                        stack.push((Frame::Color(rgb), Vec::new(), i));
                        i = close + 1;
                    }
                    _ => {
                        p.problem(col(i), "Rich.Color", &value);
                        plain.push(c);
                        i += 1;
                    }
                }
                continue;
            }
            // Any other `[word:` is a tag the language does not have.
            let word: String = chars[i + 1..].iter().take_while(|ch| ch.is_ascii_alphabetic() || **ch == '/').collect();
            if !word.is_empty() && (chars.get(i + 1 + word.chars().count()) == Some(&':') || (word.starts_with('/') && chars.get(i + 1 + word.chars().count()) == Some(&']'))) {
                p.problem(col(i), "Rich.UnknownTag", &format!("[{word}"));
                plain.push(c);
                i += 1;
                continue;
            }
            // A link: [label](url), the label read as inline text up to the `](` that closes it.
            if let Some(mid) = find(i + 1, "](") {
                if let Some(end) = find(mid + 2, ")") {
                    let url: String = chars[mid + 2..end].iter().collect();
                    if !link_ok(&url) {
                        p.problem(col(mid + 2), "Rich.Link", &url);
                    }
                    flush(&mut plain, &mut stack);
                    let label_text: String = chars[i + 1..mid].iter().collect();
                    let label_cols: Vec<usize> = (i + 1..mid).map(col).collect();
                    let label = inline(p, &label_text, &label_cols);
                    stack.last_mut().unwrap().1.push(Inline::Link { label, url });
                    i = end + 1;
                    continue;
                }
            }
            plain.push(c);
            i += 1;
            continue;
        }
        plain.push(c);
        i += 1;
    }
    flush(&mut plain, &mut stack);
    // Marks left open at the block's end: said once, their text kept as written.
    while stack.len() > 1 {
        let (frame, children, at) = stack.pop().unwrap();
        let written = match frame {
            Frame::Bold => "**",
            Frame::Italic => "*",
            Frame::Strike => "~~",
            Frame::Color(_) => "[color:",
            Frame::Root => "",
        };
        p.problem(col(at), "Rich.Unclosed", written);
        let parent = &mut stack.last_mut().unwrap().1;
        parent.push(Inline::Text(written.to_string()));
        parent.extend(children);
    }
    stack.pop().unwrap().1
}

/// What kind of line a line is.
enum Line<'a> {
    Blank,
    Heading(u8, &'a str, usize),
    Bullet(&'a str, usize),
    Numbered(u32, &'a str, usize),
    Quote(&'a str, usize),
    Picture(&'a str),
    Separator,
    /// A line indented 2 or more spaces: continues a list item.
    Indented(&'a str, usize),
    Text(&'a str, usize),
}

fn classify(line: &str) -> Line<'_> {
    if line.trim().is_empty() {
        return Line::Blank;
    }
    if line.trim() == "---" {
        return Line::Separator;
    }
    for (level, prefix) in [(3u8, "### "), (2, "## "), (1, "# ")] {
        if let Some(rest) = line.strip_prefix(prefix) {
            return Line::Heading(level, rest, prefix.len());
        }
    }
    if let Some(rest) = line.strip_prefix("- ").or_else(|| line.strip_prefix("* ")) {
        return Line::Bullet(rest, 2);
    }
    let digits: String = line.chars().take_while(|c| c.is_ascii_digit()).collect();
    if (1..=2).contains(&digits.len()) && line[digits.len()..].starts_with(". ") {
        let n: u32 = digits.parse().unwrap_or(0);
        if (1..=99).contains(&n) {
            return Line::Numbered(n, &line[digits.len() + 2..], digits.len() + 2);
        }
    }
    if let Some(rest) = line.strip_prefix("> ") {
        return Line::Quote(rest, 2);
    }
    if line == ">" {
        return Line::Quote("", 1);
    }
    if line.starts_with("![") && line.trim_end().ends_with(')') {
        return Line::Picture(line.trim_end());
    }
    if line.starts_with("  ") {
        let trimmed = line.trim_start();
        return Line::Indented(trimmed, line.len() - trimmed.len());
    }
    Line::Text(line, 0)
}

/// A block's text being gathered from its lines: the text, and each character's column on its line.
#[derive(Default)]
struct Gather {
    text: String,
    columns: Vec<usize>,
    first_line: u32,
}

impl Gather {
    fn push(&mut self, part: &str, column: usize, line: u32) {
        if self.text.is_empty() {
            self.first_line = line;
        } else {
            self.text.push(' ');
            self.columns.push(column);
        }
        for (k, ch) in part.chars().enumerate() {
            self.text.push(ch);
            self.columns.push(column + k);
        }
    }
}

enum Open {
    None,
    Paragraph,
    Bullet,
    Numbered(u32),
    Callout(Callout),
}

/// Reads a text. Never panics; every problem is in `Doc::problems` (none: the text is accepted).
pub fn parse(text: &str) -> Doc {
    let mut p = Parser { doc: Doc::default(), line: 0 };
    let mut open = Open::None;
    let mut gather = Gather::default();
    let mut callout_lines: Vec<Vec<Inline>> = Vec::new();

    fn finish(p: &mut Parser, open: &mut Open, gather: &mut Gather, callout_lines: &mut Vec<Vec<Inline>>) {
        let here = p.line;
        p.line = gather.first_line.max(1);
        let g = std::mem::take(gather);
        match std::mem::replace(open, Open::None) {
            Open::None => {}
            Open::Paragraph => {
                let runs = inline(p, &g.text, &g.columns);
                p.doc.blocks.push(Block::Paragraph(runs));
            }
            Open::Bullet => {
                let runs = inline(p, &g.text, &g.columns);
                p.doc.blocks.push(Block::Bullet(runs));
            }
            Open::Numbered(number) => {
                let runs = inline(p, &g.text, &g.columns);
                p.doc.blocks.push(Block::Numbered { number, text: runs });
            }
            Open::Callout(kind) => {
                if !g.text.is_empty() {
                    let runs = inline(p, &g.text, &g.columns);
                    callout_lines.push(runs);
                }
                p.doc.blocks.push(Block::Callout { kind, lines: std::mem::take(callout_lines) });
            }
        }
        p.line = here;
    }

    if text.len() > MAX_TEXT {
        p.line = 1;
        p.problem(0, "Rich.TooLong", &text.len().to_string());
        return p.doc;
    }
    for (index, raw) in text.split('\n').enumerate() {
        p.line = index as u32 + 1;
        let line = raw.strip_suffix('\r').unwrap_or(raw);
        if let Some(bad) = line.chars().position(|c| c.is_control() && c != '\t') {
            p.problem(bad, "Rich.Control", &format!("U+{:04X}", line.chars().nth(bad).map_or(0, |c| c as u32)));
        }
        if line.chars().count() > MAX_LINE {
            p.problem(MAX_LINE, "Rich.LongLine", &line.chars().count().to_string());
            continue;
        }
        if p.doc.blocks.len() > MAX_BLOCKS {
            p.problem(0, "Rich.TooManyBlocks", &MAX_BLOCKS.to_string());
            break;
        }
        let line_no = p.line;
        match classify(line) {
            Line::Blank => finish(&mut p, &mut open, &mut gather, &mut callout_lines),
            Line::Separator => {
                finish(&mut p, &mut open, &mut gather, &mut callout_lines);
                p.doc.blocks.push(Block::Separator);
            }
            Line::Heading(level, rest, column) => {
                finish(&mut p, &mut open, &mut gather, &mut callout_lines);
                let columns: Vec<usize> = (0..rest.chars().count()).map(|k| column + k).collect();
                let runs = inline(&mut p, rest, &columns);
                p.doc.blocks.push(Block::Heading { level, text: runs });
            }
            Line::Picture(whole) => {
                finish(&mut p, &mut open, &mut gather, &mut callout_lines);
                let inner = &whole[2..whole.len() - 1];
                match inner.split_once("](") {
                    Some((caption, path)) if !caption.contains(']') && !path.contains('(') => {
                        if !picture_path_ok(path) {
                            p.problem(2 + caption.chars().count() + 2, "Rich.Picture", path);
                        } else if caption.chars().count() > 120 || caption.contains(['<', '[', '*', '`']) {
                            p.problem(2, "Rich.Caption", caption);
                        }
                        p.doc.blocks.push(Block::Picture { caption: caption.to_string(), path: path.to_string(), line: line_no });
                    }
                    _ => p.problem(0, "Rich.Picture", whole),
                }
            }
            Line::Bullet(rest, column) => {
                finish(&mut p, &mut open, &mut gather, &mut callout_lines);
                open = Open::Bullet;
                gather.push(rest, column, line_no);
            }
            Line::Numbered(n, rest, column) => {
                finish(&mut p, &mut open, &mut gather, &mut callout_lines);
                open = Open::Numbered(n);
                gather.push(rest, column, line_no);
            }
            Line::Quote(rest, column) => {
                let header = match rest.trim() {
                    "[!NOTE]" => Some(Callout::Note),
                    "[!TIP]" => Some(Callout::Tip),
                    "[!WARNING]" => Some(Callout::Warning),
                    other if other.starts_with("[!") && other.ends_with(']') => {
                        p.problem(column, "Rich.CalloutKind", other);
                        Some(Callout::Note)
                    }
                    _ => None,
                };
                match (header, &open) {
                    (Some(kind), _) => {
                        finish(&mut p, &mut open, &mut gather, &mut callout_lines);
                        open = Open::Callout(kind);
                    }
                    (None, Open::Callout(_)) => {
                        // Each `>` line is its own line of the card; an empty `>` line separates nothing more.
                        if !gather.text.is_empty() {
                            let g = std::mem::take(&mut gather);
                            let here = p.line;
                            p.line = g.first_line;
                            let runs = inline(&mut p, &g.text, &g.columns);
                            p.line = here;
                            callout_lines.push(runs);
                        }
                        if !rest.trim().is_empty() {
                            gather.push(rest, column, line_no);
                        }
                    }
                    (None, _) => {
                        finish(&mut p, &mut open, &mut gather, &mut callout_lines);
                        open = Open::Callout(Callout::Quote);
                        if !rest.trim().is_empty() {
                            gather.push(rest, column, line_no);
                        }
                    }
                }
            }
            Line::Indented(rest, column) => match open {
                Open::Bullet | Open::Numbered(_) | Open::Paragraph => gather.push(rest, column, line_no),
                _ => {
                    finish(&mut p, &mut open, &mut gather, &mut callout_lines);
                    open = Open::Paragraph;
                    gather.push(rest, column, line_no);
                }
            },
            Line::Text(rest, column) => match open {
                Open::Paragraph => gather.push(rest, column, line_no),
                _ => {
                    finish(&mut p, &mut open, &mut gather, &mut callout_lines);
                    open = Open::Paragraph;
                    gather.push(rest, column, line_no);
                }
            },
        }
    }
    finish(&mut p, &mut open, &mut gather, &mut callout_lines);
    if p.doc.blocks.len() > MAX_BLOCKS {
        p.doc.blocks.truncate(MAX_BLOCKS);
        if !p.doc.problems.iter().any(|x| x.why == "Rich.TooManyBlocks") {
            p.line = 1;
            p.problem(0, "Rich.TooManyBlocks", &MAX_BLOCKS.to_string());
        }
    }
    p.doc
}

#[cfg(test)]
mod tests {
    use super::*;

    fn whys(text: &str) -> Vec<&'static str> {
        parse(text).problems.iter().map(|p| p.why).collect()
    }

    #[test]
    fn every_form_reads() {
        let doc = parse(
            "# Title\n## Sub\n### Third\n\nA **bold** and *italic* and `code` and ~~gone~~ line\ncontinued.\n\n- one\n- two\n  more\n1. first\n2. second\n\n> [!TIP]\n> Try this.\n> And that.\n\n![The dome](media/dome.webp)\n---\n[badge:gold]NEW[/badge] [color:#7FD4FF]blue [Site](https://example.com/a)[/color] \\*literal\\*",
        );
        assert!(doc.problems.is_empty(), "{:?}", doc.problems);
        assert_eq!(doc.blocks.len(), 12, "{:#?}", doc.blocks);
        assert!(matches!(doc.blocks[0], Block::Heading { level: 1, .. }));
        assert!(matches!(doc.blocks[2], Block::Heading { level: 3, .. }));
        let Block::Paragraph(runs) = &doc.blocks[3] else { panic!() };
        assert!(runs.contains(&Inline::Bold(vec![Inline::Text("bold".into())])));
        assert!(runs.contains(&Inline::Code("code".into())));
        assert!(runs.contains(&Inline::Strike(vec![Inline::Text("gone".into())])));
        assert_eq!(doc.blocks[5], Block::Bullet(vec![Inline::Text("two more".into())]));
        assert!(matches!(doc.blocks[7], Block::Numbered { number: 2, .. }));
        let Block::Callout { kind: Callout::Tip, lines } = &doc.blocks[8] else { panic!("{:?}", doc.blocks[8]) };
        assert_eq!(lines.len(), 2);
        assert_eq!(doc.pictures(), vec![("media/dome.webp", 18)]);
        assert_eq!(doc.blocks[10], Block::Separator);
        assert_eq!(doc.links(), vec!["https://example.com/a"]);
        let Block::Paragraph(last) = &doc.blocks[11] else { panic!() };
        assert!(matches!(last[0], Inline::Badge { color: 0, .. }));
        assert!(matches!(&last[2], Inline::Color { rgb: 0x7FD4FF, .. }));
        assert_eq!(last.last(), Some(&Inline::Text(" *literal*".into())));
    }

    #[test]
    fn markup_that_is_not_the_language_is_refused_by_name() {
        assert_eq!(whys("<script>alert(1)</script>"), vec!["Rich.Html"]);
        assert_eq!(whys("a <b>bold</b>"), vec!["Rich.Html"]);
        assert_eq!(whys("1 < 2 and 3 > 2"), Vec::<&str>::new());
        assert_eq!(whys("[link](javascript:alert(1))"), vec!["Rich.Link"]);
        assert_eq!(whys("[link](https://user@example.com)"), vec!["Rich.Link"]);
        assert_eq!(whys("[link](media/x.png)"), vec!["Rich.Link"]);
        assert_eq!(whys("**open"), vec!["Rich.Unclosed"]);
        assert_eq!(whys("`open"), vec!["Rich.Unclosed"]);
        assert_eq!(whys("**a *b** c*"), vec!["Rich.Crossed", "Rich.Unclosed"]);
        assert_eq!(whys("[size:20]big"), vec!["Rich.UnknownTag"]);
        assert_eq!(whys("[badge:pink]X[/badge]"), vec!["Rich.BadgeColor"]);
        assert_eq!(whys("[color:red]x[/color]"), vec!["Rich.Color", "Rich.CloseWithoutOpen"]);
        assert_eq!(whys("![x](../secret.png)"), vec!["Rich.Picture"]);
        assert_eq!(whys("![x](media/a.gif)"), vec!["Rich.Picture"]);
        assert_eq!(whys("see ![x](media/a.png) here"), vec!["Rich.PictureAlone"]);
        assert_eq!(whys("> [!DANGER]\n> x"), vec!["Rich.CalloutKind"]);
        assert_eq!(whys("a\u{7}b"), vec!["Rich.Control"]);
        assert_eq!(whys(&"x".repeat(MAX_LINE + 1)), vec!["Rich.LongLine"]);
        assert_eq!(whys(&"p\n\n".repeat(MAX_BLOCKS + 5)), vec!["Rich.TooManyBlocks"]);
    }

    #[test]
    fn a_problem_names_its_line_and_column() {
        let doc = parse("fine\n\nthen <b>\n");
        assert_eq!(doc.problems, vec![Problem { line: 3, column: 6, why: "Rich.Html", found: "<b>".into() }]);
    }

    #[test]
    fn crlf_and_lf_read_alike() {
        let a = parse("# T\r\n\r\n- a\r\n- b\r\n");
        let b = parse("# T\n\n- a\n- b\n");
        assert_eq!(a, b);
    }

    #[test]
    fn no_input_makes_it_panic() {
        let pieces = ["**", "*", "~~", "`", "[", "]", "(", ")", "[badge:", "[/badge]", "[color:#", "[/color]", "![", "> ", "# ", "- ", "1. ", "\\", "<", "\n", "é", "ok"];
        let mut seed = 0x1234_5678u32;
        for _ in 0..4000 {
            let mut text = String::new();
            for _ in 0..(seed % 24) {
                seed = seed.wrapping_mul(1_103_515_245).wrapping_add(12345);
                text.push_str(pieces[(seed >> 8) as usize % pieces.len()]);
            }
            let _ = parse(&text);
        }
    }

    /// Random texts read as they did when each mark searched the rest of its paragraph: the number is that reading's.
    #[test]
    fn marks_found_once_read_as_marks_searched_for() {
        let pieces = ["**", "*", "~~", "`", "[", "](", ")", "[badge:gold]", "[badge:", "[/badge]", "[color:#112233]", "[color:", "[/color]", "![", "\\", "]", "word", "é"];
        let mut seed = 0x0bad_cafeu32;
        let mut sum = 0xcbf2_9ce4_8422_2325u64;
        for _ in 0..3000 {
            let mut text = String::new();
            for _ in 0..20 {
                seed = seed.wrapping_mul(1_103_515_245).wrapping_add(12345);
                text.push_str(pieces[(seed >> 8) as usize % pieces.len()]);
            }
            for b in format!("{:?}", parse(&text)).bytes() {
                sum = (sum ^ u64::from(b)).wrapping_mul(0x100_0000_01b3);
            }
        }
        assert_eq!(format!("{sum:016x}"), "c9b900c3c9153dd0");
    }

    /// C-43: the longest text of open marks (a line's length does not bound a paragraph: its lines join).
    #[test]
    fn open_marks_do_not_search_the_rest_each_time() {
        for mark in ["[", "![", "`", "[color:", "[badge:", "[a"] {
            let line = format!("{}\n", mark.repeat(MAX_LINE / 8));
            let text = line.repeat(MAX_TEXT / line.len());
            let began = std::time::Instant::now();
            let _ = parse(&text);
            assert!(began.elapsed().as_millis() < 1500, "{mark}: {:?}", began.elapsed());
        }
    }
}
