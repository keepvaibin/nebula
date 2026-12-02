//! A mod's shader code runs a bounded number of loop turns (M-152, M-162): the GPU runs a post or surface program for
//! every pixel, and one that never ends (`while (true)`, or a bound read from a texture) holds the GPU until the system
//! resets it; a huge unrolled loop holds the compiler. So the code's loops are counted before it is compiled:
//!
//! - `while` and `do` are not taken: a loop is a `for` that counts its own counter, declared or named in its head, from a
//!   whole number written there to another, by a written step: `for (int i = 0; i < 16; i++)` (or `<=`, `>`, `>=`,
//!   `--`, `+= n`, `-= n`), at most MOST_TURNS turns;
//! - nothing else in the loop changes its counter: no assignment, and no call that takes it alone as an `out` or
//!   `inout` argument (a function of the code's, or an intrinsic or method with one: `sincos`, `modf`, `GetDimensions`);
//! - a loop is written out, never in a `#define`, and no name the code `#define`s appears in a loop;
//! - each function's turns, its loops' and those of the functions it calls (each times the loops around the call), are at
//!   most MOST_TOTAL: the most a pixel runs.
//!
//! One check for the cook (post_shader.rs, surface_shader.rs) and for a post program a mod's code gives while running
//! (render/mod_post.cpp, through luma_post_check), so neither path skips it.

use super::refuse::refuse;
use anyhow::Result;
use std::collections::{BTreeMap, BTreeSet};

/// The most turns one loop takes.
pub const MOST_TURNS: u64 = 256;
/// The most turns a function takes in all, its loops and its calls' together: what one pixel runs at most.
pub const MOST_TOTAL: u64 = 1024;

#[derive(Clone, Debug, PartialEq)]
enum Kind {
    Word,
    Number,
    Mark,
}

#[derive(Clone, Debug)]
struct Token {
    text: String,
    kind: Kind,
    line: usize,
    /// On a preprocessor line (`#...`, with its continuations).
    directive: bool,
}

const MARKS: [&str; 22] = ["<<=", ">>=", "++", "--", "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=", "<=", ">=", "==", "!=", "&&", "||", "<<", ">>", "->", "::"];

fn tokens(code: &str) -> Vec<Token> {
    let bytes = code.as_bytes();
    let (mut at, mut line, mut line_start, mut directive) = (0usize, 1usize, true, false);
    let mut out = Vec::new();
    while at < bytes.len() {
        let b = bytes[at];
        if b == b'\\' && bytes.get(at + 1) == Some(&b'\n') {
            at += 2;
            line += 1;
            continue;
        }
        if b == b'\\' && bytes.get(at + 1) == Some(&b'\r') && bytes.get(at + 2) == Some(&b'\n') {
            at += 3;
            line += 1;
            continue;
        }
        if b == b'\n' {
            line += 1;
            line_start = true;
            directive = false;
            at += 1;
            continue;
        }
        if b == b'/' && bytes.get(at + 1) == Some(&b'/') {
            while at < bytes.len() && bytes[at] != b'\n' {
                at += 1;
            }
            continue;
        }
        if b == b'/' && bytes.get(at + 1) == Some(&b'*') {
            at += 2;
            while at < bytes.len() && !(bytes[at] == b'*' && bytes.get(at + 1) == Some(&b'/')) {
                if bytes[at] == b'\n' {
                    line += 1;
                }
                at += 1;
            }
            at += 2;
            continue;
        }
        if b.is_ascii_whitespace() {
            at += 1;
            continue;
        }
        if b == b'#' && line_start {
            directive = true;
        }
        line_start = false;
        if b == b'"' {
            at += 1;
            while at < bytes.len() && bytes[at] != b'"' && bytes[at] != b'\n' {
                at += 1;
            }
            at += 1;
            out.push(Token { text: "\"\"".into(), kind: Kind::Mark, line, directive });
            continue;
        }
        if b.is_ascii_alphabetic() || b == b'_' {
            let start = at;
            while at < bytes.len() && (bytes[at].is_ascii_alphanumeric() || bytes[at] == b'_') {
                at += 1;
            }
            out.push(Token { text: code[start..at].to_string(), kind: Kind::Word, line, directive });
            continue;
        }
        if b.is_ascii_digit() || (b == b'.' && bytes.get(at + 1).is_some_and(u8::is_ascii_digit)) {
            let start = at;
            while at < bytes.len() && (bytes[at].is_ascii_alphanumeric() || bytes[at] == b'.' || bytes[at] == b'_') {
                at += 1;
            }
            out.push(Token { text: code[start..at].to_string(), kind: Kind::Number, line, directive });
            continue;
        }
        // Any other character is a mark of its own, whole: a letter past ASCII is several bytes.
        let mark = MARKS.iter().find(|m| code[at..].starts_with(*m)).map_or_else(|| code[at..].chars().next().map(String::from).unwrap_or_default(), |m| (*m).to_string());
        at += mark.len();
        out.push(Token { text: mark, kind: Kind::Mark, line, directive });
    }
    out
}

/// A whole number as HLSL writes one (decimal or 0x, a u or l after it), with its sign.
fn whole(tokens: &[Token], at: &mut usize) -> Option<i64> {
    let negative = tokens.get(*at).is_some_and(|t| t.text == "-");
    if negative {
        *at += 1;
    }
    let t = tokens.get(*at).filter(|t| t.kind == Kind::Number)?;
    let digits = t.text.trim_end_matches(['u', 'U', 'l', 'L']);
    let value = match digits.strip_prefix("0x").or_else(|| digits.strip_prefix("0X")) {
        Some(hex) => i64::from_str_radix(hex, 16).ok()?,
        None => digits.parse::<i64>().ok()?,
    };
    *at += 1;
    Some(if negative { -value } else { value })
}

fn is(tokens: &[Token], at: usize, text: &str) -> bool {
    tokens.get(at).is_some_and(|t| t.text == text)
}

/// The index past the mark closing the one at `open` (`(` or `{`), or None when the code ends first.
fn closing(tokens: &[Token], open: usize) -> Option<usize> {
    let (o, c) = match tokens[open].text.as_str() {
        "(" => ("(", ")"),
        "{" => ("{", "}"),
        _ => return None,
    };
    let mut depth = 0usize;
    for (i, t) in tokens.iter().enumerate().skip(open) {
        if t.text == o {
            depth += 1;
        } else if t.text == c {
            depth -= 1;
            if depth == 0 {
                return Some(i + 1);
            }
        }
    }
    None
}

/// A loop as counted: its turns and where its body ends.
struct Loop {
    turns: u64,
    end: usize,
}

/// The argument places a call writes back to: a function of the code's by its `out` and `inout` parameters, the
/// intrinsics and methods with such a parameter by theirs (None: any place).
type Outs = BTreeMap<String, Option<Vec<usize>>>;

fn intrinsic_outs() -> Outs {
    let mut out = Outs::new();
    for (name, places) in [("sincos", Some(vec![1, 2])), ("modf", Some(vec![1])), ("frexp", Some(vec![1])), ("asuint", Some(vec![1, 2])), ("GetDimensions", None)] {
        out.insert(name.to_string(), places);
    }
    for name in ["InterlockedAdd", "InterlockedAnd", "InterlockedCompareExchange", "InterlockedCompareStore", "InterlockedExchange", "InterlockedMax", "InterlockedMin", "InterlockedOr", "InterlockedXor"] {
        out.insert(name.to_string(), None);
    }
    out
}

/// The arguments of the call whose `(` is at `open`, each as its tokens' span.
fn arguments(tokens: &[Token], open: usize) -> Option<Vec<(usize, usize)>> {
    let end = closing(tokens, open)? - 1;
    let mut out = Vec::new();
    let (mut depth, mut from) = (0i64, open + 1);
    for (i, t) in tokens.iter().enumerate().take(end).skip(open + 1) {
        match t.text.as_str() {
            "(" | "{" | "[" => depth += 1,
            ")" | "}" | "]" => depth -= 1,
            "," if depth == 0 => {
                out.push((from, i));
                from = i + 1;
            }
            _ => {}
        }
    }
    if from < end {
        out.push((from, end));
    }
    Some(out)
}

/// The tokens are the counter alone, in any parentheses.
fn alone(tokens: &[Token], (mut s, mut e): (usize, usize), counter: &str) -> bool {
    while e > s + 1 && tokens[s].text == "(" && tokens[e - 1].text == ")" {
        s += 1;
        e -= 1;
    }
    e == s + 1 && tokens[s].text == counter
}

/// The `for` at `at`: its head counted, its body found, its counter changed nowhere in it.
fn read_for(tokens: &[Token], at: usize, defined: &BTreeSet<String>, outs: &Outs) -> std::result::Result<Loop, ()> {
    let open = at + 1;
    if !is(tokens, open, "(") {
        return Err(());
    }
    let head_end = closing(tokens, open).ok_or(())?;
    let mut k = open + 1;
    if tokens.get(k).is_some_and(|t| matches!(t.text.as_str(), "int" | "uint" | "min16int" | "min16uint" | "min12int")) {
        k += 1;
    }
    let counter = tokens.get(k).filter(|t| t.kind == Kind::Word).ok_or(())?.text.clone();
    k += 1;
    if !is(tokens, k, "=") {
        return Err(());
    }
    k += 1;
    let start = whole(tokens, &mut k).ok_or(())?;
    if !is(tokens, k, ";") || !is(tokens, k + 1, &counter) {
        return Err(());
    }
    k += 2;
    let compare = tokens.get(k).ok_or(())?.text.clone();
    k += 1;
    let bound = whole(tokens, &mut k).ok_or(())?;
    if !is(tokens, k, ";") {
        return Err(());
    }
    k += 1;
    // The step: ++/-- before or after the counter, or += / -= a written whole number.
    let step: i64 = if (is(tokens, k, &counter) && is(tokens, k + 1, "++")) || (is(tokens, k, "++") && is(tokens, k + 1, &counter)) {
        k += 2;
        1
    } else if (is(tokens, k, &counter) && is(tokens, k + 1, "--")) || (is(tokens, k, "--") && is(tokens, k + 1, &counter)) {
        k += 2;
        -1
    } else if is(tokens, k, &counter) && (is(tokens, k + 1, "+=") || is(tokens, k + 1, "-=")) {
        let down = is(tokens, k + 1, "-=");
        k += 2;
        let n = whole(tokens, &mut k).ok_or(())?;
        if n <= 0 {
            return Err(());
        }
        if down { -n } else { n }
    } else {
        return Err(());
    };
    if k + 1 != head_end || defined.contains(&counter) {
        return Err(());
    }
    // The values the counter takes, from the start to the bound (written numbers: any i64, so the sums saturate).
    let span = match (compare.as_str(), step > 0) {
        ("<", true) => bound.saturating_sub(start),
        ("<=", true) => bound.saturating_sub(start).saturating_add(1),
        (">", false) => start.saturating_sub(bound),
        (">=", false) => start.saturating_sub(bound).saturating_add(1),
        _ => return Err(()),
    };
    let turns = u64::try_from(span).unwrap_or(0).div_ceil(step.unsigned_abs());
    // The body: a block, or one statement to its `;` (followed by no `else` of an `if` that would run on past it).
    let end = if is(tokens, head_end, "{") {
        closing(tokens, head_end).ok_or(())?
    } else {
        let mut depth = 0i64;
        let mut i = head_end;
        loop {
            let t = tokens.get(i).ok_or(())?;
            match t.text.as_str() {
                "(" | "{" => depth += 1,
                ")" | "}" => depth -= 1,
                ";" if depth == 0 => break i + 1,
                _ => {}
            }
            i += 1;
        }
    };
    if is(tokens, end, "else") && !is(tokens, head_end, "{") {
        return Err(());
    }
    let body = &tokens[head_end..end];
    for (i, t) in body.iter().enumerate() {
        if t.kind == Kind::Word && defined.contains(&t.text) {
            return Err(());
        }
        if t.kind == Kind::Word && is(body, i + 1, "(") {
            if let Some(places) = outs.get(&t.text) {
                let args = arguments(tokens, head_end + i + 1).ok_or(())?;
                let written = |p: usize| places.as_ref().map_or(true, |list| list.contains(&p));
                if args.iter().enumerate().any(|(p, span)| written(p) && alone(tokens, *span, &counter)) {
                    return Err(());
                }
            }
        }
        if t.text != counter {
            continue;
        }
        let after = body.get(i + 1).map_or("", |n| n.text.as_str());
        let before = if i > 0 { body[i - 1].text.as_str() } else { "" };
        let writes = matches!(after, "=" | "+=" | "-=" | "*=" | "/=" | "%=" | "<<=" | ">>=" | "&=" | "|=" | "^=" | "++" | "--")
            || matches!(before, "++" | "--");
        if writes {
            return Err(());
        }
    }
    Ok(Loop { turns, end })
}

/// A function: its name, its body's tokens' span, the places of its `out` and `inout` parameters.
struct Function {
    name: String,
    body: (usize, usize),
    outs: Vec<usize>,
}

fn functions(tokens: &[Token]) -> Vec<Function> {
    let mut out = Vec::new();
    let mut depth = 0i64;
    let mut i = 0;
    while i < tokens.len() {
        let t = &tokens[i];
        if t.directive {
            i += 1;
            continue;
        }
        match t.text.as_str() {
            "{" => depth += 1,
            "}" => depth -= 1,
            "(" if depth == 0 && i > 0 && tokens[i - 1].kind == Kind::Word => {
                if let Some(after) = closing(tokens, i) {
                    // An optional semantic (`: SV_Target`), then the body.
                    let mut b = after;
                    if is(tokens, b, ":") {
                        b += 2;
                    }
                    if is(tokens, b, "{") {
                        if let Some(end) = closing(tokens, b) {
                            let params = arguments(tokens, i).unwrap_or_default();
                            let outs = params.iter().enumerate().filter(|(_, (s, e))| tokens[*s..*e].iter().any(|t| t.text == "out" || t.text == "inout")).map(|(p, _)| p).collect();
                            out.push(Function { name: tokens[i - 1].text.clone(), body: (b, end), outs });
                            i = end;
                            continue;
                        }
                    }
                }
            }
            _ => {}
        }
        i += 1;
    }
    out
}

/// What went wrong, on which line.
#[derive(Debug, PartialEq)]
pub enum Fault {
    /// A loop that does not count as the rules say.
    Loop(usize),
    /// A loop of more than MOST_TURNS turns.
    Turns(usize, u64),
    /// A function of more than MOST_TOTAL turns in all.
    Total(usize, u64),
}

/// The code's loops counted: Ok, or the first fault met.
pub fn count(code: &str) -> std::result::Result<(), Fault> {
    let tokens = tokens(code);
    let mut defined = BTreeSet::new();
    for (i, t) in tokens.iter().enumerate() {
        if t.directive && t.text == "define" && i > 0 && tokens[i - 1].text == "#" {
            if let Some(name) = tokens.get(i + 1).filter(|n| n.kind == Kind::Word && n.directive) {
                defined.insert(name.text.clone());
            }
        }
    }
    for t in &tokens {
        match t.text.as_str() {
            "while" | "do" => return Err(Fault::Loop(t.line)),
            "for" if t.directive => return Err(Fault::Loop(t.line)),
            _ => {}
        }
    }
    let list = functions(&tokens);
    let names: BTreeMap<&str, usize> = list.iter().enumerate().map(|(i, f)| (f.name.as_str(), i)).collect();
    let mut outs = intrinsic_outs();
    for f in list.iter().filter(|f| !f.outs.is_empty()) {
        outs.insert(f.name.clone(), Some(f.outs.clone()));
    }
    // Each function's turns, its callees' first (HLSL has no recursion: a cycle is refused).
    let mut cost: Vec<Option<u64>> = vec![None; list.len()];
    let mut busy = vec![false; list.len()];
    struct Code<'a> {
        list: &'a [Function],
        names: &'a BTreeMap<&'a str, usize>,
        tokens: &'a [Token],
        defined: &'a BTreeSet<String>,
        outs: &'a Outs,
    }
    fn of(f: usize, code: &Code, cost: &mut [Option<u64>], busy: &mut [bool]) -> std::result::Result<u64, Fault> {
        let Code { list, names, tokens, defined, outs } = *code;
        if let Some(c) = cost[f] {
            return Ok(c);
        }
        let (start, end) = list[f].body;
        if std::mem::replace(&mut busy[f], true) {
            return Err(Fault::Loop(tokens[start].line));
        }
        let mut total = 0u64;
        let mut around: Vec<Loop> = Vec::new();
        for i in start..end {
            while around.last().is_some_and(|l| l.end <= i) {
                around.pop();
            }
            let outer: u64 = around.iter().map(|l| l.turns).product();
            let t = &tokens[i];
            if t.text == "for" {
                let l = read_for(tokens, i, defined, outs).map_err(|()| Fault::Loop(t.line))?;
                if l.turns > MOST_TURNS {
                    return Err(Fault::Turns(t.line, l.turns));
                }
                total = total.saturating_add(outer.saturating_mul(l.turns));
                around.push(l);
            } else if t.kind == Kind::Word && is(tokens, i + 1, "(") {
                if let Some(&callee) = names.get(t.text.as_str()) {
                    let inner = of(callee, code, cost, busy)?;
                    total = total.saturating_add(outer.saturating_mul(inner));
                }
            }
            if total > MOST_TOTAL {
                return Err(Fault::Total(t.line, total));
            }
        }
        busy[f] = false;
        cost[f] = Some(total);
        Ok(total)
    }
    let code = Code { list: &list, names: &names, tokens: &tokens, defined: &defined, outs: &outs };
    for f in 0..list.len() {
        of(f, &code, &mut cost, &mut busy)?;
    }
    // A loop outside every function body (a global initializer cannot hold one; anything else is not a program's).
    let inside: Vec<(usize, usize)> = list.iter().map(|f| f.body).collect();
    for (i, t) in tokens.iter().enumerate() {
        if t.text == "for" && !inside.iter().any(|(s, e)| *s <= i && i < *e) {
            return Err(Fault::Loop(t.line));
        }
    }
    Ok(())
}

/// The cook's refusal of `file`'s code (L804): Cook.Shader.Loop, .Turns or .Total, with its line.
pub fn check(file: &str, code: &str) -> Result<()> {
    let args = |line: usize| vec![("file", file.to_string()), ("line", line.to_string())];
    match count(code) {
        Ok(()) => Ok(()),
        Err(Fault::Loop(line)) => Err(refuse("Cook.Shader.Loop", &args(line))),
        Err(Fault::Turns(line, n)) => {
            let mut a = args(line);
            a.extend([("count", n.to_string()), ("max", MOST_TURNS.to_string())]);
            Err(refuse("Cook.Shader.Turns", &a))
        }
        Err(Fault::Total(line, n)) => {
            let mut a = args(line);
            a.extend([("count", n.to_string()), ("max", MOST_TOTAL.to_string())]);
            Err(refuse("Cook.Shader.Total", &a))
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn ok(code: &str) {
        assert_eq!(count(code), Ok(()), "{code}");
    }

    fn loop_at(code: &str, line: usize) {
        assert_eq!(count(code), Err(Fault::Loop(line)), "{code}");
    }

    #[test]
    fn counted_loops_pass() {
        ok("float4 post(PostIn i) { float4 s = 0; for (int k = 0; k < 16; k++) { s += scene.Sample(scene_sampler, i.uv + k * 0.01); } return s / 16; }");
        ok("float f(float x) { [unroll] for (uint k = 8; k > 0; --k) x *= 0.5; return x; } float4 post(PostIn i) { return f(1); }");
        ok("float4 post(PostIn i) { float s = 0; for (int a = -4; a <= 4; a += 2) for (int b = 0; b < 4; b++) s += a * b; return s; }");
        ok("#define TAPS 8\nfloat4 post(PostIn i) { return TAPS; }");
        // 256 a loop; 3 + 3 x 256 in all.
        ok("float g() { float s = 0; for (int k = 0; k < 256; k++) s += k; return s; } float4 post(PostIn i) { float s = 0; for (int j = 0; j < 3; j++) s += g(); return s; }");
        // A surface's own `inout`, and the counter given by value.
        ok("float h(float x, out float y) { y = x; return x; }\nvoid surface(in SurfaceIn i, inout Surface s) { float y; for (int k = 0; k < 4; k++) { s.roughness += h(k, y); sincos(k * 0.1, y, y); } }");
    }

    #[test]
    fn loops_that_need_not_end_are_refused() {
        loop_at("float4 post(PostIn i) { while (true) {} return 0; }", 1);
        loop_at("float4 post(PostIn i) {\n do { } while (false);\n return 0; }", 2);
        // A bound read at run time, a counter the body changes, a step against the compare.
        loop_at("float4 post(PostIn i) { for (int k = 0; k < post_params[0].x; k++) {} return 0; }", 1);
        loop_at("float4 post(PostIn i) { for (int k = 0; k < 8; k++) { k = 0; } return 0; }", 1);
        loop_at("float4 post(PostIn i) { for (int k = 0; k < 8; k++) k--; return 0; }", 1);
        loop_at("float4 post(PostIn i) { for (int k = 0; k < 8; k--) {} return 0; }", 1);
        loop_at("float4 post(PostIn i) { for (int k = 0; k < 8; k += 0) {} return 0; }", 1);
        loop_at("float4 post(PostIn i) { for (;;) {} return 0; }", 1);
        // An `if` whose `else` would run past the statement counted.
        loop_at("float4 post(PostIn i) { for (int k = 0; k < 8; k++) if (k > 2) k; else k = 0; return 0; }", 1);
        // A macro in the loop, or a loop in a macro.
        loop_at("#define RESET k = 0\nfloat4 post(PostIn i) { for (int k = 0; k < 8; k++) { RESET; } return 0; }", 2);
        loop_at("#define LOOP for (int k = 0; k < 8; k++)\nfloat4 post(PostIn i) { return 0; }", 1);
        // The counter alone as an `out` or `inout` argument: a function of the code's, an intrinsic, a method.
        loop_at("void f(float a, inout int k) { k = 0; }\nfloat4 post(PostIn i) { for (int k = 0; k < 8; k++) f(1, (k)); return 0; }", 2);
        loop_at("float4 post(PostIn i) { float f; for (int k = 0; k < 8; k++) f = modf(2.5, k); return 0; }", 1);
        loop_at("float4 post(PostIn i) { uint w, h; for (uint k = 0; k < 8; k++) scene.GetDimensions(k, h); return 0; }", 1);
    }

    #[test]
    fn turns_past_the_limits_are_refused() {
        assert_eq!(count("float4 post(PostIn i) { for (int k = 0; k < 257; k++) {} return 0; }"), Err(Fault::Turns(1, 257)));
        assert_eq!(
            count("float4 post(PostIn i) { float s = 0; for (int a = 0; a < 64; a++) for (int b = 0; b < 32; b++) s += b; return s; }"),
            Err(Fault::Total(1, 64 + 64 * 32))
        );
        // A call inside a loop counts its function's turns each time.
        let nested = "float g() { float s = 0; for (int k = 0; k < 256; k++) s += k; return s; }\nfloat4 post(PostIn i) { float s = 0; for (int j = 0; j < 5; j++) s += g(); return s; }";
        assert!(matches!(count(nested), Err(Fault::Total(2, _))), "{:?}", count(nested));
    }

    #[test]
    fn comments_and_strings_are_not_code() {
        ok("// while (true) {}\n/* do { } */ float4 post(PostIn i) { return 0; }");
    }

    #[test]
    fn a_character_past_ascii_is_one_mark() {
        // Found by cook_fuzz (tests/fuzz/cook_fuzz/crash-dcc5b12b...): one byte of it was taken, and the next mark sliced
        // the text inside the character.
        let marks: Vec<String> = tokens("a \u{75b7}+ b \u{e9}").into_iter().map(|t| t.text).collect();
        assert_eq!(marks, ["a", "\u{75b7}", "+", "b", "\u{e9}"]);
    }
}
