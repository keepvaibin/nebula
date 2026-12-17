//! A mod's font (docs/modding/how-tos/adding-screens-and-fonts.md): `Luma/<id>/<path>.font.json` names a TrueType or OpenType
//! file beside it. The cook draws the characters it asks for (any code point) into intensity sheets and writes the
//! game's font layout, NFNT, with them as single-channel distance sheets, as the store cooks the game's fonts
//! (cook::formats::font_sheets, cook::native_data::font_write). Beside it go
//! `<path>.kern`, the font's pair kerning, and `<path>.fallback`, the game font that draws what the font lacks (the
//! files the run time reads, docs/modding/reference/services/ui.md).
//!
//! How a cell sits (CustomTagProcessor's PrintImpl and CharWriter::PrintGlyph): the cursor stands on the line's
//! baseline, the font's ascent below the line's top; a cell is drawn with its top its baseline row above the cursor,
//! `left` right of it, and the cursor moves on by `charWidth`. The scale is the text's font size over the font's
//! `height` (and `width` across), so a layout's `font_size` N makes the font's ascent plus descent N high.

use super::particle_json::{as_int, at_index, at_key, choice, list, missing, object, only, text};
use super::distance;
use font_mtsdf::{Field, Shape};
use super::native_data::{self, FontModel, GlyphWidths};
use super::refuse::{note, refuse};
use super::texture::{Format, Image};
use anyhow::{bail, Result};
use serde_json::Value;
use std::collections::BTreeMap;
use ttf_parser::{Face, GlyphId, OutlineBuilder};

/// The size a font is drawn at (pixels an em), least, most and when the source gives none.
pub const SIZE_LEAST: i64 = 8;
pub const SIZE_MOST: i64 = 96;
pub const SIZE_DEFAULT: i64 = 48;
/// Empty pixels kept around a glyph's ink inside its cell: the distance field's reach (distance::SPREAD).
const MARGIN: i32 = super::distance::SPREAD as i32;
/// A sheet's most pixels each way (its distance sheet is distance::SCALE times that).
const SHEET_MOST: usize = 1024;
/// The most sheets a font has: 32 sheets of 1024 x 1024 are 128 MiB of distance sheets.
pub const MOST_SHEETS: usize = 32;
/// Sub-scanlines a pixel row when a glyph's coverage is measured.
const SUB: usize = 16;
/// Characters a font draws with no `glyphs` given (and with it, too): Latin, its punctuation and the euro sign. The ones
/// the font lacks are drawn by the fallback.
const LATIN: [(u32, u32); 5] = [(0x20, 0x7E), (0xA0, 0x24F), (0x2010, 0x2027), (0x2030, 0x203A), (0x20AC, 0x20AC)];
/// Kerning is read between characters below this (the scripts fonts kern; CJK fonts keep their cells).
const KERN_BELOW: u32 = 0x3000;
/// Characters a Missing note lists.
const LISTED: usize = 20;
/// The most kerning pairs the run time reads (docs/modding/reference/services/ui.md).
pub const MOST_KERNS: usize = 65_536;
/// texture's RGBA8 layout, as a record names it.
const LAYOUT_RGBA8: u8 = 0;
const PARTS: [&str; 4] = ["file", "size", "glyphs", "fallback"];
const GLYPH_PARTS: [&str; 3] = ["chars", "ranges", "all"];

/// Files made: each one's store path, bytes, and whether they are the store's already (else the store's cook reads them).
pub type Made = Vec<(String, Vec<u8>, bool)>;

/// What `cook.font` says of one font.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct FontFacts {
    pub glyphs: usize,
    pub sheets: usize,
    /// Kerning pairs in the `.kern` file.
    pub kern: usize,
    pub size: u32,
    /// Characters the source asks for by `chars` or `ranges` that the font does not draw.
    pub missing: usize,
    pub fallback: String,
}

/// A font's source: `<path>.font.json`.
pub fn is_font_source(lower: &str) -> bool {
    lower.ends_with(".font.json")
}

/// A TrueType or OpenType file in a mod's assets (`Luma/<id>/...`): what a `.font.json` reads, not a game file.
pub fn is_asset_source(path: &str) -> bool {
    let lower = path.trim_start_matches('/').to_ascii_lowercase();
    lower.starts_with("luma/") && [".ttf", ".otf", ".ttc", ".otc"].iter().any(|e| lower.ends_with(e))
}

/// The files a font source makes: (`<path>.brfnt`, the font as NFNT), (`<path>.kern`, NTBL), (`<path>.fallback`, the
/// fallback's name and a line end), each the store's already.
pub fn cook(json: &[u8], path: &str, file: &dyn Fn(&str) -> Option<Vec<u8>>) -> Result<(Made, FontFacts)> {
    let root: Value = serde_json::from_slice(json).map_err(|e| refuse("Cook.Model.Json", &[("line", e.line().to_string()), ("column", e.column().to_string())]))?;
    let map = object(&root, "/")?;
    only(map, "/", &PARTS)?;
    let uri = text(map.get("file").ok_or_else(|| missing("/", "file"))?, "/file")?;
    if uri.is_empty() || uri.contains("..") || uri.contains(':') || uri.contains('\\') || uri.starts_with('/') {
        return Err(refuse("Cook.Effect.FilePath", &[("where", "/file".into()), ("uri", uri.to_string())]));
    }
    let size = match map.get("size") {
        Some(v) => as_int(v, "/size", SIZE_LEAST, SIZE_MOST)?,
        None => SIZE_DEFAULT,
    } as u32;
    let fallback = match map.get("fallback") {
        Some(v) => super::layout_json::FONTS[choice(&super::layout_json::FONTS, v, "/fallback", super::layout_json::FONTS.len() as i64 - 1)? as usize],
        None => super::layout_json::FONTS[0],
    };
    let (asked, all) = asked_codes(map.get("glyphs"))?;
    let bytes = file(uri).ok_or_else(|| refuse("Cook.Effect.FileMissing", &[("where", "/file".into()), ("uri", uri.to_string())]))?;
    let face = Face::parse(&bytes, 0).map_err(|_| refuse("Cook.Font.Unreadable", &[("uri", uri.to_string())]))?;

    // The characters: Latin and what the source asks for (or every one the font maps), each the font draws.
    let mut wanted: BTreeMap<u32, GlyphId> = BTreeMap::new();
    for &(first, last) in &LATIN {
        for code in first..=last {
            if let Some(g) = char::from_u32(code).and_then(|c| face.glyph_index(c)) {
                wanted.insert(code, g);
            }
        }
    }
    if all {
        if let Some(cmap) = face.tables().cmap {
            for table in cmap.subtables.into_iter().filter(|t| t.is_unicode()) {
                table.codepoints(|code| {
                    if let Some(g) = char::from_u32(code).and_then(|c| face.glyph_index(c)) {
                        wanted.insert(code, g);
                    }
                });
            }
        }
    }
    let mut lacking = Vec::new();
    for &code in &asked {
        match char::from_u32(code).and_then(|c| face.glyph_index(c)) {
            Some(g) => {
                wanted.insert(code, g);
            }
            None => lacking.push(code),
        }
    }
    if wanted.is_empty() {
        return Err(refuse("Cook.Font.NoGlyph", &[("uri", uri.to_string())]));
    }
    if !lacking.is_empty() {
        let mut chars: String = lacking.iter().take(LISTED).map(|&c| format!("U+{c:04X}")).collect::<Vec<_>>().join(" ");
        if lacking.len() > LISTED {
            chars.push_str(" ...");
        }
        note("Cook.Font.Missing", &[("uri", uri.to_string()), ("count", lacking.len().to_string()), ("chars", chars), ("fallback", fallback.to_string())]);
    }

    let codes: Vec<(u32, GlyphId)> = wanted.into_iter().collect();
    let metrics = match Metrics::of(&face, &codes, size) {
        Ok(m) => m,
        Err(()) => {
            let most = (SIZE_LEAST as u32..size).rev().find(|&s| Metrics::of(&face, &codes, s).is_ok());
            return Err(refuse("Cook.Font.TooLarge", &[("uri", uri.to_string()), ("size", size.to_string()), ("most", most.map_or_else(|| "none".into(), |m| m.to_string()))]));
        }
    };
    let layout = SheetLayout::of(metrics.cell_width, metrics.cell_height, codes.len());
    if layout.sheets > MOST_SHEETS {
        let fits = MOST_SHEETS * layout.across * layout.down;
        return Err(refuse("Cook.Font.TooMany", &[("uri", uri.to_string()), ("count", codes.len().to_string()), ("max", fits.to_string()), ("size", size.to_string())]));
    }
    let font = native_data::font_write(&font_model(&face, &codes, &metrics, &layout)?)?;
    let mut kern = kerning(&face, &codes, f64::from(size) / f64::from(face.units_per_em().max(1)));
    if kern.len() > MOST_KERNS {
        // The pairs that move most are kept.
        let found = kern.len();
        kern.sort_by_key(|&(l, r, x)| (std::cmp::Reverse(x.unsigned_abs()), l, r));
        kern.truncate(MOST_KERNS);
        kern.sort_unstable();
        note("Cook.Font.KernCut", &[("uri", uri.to_string()), ("count", found.to_string()), ("max", MOST_KERNS.to_string())]);
    }
    let stem = &path[..path.len() - ".font.json".len()];
    let facts = FontFacts { glyphs: codes.len(), sheets: layout.sheets, kern: kern.len(), size, missing: lacking.len(), fallback: fallback.to_string() };
    Ok((
        vec![
            (format!("{stem}.brfnt"), font, true),
            (format!("{stem}.kern"), kern_table(&kern)?, true),
            (format!("{stem}.fallback"), format!("{fallback}
").into_bytes(), true),
        ],
        facts,
    ))
}

fn is_surrogate(code: u32) -> bool {
    (0xD800..=0xDFFF).contains(&code)
}

/// A character code of `glyphs.ranges`: a number or "U+hhhh".
fn code_of(v: &Value, at: &str) -> Result<u32> {
    let code = match v {
        Value::Number(_) => as_int(v, at, 0, 0x10FFFF)? as u32,
        Value::String(s) => {
            let hex = s.strip_prefix("U+").or_else(|| s.strip_prefix("u+"));
            hex.filter(|h| (1..=6).contains(&h.len())).and_then(|h| u32::from_str_radix(h, 16).ok()).ok_or_else(|| refuse("Cook.Font.Code", &[("where", at.to_string()), ("value", s.clone())]))?
        }
        _ => return Err(refuse("Cook.Font.Code", &[("where", at.to_string()), ("value", super::particle_json::shown(v))])),
    };
    if code > 0x10FFFF {
        return Err(refuse("Cook.Font.Code", &[("where", at.to_string()), ("value", format!("U+{code:04X}"))]));
    }
    Ok(code)
}

/// The characters `glyphs` asks for by `chars` and `ranges`, and whether it asks for all the font maps.
fn asked_codes(glyphs: Option<&Value>) -> Result<(Vec<u32>, bool)> {
    let Some(glyphs) = glyphs else { return Ok((Vec::new(), false)) };
    let at = "/glyphs";
    let map = object(glyphs, at)?;
    only(map, at, &GLYPH_PARTS)?;
    // Ranges of characters, merged before any is written out: many ranges may name the same ones (C-48).
    let mut spans: Vec<(u32, u32)> = Vec::new();
    if let Some(chars) = map.get("chars") {
        let where_ = at_key(at, "chars");
        for c in text(chars, &where_)?.chars() {
            if !c.is_control() {
                spans.push((c as u32, c as u32));
            }
        }
    }
    if let Some(ranges) = map.get("ranges") {
        let where_ = at_key(at, "ranges");
        for (i, range) in list(ranges, &where_)?.iter().enumerate() {
            let at_range = at_index(&where_, i);
            let pair = list(range, &at_range)?;
            if pair.len() != 2 {
                return Err(super::particle_json::length(&at_range, 2, pair.len()));
            }
            let first = code_of(&pair[0], &at_index(&at_range, 0))?;
            let last = code_of(&pair[1], &at_index(&at_range, 1))?;
            if first > last {
                return Err(refuse("Cook.Font.RangeOrder", &[("where", at_range)]));
            }
            spans.push((first, last));
        }
    }
    let all = match map.get("all") {
        Some(v) => v.as_bool().ok_or_else(|| super::particle_json::not_kind(&at_key(at, "all"), "Cook.Effect.Is.Bool"))?,
        None => false,
    };
    spans.sort_unstable();
    let mut codes = Vec::new();
    let mut next = 0u32;  // past the last character taken
    for (first, last) in spans {
        let first = first.max(next);
        if first > last {
            continue;
        }
        super::budget::items(u64::from(last - first) + 1)?;
        codes.extend((first..=last).filter(|&c| !is_surrogate(c) && !char::from_u32(c).is_some_and(char::is_control)));
        next = last + 1;
    }
    Ok((codes, all))
}

/// A font's sizes in pixels at one size. The game's font layout holds each in 16 bits (native_data::FontModel); a cell
/// must fit a sheet.
struct Metrics {
    scale: f32,
    /// The line's top to its baseline, and its baseline to its bottom (the font's ascender and descender).
    ascent: u16,
    descent: u16,
    linefeed: i16,
    cell_width: u16,
    cell_height: u16,
    /// The cell's baseline row: the highest ink's top above it, and the margin.
    baseline: u16,
    widest: u16,
    /// Each glyph's widths, in the order of the codes.
    widths: Vec<GlyphWidths>,
    /// Each glyph's left edge in source pixels: where its cell's column 0 is.
    origin_x: Vec<i32>,
}

impl Metrics {
    fn of(face: &Face, codes: &[(u32, GlyphId)], size: u32) -> std::result::Result<Self, ()> {
        let scale = size as f32 / f32::from(face.units_per_em().max(1));
        let px = |v: i16| f32::from(v) * scale;
        let ascent = px(face.ascender()).round();
        let descent = (-px(face.descender())).round().max(0.0);
        let linefeed = (ascent + descent + px(face.line_gap()).max(0.0)).round();
        let (mut top, mut bottom, mut widest_ink) = (0i32, 0i32, 0i32);
        let mut boxes = Vec::with_capacity(codes.len());
        for &(_, glyph) in codes {
            let b = face.glyph_bounding_box(glyph).map(|r| {
                let (x0, x1) = ((px(r.x_min)).floor() as i32, (px(r.x_max)).ceil() as i32);
                top = top.max(px(r.y_max).ceil() as i32);
                bottom = bottom.max((-px(r.y_min)).ceil() as i32);
                widest_ink = widest_ink.max(x1 - x0);
                (x0, x1)
            });
            boxes.push(b);
        }
        let cell_width = widest_ink + 2 * MARGIN;
        let baseline = top.max(0) + MARGIN;
        let cell_height = baseline + bottom.max(0) + MARGIN;
        let mut widths = Vec::with_capacity(codes.len());
        let mut origin_x = Vec::with_capacity(codes.len());
        let mut widest = 0;
        for (&(_, glyph), b) in codes.iter().zip(&boxes) {
            let advance = (f32::from(face.glyph_hor_advance(glyph).unwrap_or(0)) * scale).round() as i32;
            let (left, width) = match b {
                Some((x0, x1)) => (x0 - MARGIN, x1 - x0 + 2 * MARGIN),
                None => (0, 0),
            };
            let wide = |v: i32| (i32::from(i16::MIN)..=i32::from(i16::MAX)).contains(&v);
            if !wide(left) || !wide(advance) || advance < 0 {
                return Err(());
            }
            widest = widest.max(advance);
            widths.push(GlyphWidths { left: left as i16, glyph: width as u16, advance: advance as i16 });
            origin_x.push(left);
        }
        let fits = |v: f32| (0.0..=f32::from(i16::MAX)).contains(&v);
        if !fits(ascent + descent) || !fits(linefeed) {
            return Err(());
        }
        // A cell must fit a sheet with its gap pixel.
        if cell_width as usize + 2 > SHEET_MOST || cell_height as usize + 2 > SHEET_MOST {
            return Err(());
        }
        Ok(Metrics {
            scale,
            ascent: ascent as u16,
            descent: descent as u16,
            linefeed: linefeed as i16,
            cell_width: cell_width.max(1) as u16,
            cell_height: cell_height.max(1) as u16,
            baseline: baseline as u16,
            widest: widest as u16,
            widths,
            origin_x,
        })
    }
}

/// How cells lie on sheets: `across` by `down` cells a sheet, one gap pixel before each (as the game's fonts).
struct SheetLayout {
    across: usize,
    down: usize,
    width: usize,
    height: usize,
    sheets: usize,
}

impl SheetLayout {
    fn of(cell_width: u16, cell_height: u16, glyphs: usize) -> Self {
        let (cw, ch) = (cell_width as usize + 1, cell_height as usize + 1);
        let across = ((SHEET_MOST - 1) / cw).clamp(1, glyphs.max(1));
        let rows = glyphs.div_ceil(across);
        let down = ((SHEET_MOST - 1) / ch).clamp(1, rows.max(1));
        // I8 tiles are 8 x 4 pixels.
        let width = (across * cw + 1).next_multiple_of(8);
        let height = (down * ch + 1).next_multiple_of(4);
        SheetLayout { across, down, width, height, sheets: glyphs.div_ceil(across * down).max(1) }
    }
}

/// A glyph's outline as lines in its cell's pixels (y down from the cell's top).
struct Outline {
    lines: Vec<[f32; 4]>,
    start: (f32, f32),
    at: (f32, f32),
    scale: f32,
    origin_x: f32,
    baseline: f32,
}

impl Outline {
    fn map(&self, x: f32, y: f32) -> (f32, f32) {
        (x * self.scale - self.origin_x, self.baseline - y * self.scale)
    }
    fn line(&mut self, to: (f32, f32)) {
        if to != self.at {
            self.lines.push([self.at.0, self.at.1, to.0, to.1]);
        }
        self.at = to;
    }
    /// Segments for a curve whose control polygon is `length` pixels long: about one each half pixel, 2 to 64.
    fn steps(length: f32) -> usize {
        ((length * 2.0).sqrt().ceil() as usize).clamp(2, 64)
    }
}

impl OutlineBuilder for Outline {
    fn move_to(&mut self, x: f32, y: f32) {
        self.close();
        let p = self.map(x, y);
        self.start = p;
        self.at = p;
    }
    fn line_to(&mut self, x: f32, y: f32) {
        let p = self.map(x, y);
        self.line(p);
    }
    fn quad_to(&mut self, x1: f32, y1: f32, x: f32, y: f32) {
        let (p0, p1, p2) = (self.at, self.map(x1, y1), self.map(x, y));
        let length = dist(p0, p1) + dist(p1, p2);
        let n = Self::steps(length);
        for i in 1..=n {
            let t = i as f32 / n as f32;
            let u = 1.0 - t;
            let p = (u * u * p0.0 + 2.0 * u * t * p1.0 + t * t * p2.0, u * u * p0.1 + 2.0 * u * t * p1.1 + t * t * p2.1);
            self.line(if i == n { p2 } else { p });
        }
    }
    fn curve_to(&mut self, x1: f32, y1: f32, x2: f32, y2: f32, x: f32, y: f32) {
        let (p0, p1, p2, p3) = (self.at, self.map(x1, y1), self.map(x2, y2), self.map(x, y));
        let length = dist(p0, p1) + dist(p1, p2) + dist(p2, p3);
        let n = Self::steps(length);
        for i in 1..=n {
            let t = i as f32 / n as f32;
            let u = 1.0 - t;
            let (a, b, c, d) = (u * u * u, 3.0 * u * u * t, 3.0 * u * t * t, t * t * t);
            let p = (a * p0.0 + b * p1.0 + c * p2.0 + d * p3.0, a * p0.1 + b * p1.1 + c * p2.1 + d * p3.1);
            self.line(if i == n { p3 } else { p });
        }
    }
    fn close(&mut self) {
        let start = self.start;
        self.line(start);
    }
}

fn dist(a: (f32, f32), b: (f32, f32)) -> f32 {
    ((a.0 - b.0).powi(2) + (a.1 - b.1).powi(2)).sqrt()
}

/// How much of each pixel (`width` x `height`) the outline covers, 0 to 1, by the nonzero rule: `SUB` sub-scanlines
/// a row, each span's ends to the exact fraction of their pixel.
fn coverage(lines: &[[f32; 4]], width: usize, height: usize) -> Vec<f32> {
    let mut cover = vec![0f32; width * height];
    let mut crossings: Vec<(f32, i32)> = Vec::new();
    let weight = 1.0 / SUB as f32;
    for row in 0..height {
        let (top, bottom) = (row as f32, row as f32 + 1.0);
        let active: Vec<&[f32; 4]> = lines.iter().filter(|l| l[1].min(l[3]) < bottom && l[1].max(l[3]) > top).collect();
        if active.is_empty() {
            continue;
        }
        let cells = &mut cover[row * width..(row + 1) * width];
        for k in 0..SUB {
            let y = top + (k as f32 + 0.5) * weight;
            crossings.clear();
            for l in &active {
                let (x0, y0, x1, y1) = (l[0], l[1], l[2], l[3]);
                if (y0 <= y) != (y1 <= y) {
                    let t = (y - y0) / (y1 - y0);
                    crossings.push((x0 + t * (x1 - x0), if y1 > y0 { 1 } else { -1 }));
                }
            }
            crossings.sort_by(|a, b| a.0.total_cmp(&b.0));
            let (mut winding, mut from) = (0, 0.0);
            for &(x, direction) in &crossings {
                let before = winding;
                winding += direction;
                if before == 0 && winding != 0 {
                    from = x;
                } else if before != 0 && winding == 0 {
                    span(cells, from, x, weight);
                }
            }
        }
    }
    for c in &mut cover {
        *c = c.min(1.0);
    }
    cover
}

/// Adds `weight` times how much of each pixel [`from`, `to`) covers.
fn span(cells: &mut [f32], from: f32, to: f32, weight: f32) {
    let w = cells.len() as f32;
    let (from, to) = (from.clamp(0.0, w), to.clamp(0.0, w));
    if to <= from {
        return;
    }
    let (first, last) = (from.floor() as usize, (to.ceil() as usize).min(cells.len()));
    for (x, cell) in cells.iter_mut().enumerate().take(last).skip(first) {
        let covered = (to.min(x as f32 + 1.0) - from.max(x as f32)).max(0.0);
        *cell += covered * weight;
    }
}

/// The glyphs' coverage on their sheets, a byte a pixel, row by row (`l.width` across), a glyph in each cell in the
/// order of the codes.
fn draw(face: &Face, codes: &[(u32, GlyphId)], m: &Metrics, l: &SheetLayout) -> Vec<Vec<u8>> {
    let (cw, ch) = (m.cell_width as usize, m.cell_height as usize);
    let mut pixels = vec![vec![0u8; l.width * l.height]; l.sheets];
    for (index, &(_, glyph)) in codes.iter().enumerate() {
        let mut outline = Outline { lines: Vec::new(), start: (0.0, 0.0), at: (0.0, 0.0), scale: m.scale, origin_x: m.origin_x[index] as f32, baseline: f32::from(m.baseline) };
        if face.outline_glyph(glyph, &mut outline).is_none() {
            continue;
        }
        outline.close();
        let cover = coverage(&outline.lines, cw, ch);
        let cells = l.across * l.down;
        let (sheet, cell) = (index / cells, index % cells);
        let (x0, y0) = ((cell % l.across) * (cw + 1) + 1, (cell / l.across) * (ch + 1) + 1);
        for y in 0..ch {
            for x in 0..cw {
                pixels[sheet][(y0 + y) * l.width + x0 + x] = (cover[y * cw + x] * 255.0).round() as u8;
            }
        }
    }
    pixels
}

/// The font in the game's layout: its glyphs drawn (draw) into I8 sheets in GX tiles, as the game's fonts have them,
/// made distance sheets as the store makes the game's (formats::font_sheets); every code with its glyph.
fn font_model(face: &Face, codes: &[(u32, GlyphId)], m: &Metrics, l: &SheetLayout) -> Result<FontModel> {
    let (cw, ch) = (m.cell_width as usize, m.cell_height as usize);
    let tiled: Vec<Vec<u8>> = draw(face, codes, m, l)
        .iter()
        .map(|sheet| {
            let mut tiles = Vec::with_capacity(sheet.len());
            for ty in 0..l.height / 4 {
                for tx in 0..l.width / 8 {
                    for py in 0..4 {
                        let at = (ty * 4 + py) * l.width + tx * 8;
                        tiles.extend_from_slice(&sheet[at..at + 8]);
                    }
                }
            }
            tiles
        })
        .collect();
    let images: Vec<Image> = tiled.iter().map(|data| Image { format: Format::I8, width: l.width as u32, height: l.height as u32, levels: 1, data, palette: None }).collect();
    let cells = distance::Cells { width: cw as u32, height: ch as u32, across: l.across as u32, down: l.down as u32 };
    let (sheets, stride) = super::formats::font_sheets(&images, cells, "", &mut super::Stats::default())?;

    let alternate = alternate_of(codes);
    let mut glyphs = m.widths.clone();
    glyphs.resize(l.sheets * l.across * l.down, m.widths[alternate]);
    let height = m.ascent + m.descent;
    Ok(FontModel {
        font_type: 1, // a font of glyph sheets
        encoding: 1,  // UTF-16
        field_range: if distance::is_field_format(Format::I8) { distance::RANGE as u8 } else { 0 },
        linefeed: m.linefeed,
        height,
        // As wide as high: a font size of [n, n] keeps the font's shapes.
        width: height,
        ascent: m.ascent,
        cell_width: m.cell_width,
        cell_height: m.cell_height,
        baseline: m.baseline as i16,
        widest: m.widest,
        default_widths: m.widths[alternate],
        alternate: alternate as u32,
        sheet_kind: super::native_data::SHEET_INTENSITY,
        sheet_width: l.width as u16,
        sheet_height: l.height as u16,
        across: l.across as u16,
        down: l.down as u16,
        sheet_count: l.sheets as u16,
        sheet_stride: stride as u32,
        sheets,
        glyphs,
        codes: codes.iter().enumerate().map(|(index, &(code, _))| (code, index as u32)).collect(),
    })
}

/// The font's pair kerning between its characters below KERN_BELOW, in whole source pixels: its glyph positioning table's `kern` feature's
/// pair adjustments, or (with none) its `kern` table's horizontal pairs. Pairs of 0 are left out.
fn kerning(face: &Face, codes: &[(u32, GlyphId)], scale: f64) -> Vec<(u16, u16, i32)> {
    let kerned: Vec<(u16, GlyphId)> = codes.iter().filter(|&&(c, _)| c < KERN_BELOW).map(|&(c, g)| (c as u16, g)).collect();
    let mut pairs: BTreeMap<(u16, u16), i32> = BTreeMap::new();
    let mut from_gpos = false;
    if let Some(gpos) = face.tables().gpos {
        let mut lookups: Vec<u16> = Vec::new();
        for i in 0..gpos.features.len() {
            if let Some(feature) = gpos.features.get(i) {
                if feature.tag == ttf_parser::Tag::from_bytes(b"kern") {
                    lookups.extend(feature.lookup_indices);
                }
            }
        }
        lookups.sort_unstable();
        lookups.dedup();
        for index in lookups {
            let Some(lookup) = gpos.lookups.get(index) else { continue };
            from_gpos = true;
            let subtables: Vec<ttf_parser::gpos::PairAdjustment> = lookup
                .subtables
                .into_iter::<ttf_parser::gpos::PositioningSubtable>()
                .filter_map(|s| match s {
                    ttf_parser::gpos::PositioningSubtable::Pair(p) => Some(p),
                    _ => None,
                })
                .collect();
            if subtables.is_empty() {
                continue;
            }
            for &(left, first) in &kerned {
                for &(right, second) in &kerned {
                    // The first subtable that holds the pair decides it within a lookup.
                    for sub in &subtables {
                        let value = match sub {
                            ttf_parser::gpos::PairAdjustment::Format1 { coverage, sets } => {
                                let Some(set) = coverage.get(first).and_then(|i| sets.get(i)) else { continue };
                                let Some((v, _)) = set.get(second) else { continue };
                                v.x_advance
                            }
                            ttf_parser::gpos::PairAdjustment::Format2 { coverage, classes, matrix } => {
                                if !coverage.contains(first) {
                                    continue;
                                }
                                matrix.get((classes.0.get(first), classes.1.get(second))).map_or(0, |(v, _)| v.x_advance)
                            }
                        };
                        *pairs.entry((left, right)).or_default() += i32::from(value);
                        break;
                    }
                }
            }
        }
    }
    if !from_gpos {
        if let Some(kern) = face.tables().kern {
            for sub in kern.subtables.into_iter().filter(|s| s.horizontal && !s.variable && !s.has_cross_stream && !s.has_state_machine) {
                for &(left, first) in &kerned {
                    for &(right, second) in &kerned {
                        if let Some(v) = sub.glyphs_kerning(first, second) {
                            *pairs.entry((left, right)).or_default() += i32::from(v);
                        }
                    }
                }
            }
        }
    }
    pairs
        .into_iter()
        .map(|((l, r), v)| (l, r, (f64::from(v) * scale).round() as i32))
        .filter(|&(_, _, x)| x != 0)
        .collect()
}

/// `<path>.kern`: int columns left, right (character codes) and x (source pixels added between them), by left then
/// right.
fn kern_table(pairs: &[(u16, u16, i32)]) -> Result<Vec<u8>> {
    let rows: Vec<Value> = pairs.iter().map(|&(l, r, x)| serde_json::json!({ "left": l, "right": r, "x": x })).collect();
    let json = serde_json::json!({ "columns": { "left": "int", "right": "int", "x": "int" }, "rows": rows });
    Ok(super::table::TableIr::from_json(json.to_string().as_bytes())?.to_ntbl())
}

// ---- Version 4: glyphs from their outlines ------------------------------------------------------------------------------

/// The font layout whose glyphs are three-channel fields made from outlines (font_mtsdf). What differs from version 3
/// (native_data::font_write, which the disc's fonts and the mods' fonts keep, and which still reads):
/// - the sheets are RGBA8 records of SHEET_FIELDS kind, one level, never block compressed: the median of red, green and blue
///   is the fill's distance, alpha the whole outline's; the edge at one half, `distance range` texels from 0 to 1;
/// - the header's height and width are the em in source pixels (font_mtsdf::EM), the same for every font of the kind, so a
///   text's scale is its font size over 48;
/// - a glyph is a record of 40 bytes: f32 advance, bearing x, bearing y (the ink's left right of the pen and its top above
///   the baseline), f32 plane left, top, right, bottom (the quad to draw, from the pen on the baseline, y up); u16 sheet,
///   atlas left, top, right, bottom (the same quad's texels), u16 of 0. All in source pixels. The quad holds the ink and the
///   field's spread on all four sides, so an outline or a glow is cut on none. A glyph without ink has an empty quad.
pub const OUTLINE_VERSION: u32 = 4;
pub const SHEET_FIELDS: u16 = 3;
const OUTLINE_GLYPH: usize = 40;
/// A cell holds a whole em and the field's spread around it; its gap pixels hold 0, which is where a field ends.
const CELL: usize = (font_mtsdf::EM + font_mtsdf::RANGE) as usize;
const PITCH: usize = CELL + 2;
/// Cells across and down a sheet.
const GRID: usize = (SHEET_MOST - 1) / PITCH;

/// A glyph of a font, of either version, in its source pixels from the pen on the baseline, y up.
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct GlyphRecord {
    pub advance: f32,
    /// The ink's left edge and top; a version 3 font names only its cell's.
    pub bearing: [f32; 2],
    /// The quad to draw: left, top, right, bottom.
    pub plane: [f32; 4],
    pub sheet: u16,
    /// The quad's texels on its sheet: left, top, right, bottom.
    pub atlas: [u16; 4],
}

/// A font as a program reads it: either version.
#[derive(Clone, Debug, PartialEq)]
pub struct FontFile {
    pub version: u32,
    pub sheet_kind: u16,
    /// A text's scale is its font size over this.
    pub height: u16,
    pub ascent: u16,
    pub linefeed: i16,
    pub field_range: u8,
    pub sheet_count: usize,
    pub sheet_size: (u16, u16),
    pub glyphs: Vec<GlyphRecord>,
    /// Each code the font draws and its glyph, by code.
    pub codes: BTreeMap<u32, u32>,
    pub alternate: u32,
    /// The sheets' records and the bytes from one to the next.
    pub sheets: Vec<u8>,
    pub sheet_stride: usize,
}

/// Takes cells of sheets for glyphs, first the lowest free one: a glyph past a cell takes as many as it needs.
#[derive(Default)]
struct Packer {
    sheets: Vec<[[bool; GRID]; GRID]>,
}

impl Packer {
    fn place(&mut self, width: usize, height: usize) -> Option<(usize, usize, usize)> {
        let cells = |texels: usize| (texels + 2).div_ceil(PITCH);
        let (across, down) = (cells(width), cells(height));
        if across > GRID || down > GRID {
            return None;
        }
        for sheet in 0.. {
            if sheet == self.sheets.len() {
                self.sheets.push([[false; GRID]; GRID]);
            }
            let taken = &mut self.sheets[sheet];
            for y in 0..=GRID - down {
                for x in 0..=GRID - across {
                    if taken[y..y + down].iter().all(|row| !row[x..x + across].contains(&true)) {
                        taken[y..y + down].iter_mut().for_each(|row| row[x..x + across].fill(true));
                        return Some((sheet, x * PITCH + 1, y * PITCH + 1));
                    }
                }
            }
        }
        None
    }
}

/// The version 4 font of `codes` (by code, each with its glyph): the fields are made side by side on every processor, and
/// the file is the same whatever their number.
pub fn outline_font(face: &Face, codes: &[(u32, GlyphId)]) -> Result<Vec<u8>> {
    let scale = f64::from(font_mtsdf::EM) / f64::from(face.units_per_em().max(1));
    let shapes: Vec<Option<(Field, [f64; 4])>> = side_by_side(codes, |&(_, glyph)| {
        let shape = Shape::of(face, glyph)?;
        let ink = shape.bounds();
        Some((Field::of(shape), ink))
    });
    let mut packer = Packer::default();
    let mut sheets: Vec<Vec<[u8; 4]>> = Vec::new();
    let mut glyphs = Vec::with_capacity(codes.len());
    for (&(code, glyph), drawn) in codes.iter().zip(&shapes) {
        let mut record = GlyphRecord { advance: (f64::from(face.glyph_hor_advance(glyph).unwrap_or(0)) * scale) as f32, ..GlyphRecord::default() };
        if let Some((field, ink)) = drawn {
            let Some((sheet, x, y)) = packer.place(field.width, field.height) else {
                bail!("U+{code:04X} is {} x {} texels, larger than a sheet", field.width, field.height);
            };
            sheets.resize(packer.sheets.len().max(sheets.len()), vec![[0u8; 4]; SHEET_MOST * SHEET_MOST]);
            for (row, texels) in field.texels.chunks_exact(field.width).enumerate() {
                let at = (y + row) * SHEET_MOST + x;
                sheets[sheet][at..at + field.width].copy_from_slice(texels);
            }
            record.bearing = [ink[0] as f32, -ink[1] as f32];
            record.plane = [field.left as f32, -field.top as f32, (field.left + field.width as f64) as f32, -(field.top + field.height as f64) as f32];
            record.sheet = sheet as u16;
            record.atlas = [x, y, x + field.width, y + field.height].map(|v| v as u16);
        }
        glyphs.push(record);
    }
    if sheets.is_empty() {
        sheets.push(vec![[0u8; 4]; SHEET_MOST * SHEET_MOST]);
    }
    let mut records = Vec::new();
    let count = sheets.len();
    for texels in sheets {
        records.extend_from_slice(&fields_record(texels)?);
    }
    outline_write(face, codes, &glyphs, records, count, scale)
}

/// The texture record of a sheet of fields: cook::distance's record of one channel, with all four.
fn fields_record(texels: Vec<[u8; 4]>) -> Result<Vec<u8>> {
    let rgba: Vec<u8> = texels.iter().flatten().copied().collect();
    let one = texels.len();
    let mut record = super::texture::field_record(SHEET_MOST as u32, SHEET_MOST as u32, false, texels)?;
    record.truncate(record.len() - one);
    record[28] = LAYOUT_RGBA8;
    record.extend_from_slice(&rgba);
    let size = record.len() as u32;
    record[12..16].copy_from_slice(&size.to_le_bytes());
    super::texture::verify_record(&record)?;
    // The next record starts on a 32-byte boundary.
    record.resize(record.len().next_multiple_of(32), 0);
    Ok(record)
}

/// `work` of every item, in their order, on every processor.
fn side_by_side<T: Sync, R: Send>(items: &[T], work: impl Fn(&T) -> R + Sync) -> Vec<R> {
    let next = std::sync::atomic::AtomicUsize::new(0);
    let threads = std::thread::available_parallelism().map_or(1, usize::from).min(items.len().max(1));
    let mut done: Vec<(usize, R)> = std::thread::scope(|scope| {
        let workers: Vec<_> = (0..threads)
            .map(|_| {
                scope.spawn(|| {
                    let mut mine = Vec::new();
                    loop {
                        let i = next.fetch_add(1, std::sync::atomic::Ordering::Relaxed);
                        let Some(item) = items.get(i) else { return mine };
                        mine.push((i, work(item)));
                    }
                })
            })
            .collect();
        workers.into_iter().flat_map(|w| w.join().unwrap_or_else(|panic| std::panic::resume_unwind(panic))).collect()
    });
    done.sort_unstable_by_key(|d| d.0);
    done.into_iter().map(|d| d.1).collect()
}

fn outline_write(face: &Face, codes: &[(u32, GlyphId)], glyphs: &[GlyphRecord], sheets: Vec<u8>, sheet_count: usize, scale: f64) -> Result<Vec<u8>> {
    if codes.len() > usize::from(u16::MAX) {
        bail!("a font of {} glyphs", codes.len());
    }
    let alternate = alternate_of(codes);
    let whole = |units: f64| (units * scale).round();
    let (ascent, descent) = (whole(f64::from(face.ascender())), whole(-f64::from(face.descender())).max(0.0));
    let linefeed = ascent + descent + whole(f64::from(face.line_gap())).max(0.0);
    let widest = glyphs.iter().map(|g| g.advance.ceil()).fold(0.0, f32::max);
    if !(0.0..=32767.0).contains(&ascent) || !(0.0..=32767.0).contains(&linefeed) || widest > 32767.0 {
        bail!("a font whose line is {linefeed} pixels high and widest glyph {widest}");
    }
    // Version 3's header and code ranges, from its own writer: a model whose glyphs are the codes', with no sheets.
    let widths = |g: &GlyphRecord| GlyphWidths { left: g.plane[0].floor() as i16, glyph: (g.plane[2] - g.plane[0]).ceil() as u16, advance: g.advance.round() as i16 };
    let model = FontModel {
        font_type: 1,
        encoding: 1,
        field_range: font_mtsdf::RANGE as u8,
        linefeed: linefeed as i16,
        height: font_mtsdf::EM as u16,
        width: font_mtsdf::EM as u16,
        ascent: ascent as u16,
        cell_width: 0,
        cell_height: 0,
        baseline: ascent as i16,
        widest: widest as u16,
        default_widths: widths(&glyphs[alternate]),
        alternate: alternate as u32,
        sheet_kind: SHEET_FIELDS,
        sheet_width: SHEET_MOST as u16,
        sheet_height: SHEET_MOST as u16,
        across: glyphs.len() as u16,
        down: 1,
        sheet_count: 1,
        sheet_stride: 0,
        sheets: Vec::new(),
        glyphs: vec![GlyphWidths::default(); glyphs.len()],
        codes: codes.iter().enumerate().map(|(index, &(code, _))| (code, index as u32)).collect(),
    };
    let mut out = native_data::font_write(&model)?;
    let word = |out: &[u8], at: usize| u32::from_le_bytes(out[at..at + 4].try_into().unwrap()) as usize;
    let glyphs_at = word(&out, 0x4C);
    out.truncate(glyphs_at);
    for g in glyphs {
        for v in [g.advance, g.bearing[0], g.bearing[1], g.plane[0], g.plane[1], g.plane[2], g.plane[3]] {
            out.extend_from_slice(&v.to_le_bytes());
        }
        for v in [g.sheet, g.atlas[0], g.atlas[1], g.atlas[2], g.atlas[3], 0] {
            out.extend_from_slice(&v.to_le_bytes());
        }
    }
    out.resize(out.len().next_multiple_of(32), 0);
    let sheets_at = out.len() as u32;
    let stride = (sheets.len() / sheet_count) as u32;
    out.extend_from_slice(&sheets);
    let size = u32::try_from(out.len()).map_err(|_| anyhow::anyhow!("a font of {} bytes", out.len()))?;
    for (at, v) in [(4, OUTLINE_VERSION), (8, size), (0x38, stride), (0x50, sheets_at)] {
        out[at..at + 4].copy_from_slice(&v.to_le_bytes());
    }
    for (at, v) in [(0x18, CELL as u16), (0x1A, CELL as u16), (0x2C, sheet_count as u16), (0x32, GRID as u16), (0x34, GRID as u16)] {
        out[at..at + 2].copy_from_slice(&v.to_le_bytes());
    }
    Ok(out)
}

/// A font file of version 3 or 4. Every place and number it names is checked against the file.
pub fn read_font(bytes: &[u8]) -> Result<FontFile> {
    let part = |at: usize, len: usize| bytes.get(at..at.saturating_add(len)).ok_or_else(|| anyhow::anyhow!("a font file cut at {at:#x}"));
    let u16_at = |at: usize| part(at, 2).map(|b| u16::from_le_bytes([b[0], b[1]]));
    let u32_at = |at: usize| part(at, 4).map(|b| u32::from_le_bytes([b[0], b[1], b[2], b[3]]));
    let f32_at = |at: usize| u32_at(at).map(f32::from_bits);
    if part(0, 4)? != b"NFNT" {
        bail!("not a font file");
    }
    let version = u32_at(4)?;
    if version != native_data::FONT_VERSION && version != OUTLINE_VERSION {
        bail!("a font of version {version}; this reads {} and {OUTLINE_VERSION}", native_data::FONT_VERSION);
    }
    if u32_at(8)? as usize > bytes.len() {
        bail!("a font of {} bytes, {} are there", u32_at(8)?, bytes.len());
    }
    let outlines = version == OUTLINE_VERSION;
    let sheet_kind = u16_at(0x26)?;
    if outlines != (sheet_kind == SHEET_FIELDS) || sheet_kind > SHEET_FIELDS {
        bail!("a font of version {version} with sheets of kind {sheet_kind}");
    }
    let (sheet_count, sheet_size) = (u16_at(0x2C)? as usize, (u16_at(0x2E)?, u16_at(0x30)?));
    let (stride, glyph_count, range_count) = (u32_at(0x38)? as usize, u32_at(0x3C)? as usize, u32_at(0x40)? as usize);
    let (ranges, entries, glyphs_at, sheets_at) = (u32_at(0x44)? as usize, u32_at(0x48)? as usize, u32_at(0x4C)? as usize, u32_at(0x50)? as usize);
    let (cell_width, cell_height, baseline) = (u16_at(0x18)?, u16_at(0x1A)?, u16_at(0x1C)? as i16);
    let size = if outlines { OUTLINE_GLYPH } else { 12 };
    part(glyphs_at, glyph_count.saturating_mul(size))?;
    let mut glyphs = Vec::with_capacity(glyph_count);
    for index in 0..glyph_count {
        let at = glyphs_at + index * size;
        let glyph = if outlines {
            let f = |k: usize| f32_at(at + 4 * k);
            let h = |k: usize| u16_at(at + 28 + 2 * k);
            GlyphRecord { advance: f(0)?, bearing: [f(1)?, f(2)?], plane: [f(3)?, f(4)?, f(5)?, f(6)?], sheet: h(0)?, atlas: [h(1)?, h(2)?, h(3)?, h(4)?] }
        } else {
            let (sheet, x, y) = (u16_at(at)?, u16_at(at + 2)?, u16_at(at + 4)?);
            let (left, width, advance) = (f32::from(u16_at(at + 6)? as i16), u16_at(at + 8)?, u16_at(at + 10)? as i16);
            let top = f32::from(baseline);
            GlyphRecord {
                advance: f32::from(advance),
                bearing: [left, top],
                plane: [left, top, left + f32::from(width), top - f32::from(cell_height)],
                sheet,
                atlas: [x, y, x.saturating_add(width.min(cell_width)), y.saturating_add(cell_height)],
            }
        };
        let numbers = [glyph.advance, glyph.bearing[0], glyph.bearing[1]].into_iter().chain(glyph.plane);
        if glyph.sheet as usize >= sheet_count || glyph.atlas[2] > sheet_size.0 || glyph.atlas[3] > sheet_size.1 || !numbers.into_iter().all(f32::is_finite) {
            bail!("glyph {index} lies outside the font's sheets");
        }
        glyphs.push(glyph);
    }
    let mut codes = BTreeMap::new();
    let mut before = None;
    for range in 0..range_count {
        let at = ranges + 12 * range;
        let (first, last, entry) = (u32_at(at)?, u32_at(at + 4)?, u32_at(at + 8)? as usize);
        if last < first || last > 0x10FFFF || before.is_some_and(|b| first <= b) {
            bail!("the font's code ranges are not in order at U+{first:04X}");
        }
        before = Some(last);
        for code in first..=last {
            let glyph = u32_at(entries + 4 * (entry + (code - first) as usize))?;
            if glyph != native_data::NO_GLYPH {
                if glyph as usize >= glyph_count {
                    bail!("U+{code:04X}: glyph {glyph} of {glyph_count}");
                }
                codes.insert(code, glyph);
            }
        }
    }
    let sheets = part(sheets_at, sheet_count.saturating_mul(stride))?.to_vec();
    Ok(FontFile {
        version,
        sheet_kind,
        height: u16_at(0x12)?,
        ascent: u16_at(0x16)?,
        linefeed: u16_at(0x10)? as i16,
        field_range: part(0xE, 1)?[0],
        sheet_count,
        sheet_size,
        glyphs,
        codes,
        alternate: u32_at(0x28)?,
        sheets,
        sheet_stride: stride,
    })
}

/// The glyph a code without one draws: of the replacement character, a question mark or a space the first there is.
fn alternate_of(codes: &[(u32, GlyphId)]) -> usize {
    ['\u{FFFD}', '?', ' '].iter().find_map(|&c| codes.iter().position(|&(code, _)| code == c as u32)).unwrap_or(0)
}

#[path = "font_mtsdf.rs"]
pub mod font_mtsdf;

#[cfg(test)]
#[path = "font_cook_tests.rs"]
pub(crate) mod tests;
