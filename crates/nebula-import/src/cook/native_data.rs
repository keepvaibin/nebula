//! The disc's data files in the host's byte order (the game reads its data natively, with no swap at
//! access). Each converter turns every field the game reads into little-endian and marks the file, so the game can
//! refuse a file that was not cooked.
//!
//! - JPC (particles, after cook::formats::jpc rewrote its textures): the header's counts and texture offset, each
//!   resource's index and block count, every block's size and fields (BEM1 dynamics, FLD1 fields, BSP1 base shape and
//!   its texture-coordinate table and colour keys, ESP1 extra shape, SSP1 child shape, ETX1 indirect matrix, KFA1
//!   keys, TDB1 texture indices) and the TEX1 blocks' sizes and image headers (ResTIMG, host_timg). Block
//!   magics stay bytes; byte 3 of a cooked file ("JPAC2-10") becomes 'c'.
//! - BRLYT/BRLAN (layouts and their animations): the file header's numbers (its byte-order mark reads 0xFEFF in host
//!   order once cooked), every block's size and numbers: layout size, texture/font name tables, the material list
//!   (colours, resource bits, texture indices, texture and indirect SRTs), panes (transform floats, vertex colours,
//!   texture coordinates, a text box's numbers and its UTF-16 text as messages' (tags kept), a window's inflation,
//!   content and frame table), groups, and the animation tag/share/animation blocks down to their keys. Block
//!   kinds and names stay characters.
//! - BRFNT (fonts, after cook::formats::font made the sheets records): the flat layout "NFNT" (font_native, font_write):
//!   header, code ranges, glyph table, sheets.
//! - J3D animations (BCK, BCA, BTK, BRK, BPK, BPA, BTP, BVA, BLK, BLA, BXK, BXA): headers, counts, offsets and the
//!   16-bit and float arrays by block type, the name tables (j3d_animation).
//! - J3D models and material tables (BMD, BDL, BMT; j3d_model): headers, block headers, INF1, JNT1, EVP1, DRW1 and
//!   the name tables, VTX1 (format list, arrays by their component type), SHP1 (shape data, tables, vertex
//!   descriptors, display lists' counts and 16-bit indices), MAT3 (every table by its record layout) and MDL3's
//!   tables (its command lists stay: the game does not read them), TEX1's image headers.
//! - BTI (texture files, after cook::formats::bti): the image header (host_timg).
//! - BAS (sound animations): native records, "NBAS" (bas).
//! - BRS/BMT (rhythm library remix and ME table files): words; the ME table as packed named records (rhythm).
//! - BCT/CSW (Wii Remote speaker table and waves): the table as packed named records; headers, samples (speaker).
//! - CIT (chord tables, "CITS"): size, counts, offset tables, scale note offsets (cit).
//!
//! The sound data (the audio archive, sequences, ME programs) is cooked to its own formats by cook::sound.

use super::distance;
use super::texture::Format;
use anyhow::{bail, Context, Result};
use std::collections::HashSet;

fn be32(bytes: &[u8], at: usize) -> Result<u32> {
    Ok(u32::from_be_bytes(bytes.get(at..at + 4).context("a field past the file's end")?.try_into().unwrap()))
}

fn be16(bytes: &[u8], at: usize) -> Result<u16> {
    Ok(u16::from_be_bytes(bytes.get(at..at + 2).context("a field past the file's end")?.try_into().unwrap()))
}

fn byte(bytes: &[u8], at: usize) -> Result<u8> {
    bytes.get(at).copied().context("a field past the file's end")
}

fn part(bytes: &[u8], from: usize, to: usize) -> Result<&[u8]> {
    bytes.get(from..to).context("a field past the file's end")
}

/// The big-endian 32-bit field at `at` of `source`, written to `out` in host order.
fn host32(source: &[u8], out: &mut [u8], at: usize) -> Result<u32> {
    let value = be32(source, at)?;
    out[at..at + 4].copy_from_slice(&value.to_le_bytes());
    Ok(value)
}

/// The big-endian 16-bit field at `at` of `source`, written to `out` in host order.
fn host16(source: &[u8], out: &mut [u8], at: usize) -> Result<u16> {
    let value = be16(source, at)?;
    out[at..at + 2].copy_from_slice(&value.to_le_bytes());
    Ok(value)
}

/// The 32-bit words at [from, to) of a block at `at`.
fn host_words(src: &[u8], out: &mut [u8], at: usize, from: usize, to: usize) -> Result<()> {
    for o in (from..to).step_by(4) {
        host32(src, out, at + o)?;
    }
    Ok(())
}

/// The 16-bit values at [from, to) of a block at `at`.
fn host_halves(src: &[u8], out: &mut [u8], at: usize, from: usize, to: usize) -> Result<()> {
    for o in (from..to).step_by(2) {
        host16(src, out, at + o)?;
    }
    Ok(())
}

/// A particle file (JPC) in host byte order.
pub fn jpc_host(bytes: &[u8]) -> Result<Vec<u8>> {
    if bytes.starts_with(b"JPAc2-10") {
        return Ok(bytes.to_vec());
    }
    if !bytes.starts_with(b"JPAC2-10") {
        bail!("not a particle file");
    }
    let mut out = bytes.to_vec();
    let resources = host16(bytes, &mut out, 8)? as usize;
    let textures = host16(bytes, &mut out, 0xA)? as usize;
    let tex_offset = host32(bytes, &mut out, 0xC)? as usize;
    let mut at = 0x10;
    for _ in 0..resources {
        host16(bytes, &mut out, at)?; // user index
        let blocks = host16(bytes, &mut out, at + 2)? as usize;
        at += 8;
        for _ in 0..blocks {
            let magic: [u8; 4] = bytes.get(at..at + 4).context("a block past the file's end")?.try_into().unwrap();
            let size = host32(bytes, &mut out, at + 4)? as usize;
            if size < 8 || at + size > bytes.len() {
                bail!("block {} at {at:#x}: size {size:#x}", String::from_utf8_lossy(&magic));
            }
            match &magic {
                b"BEM1" => {
                    host_words(bytes, &mut out, at, 0x8, 0x68)?; // flags, user work, three vectors, thirteen floats
                    host_halves(bytes, &mut out, at, 0x68, 0x78)?; // rotation, frames, life, volume size, divisions
                }
                b"FLD1" => host_words(bytes, &mut out, at, 0x8, 0x40)?,
                b"BSP1" => {
                    // Every field read lies in the block (P-310): the fixed fields to 0x26, the coordinate animation's
                    // table to 0x5C when it has one, each colour-key table where the block says it is.
                    let inside = |end: usize, what: &str| -> Result<()> {
                        if end > size {
                            bail!("BSP1 block at {at:#x}: {what} ends at {end:#x}, past the block's {size:#x} bytes");
                        }
                        Ok(())
                    };
                    inside(0x26, "its fields")?;
                    let flags = host32(bytes, &mut out, at + 0x8)?;
                    let prm = host16(bytes, &mut out, at + 0xC)? as usize;
                    let env = host16(bytes, &mut out, at + 0xE)? as usize;
                    host_words(bytes, &mut out, at, 0x10, 0x18)?; // base size x, y
                    host16(bytes, &mut out, at + 0x18)?; // blend mode
                    host16(bytes, &mut out, at + 0x24)?; // colour animation's last frame
                    if flags & 0x0100_0000 != 0 {
                        inside(0x34 + 0x28, "its texture-coordinate animation table")?;
                        host_words(bytes, &mut out, at, 0x34, 0x34 + 0x28)?; // texture-coordinate animation table
                    }
                    let tables = [
                        (bytes[at + 0x21] & 0x02 != 0, prm, bytes[at + 0x22], "its primary colour's key table"),
                        (bytes[at + 0x21] & 0x08 != 0, env, bytes[at + 0x23], "its environment colour's key table"),
                    ];
                    for (on, offset, keys, what) in tables {
                        if on {
                            inside(offset + 6 * keys as usize, what)?;
                            for k in 0..keys as usize {
                                host16(bytes, &mut out, at + offset + 6 * k)?; // key frame; the colour is bytes
                            }
                        }
                    }
                }
                b"ESP1" => {
                    host_words(bytes, &mut out, at, 0x8, 0x28)?;
                    host_halves(bytes, &mut out, at, 0x28, 0x2C)?;
                    host_words(bytes, &mut out, at, 0x2C, 0x60)?;
                }
                b"SSP1" => {
                    host_words(bytes, &mut out, at, 0x8, 0x34)?;
                    host32(bytes, &mut out, at + 0x3C)?; // timing (the two colours are bytes)
                    host_halves(bytes, &mut out, at, 0x40, 0x44)?; // life, rate
                    host16(bytes, &mut out, at + 0x46)?; // rotation speed
                }
                b"ETX1" => host_words(bytes, &mut out, at, 0x8, 0x24)?,
                b"KFA1" => {
                    let keys = byte(bytes, at + 9)? as usize;
                    host_words(bytes, &mut out, at, 0xC, 0xC + 16 * keys)?;
                }
                b"TDB1" => host_halves(bytes, &mut out, at, 0x8, size & !1)?,
                _ => bail!("unknown block {} at {at:#x}", String::from_utf8_lossy(&magic)),
            }
            at += size;
        }
    }
    let mut at = tex_offset;
    for _ in 0..textures {
        let size = host32(bytes, &mut out, at + 4)? as usize;
        if size < 8 || at + size > bytes.len() {
            bail!("texture block at {at:#x}: size {size:#x}");
        }
        host_timg(bytes, &mut out, at + 0x20)?; // after the block's kind, size and name
        at += size;
    }
    out[3] = b'c';
    Ok(out)
}

/// An image header (ResTIMG) at `at` in host order: width, height, LOD bias, image offset (the bytes between stay
/// bytes). Palettes are applied, so their eight bytes are cleared: they are the game's image pointer, null in a file.
fn host_timg(src: &[u8], out: &mut [u8], at: usize) -> Result<()> {
    host16(src, out, at + 2)?;
    host16(src, out, at + 4)?;
    out.get_mut(at + 8..at + 0x10).context("an image header past the file's end")?.fill(0);
    host16(src, out, at + 0x1A)?;
    host32(src, out, at + 0x1C)?;
    Ok(())
}

/// A texture file (BTI, after cook::formats::bti) in host order: its image header. A cooked one (a mod's) only when its
/// record lies whole after its 64-byte header (M-168).
pub fn bti_host(bytes: &[u8]) -> Result<Vec<u8>> {
    if bytes.starts_with(b"NBTI") {
        verify_nbti(bytes)?;
        return Ok(bytes.to_vec());
    }
    if bytes.len() < 0x20 { bail!("a texture file shorter than its header"); }
    let image_at = be32(bytes, 0x1C)? as usize;
    let image_at = if image_at == 0 { 32 } else { image_at };
    let image = bytes.get(image_at..).context("texture image past its file")?;
    let mut out = Vec::with_capacity(64 + image.len());
    let word = |out: &mut Vec<u8>, value: u32| out.extend_from_slice(&value.to_le_bytes());
    for value in [0x4954_424E, 1, be16(bytes, 2)? as u32, be16(bytes, 4)? as u32, bytes[0x18] as u32, 64] {
        word(&mut out, value);
    }
    for value in [bytes[0x16] as i8 as f32 * 0.125, bytes[0x17] as i8 as f32 * 0.125,
                  be16(bytes, 0x1A)? as i16 as f32 * 0.01] { word(&mut out, value.to_bits()); }
    out.extend_from_slice(&[bytes[0], bytes[1], bytes[6], bytes[7], bytes[0x10], 1u8 << bytes[0x13].min(2), bytes[0x14], bytes[0x15]]);
    out.resize(64, 0);
    out.extend_from_slice(image);
    Ok(out)
}

/// A cooked texture file: version 1, its record at 64, the record's own size within the file (texture::verify_record).
pub fn verify_nbti(bytes: &[u8]) -> Result<()> {
    let word = |at: usize| -> Result<u32> { Ok(u32::from_le_bytes(bytes.get(at..at + 4).context("a cooked texture file shorter than its header")?.try_into().unwrap())) };
    if word(4)? != 1 || word(20)? != 64 {
        bail!("a cooked texture file of another layout");
    }
    super::texture::verify_record(&bytes[64..])
}

/// The font layout's version ("NFNT").
pub const FONT_VERSION: u32 = 3;

/// How the glyph writer draws a font's sheets (FontResourceFormat.hpp SheetKind): an intensity (the value in every
/// channel, the colours mapped over it), a coverage (alpha only) or colours of their own.
pub const SHEET_INTENSITY: u16 = 0;
pub const SHEET_COVERAGE: u16 = 1;
pub const SHEET_COLOUR: u16 = 2;

/// The sheet kind of a source font's sheet format (the disc's texel codes: I4 0, I8 1, IA4 2, IA8 3, RGB565 4, RGB5A3 5,
/// RGBA8 6): intensities for I4 and I8, colours for the three colour formats, coverage otherwise.
pub fn sheet_kind(format: u16) -> u16 {
    match format {
        0 | 1 => SHEET_INTENSITY,
        4..=6 => SHEET_COLOUR,
        _ => SHEET_COVERAGE,
    }
}
const FONT_HEADER: usize = 0x60;
/// A code's entry in a range when it has no glyph.
pub const NO_GLYPH: u32 = u32::MAX;
/// Codes without a glyph that a range runs on over (each an entry of 4 bytes) before a new range (12 bytes) starts.
const RANGE_GAP: u32 = 3;

/// A glyph's widths in the font's pixels: where its cell starts right of the pen, its cell's inked width and the pen's
/// step (FontResourceFormat.hpp CharWidths).
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct GlyphWidths {
    pub left: i16,
    pub glyph: u16,
    pub advance: i16,
}

/// A font as the game's layout "NFNT" holds it (font_write): what the disc's BRFNT gives (font_native) and what a mod's
/// font draws (cook::font_cook). Sizes are the font's pixels; the sheets' are their source pixels.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct FontModel {
    pub font_type: u8,
    /// How the font's own text is read (Font.hpp FontEncoding).
    pub encoding: u8,
    /// The sheets' distance range in their texels (cook::distance), 0 when they are pictures.
    pub field_range: u8,
    pub linefeed: i16,
    pub height: u16,
    pub width: u16,
    pub ascent: u16,
    pub cell_width: u16,
    pub cell_height: u16,
    /// The cell's baseline row.
    pub baseline: i16,
    pub widest: u16,
    pub default_widths: GlyphWidths,
    /// The glyph a code without one draws.
    pub alternate: u32,
    /// How the glyph writer draws the sheets (SHEET_INTENSITY, SHEET_COVERAGE, SHEET_COLOUR).
    pub sheet_kind: u16,
    pub sheet_width: u16,
    pub sheet_height: u16,
    /// Cells across and down a sheet, each `cell_width` x `cell_height` after a gap pixel.
    pub across: u16,
    pub down: u16,
    pub sheet_count: u16,
    pub sheet_stride: u32,
    /// The sheets' records (texture::field_record or cook_sheet), `sheet_stride` apart.
    pub sheets: Vec<u8>,
    /// Each glyph's widths: `sheet_count * across * down` of them, a sheet's cells row by row.
    pub glyphs: Vec<GlyphWidths>,
    /// Each code with a glyph, and its glyph, by code.
    pub codes: Vec<(u32, u32)>,
}

/// A font in the game's native layout "NFNT" (FontResourceFormat.hpp FontFile), host order, every place an offset from
/// the file's start:
/// - header (0x60 bytes): "NFNT", version, size; u8 font type, encoding, the sheets' distance range and a spare; i16
///   line feed, u16 height, width and ascent; u16 cell width and height, i16 baseline, u16 widest char; the default
///   widths (i16 left, u16 glyph width, i16 char width); u16 sheet format; u32 alternate glyph; u16 sheet count, sheet
///   width and height (source pixels), cells across and down, a spare; u32 sheet stride, glyph count and range count;
///   the places of the ranges, the code glyphs, the glyphs and the sheets; spare to 0x60.
/// - ranges (12 bytes, by code, apart): u32 first and last code, u32 the first code's entry in the code glyphs;
/// - code glyphs: u32 each, a range's codes in order (NO_GLYPH: none);
/// - glyphs (12 bytes): u16 sheet, cell x and y (source pixels), then the widths as the default's;
/// - sheets: the records, the stride apart, from a 32-byte boundary.
///
/// A code finds its range by a binary search and its glyph in one read. Codes are 32-bit: any code point.
pub fn font_write(font: &FontModel) -> Result<Vec<u8>> {
    let cells = font.across as usize * font.down as usize;
    if cells == 0 || font.glyphs.len() != font.sheet_count as usize * cells || font.glyphs.len() >= NO_GLYPH as usize {
        bail!("a font of {} glyphs on {} sheets of {} x {} cells", font.glyphs.len(), font.sheet_count, font.across, font.down);
    }
    if font.sheets.len() != font.sheet_count as usize * font.sheet_stride as usize {
        bail!("a font's sheets are {} bytes, not {} of {}", font.sheets.len(), font.sheet_count, font.sheet_stride);
    }
    // Ranges: a code joins the range before it across at most RANGE_GAP codes without a glyph.
    let mut ranges: Vec<(u32, u32, u32)> = Vec::new();
    let mut entries: Vec<u32> = Vec::new();
    for &(code, glyph) in &font.codes {
        if glyph as usize >= font.glyphs.len() {
            bail!("code U+{code:04X}: glyph {glyph} past the font's {}", font.glyphs.len());
        }
        match ranges.last_mut() {
            Some(range) if code <= range.1 => bail!("the font's codes are not in order at U+{code:04X}"),
            Some(range) if code - range.1 <= RANGE_GAP + 1 => {
                entries.extend(std::iter::repeat_n(NO_GLYPH, (code - range.1 - 1) as usize));
                entries.push(glyph);
                range.1 = code;
            }
            _ => {
                ranges.push((code, code, entries.len() as u32));
                entries.push(glyph);
            }
        }
    }

    let mut out = vec![0u8; FONT_HEADER];
    out[0..4].copy_from_slice(b"NFNT");
    out[4..8].copy_from_slice(&FONT_VERSION.to_le_bytes());
    out[0xC] = font.font_type;
    out[0xD] = font.encoding;
    out[0xE] = font.field_range;
    let put16 = |out: &mut Vec<u8>, at: usize, v: u16| out[at..at + 2].copy_from_slice(&v.to_le_bytes());
    let put32 = |out: &mut Vec<u8>, at: usize, v: u32| out[at..at + 4].copy_from_slice(&v.to_le_bytes());
    let w = font.default_widths;
    for (k, v) in [
        font.linefeed as u16,
        font.height,
        font.width,
        font.ascent,
        font.cell_width,
        font.cell_height,
        font.baseline as u16,
        font.widest,
        w.left as u16,
        w.glyph,
        w.advance as u16,
        font.sheet_kind,
    ]
    .into_iter()
    .enumerate()
    {
        put16(&mut out, 0x10 + 2 * k, v);
    }
    put32(&mut out, 0x28, font.alternate);
    for (k, v) in [font.sheet_count, font.sheet_width, font.sheet_height, font.across, font.down].into_iter().enumerate() {
        put16(&mut out, 0x2C + 2 * k, v);
    }
    put32(&mut out, 0x38, font.sheet_stride);
    put32(&mut out, 0x3C, font.glyphs.len() as u32);
    put32(&mut out, 0x40, ranges.len() as u32);
    let ranges_at = out.len();
    for &(first, last, entry) in &ranges {
        for v in [first, last, entry] {
            out.extend_from_slice(&v.to_le_bytes());
        }
    }
    let entries_at = out.len();
    for &glyph in &entries {
        out.extend_from_slice(&glyph.to_le_bytes());
    }
    let glyphs_at = out.len();
    let (cell_width, cell_height, across) = (font.cell_width as usize, font.cell_height as usize, font.across as usize);
    for (index, widths) in font.glyphs.iter().enumerate() {
        let (sheet, cell) = (index / cells, index % cells);
        let x = (cell % across) * (cell_width + 1) + 1;
        let y = (cell / across) * (cell_height + 1) + 1;
        for v in [sheet, x, y] {
            out.extend_from_slice(&u16::try_from(v).context("a font's cell past 65535 pixels")?.to_le_bytes());
        }
        for v in [widths.left as u16, widths.glyph, widths.advance as u16] {
            out.extend_from_slice(&v.to_le_bytes());
        }
    }
    out.resize((out.len() + 31) & !31, 0);
    let sheets_at = out.len();
    out.extend_from_slice(&font.sheets);
    out.resize((out.len() + 31) & !31, 0);
    for (k, place) in [ranges_at, entries_at, glyphs_at, sheets_at].into_iter().enumerate() {
        put32(&mut out, 0x44 + 4 * k, place as u32);
    }
    let size = out.len() as u32;
    put32(&mut out, 8, size);
    Ok(out)
}

/// A font (BRFNT, after cook::formats::font made its sheets records) in the game's native layout (font_write). A code's
/// glyph is what the disc's code maps (CMAP, in their chain from FINF) gave it: the first map whose range holds the code
/// decides, as the console's lookup did. A glyph's widths are the first width table's (CWDH) holding it, else the font's
/// default. A glyph past the sheets reads as none.
pub fn font_native(bytes: &[u8]) -> Result<Vec<u8>> {
    font_write(&font_of_brfnt(bytes)?)
}

/// The disc's widths: i8 left, u8 glyph width, i8 char width.
fn disc_widths(w: &[u8]) -> GlyphWidths {
    GlyphWidths { left: i16::from(w[0] as i8), glyph: u16::from(w[1]), advance: i16::from(w[2] as i8) }
}

fn le16(bytes: &[u8], at: usize) -> Result<u16> {
    Ok(u16::from_le_bytes(bytes.get(at..at + 2).context("a field past the file's end")?.try_into().unwrap()))
}

fn le32(bytes: &[u8], at: usize) -> Result<u32> {
    Ok(u32::from_le_bytes(bytes.get(at..at + 4).context("a field past the file's end")?.try_into().unwrap()))
}

fn u16_at(bytes: &[u8], at: usize, le: bool) -> Result<u16> {
    if le { le16(bytes, at) } else { be16(bytes, at) }
}

fn u32_at(bytes: &[u8], at: usize, le: bool) -> Result<u32> {
    if le { le32(bytes, at) } else { be32(bytes, at) }
}

/// A BRFNT (or Switch LE TNFR, its sheets records) as the font it holds.
fn font_of_brfnt(bytes: &[u8]) -> Result<FontModel> {
    let le = bytes.len() >= 0x10 && &bytes[0..4] == b"TNFR";
    if bytes.len() < 0x10 || (!le && &bytes[0..4] != b"RFNT") {
        bail!("not a font");
    }
    let header = u16_at(bytes, 0xC, le)? as usize;
    let blocks = u16_at(bytes, 0xE, le)? as usize;
    let (mut finf, mut tglp) = (None, None);
    let mut at = header;
    for _ in 0..blocks {
        let mut kind: [u8; 4] = part(bytes, at, at + 4)?.try_into().unwrap();
        if le {
            kind.reverse();
        }
        let size = u32_at(bytes, at + 4, le)? as usize;
        if size < 8 || at + size > bytes.len() {
            bail!("block {} at {at:#x}: size {size:#x}", String::from_utf8_lossy(&kind));
        }
        match &kind {
            b"FINF" => finf = Some(at + 8),
            b"TGLP" => tglp = Some(at + 8),
            b"CWDH" | b"CMAP" | b"GLGR" => {}
            _ => bail!("unknown font block {}", String::from_utf8_lossy(&kind)),
        }
        at += size;
    }
    let f = finf.context("a font without FINF")?;
    let g = tglp.context("a font without TGLP")?;
    part(bytes, f, f + 0x18)?;
    part(bytes, g, g + 0x18)?;
    let sheet_size = u32_at(bytes, g + 4, le)? as usize;
    let sheet_count = u16_at(bytes, g + 8, le)?;
    let format = u16_at(bytes, g + 10, le)?;
    let across = u16_at(bytes, g + 12, le)?;
    let down = u16_at(bytes, g + 14, le)?;
    let image = u32_at(bytes, g + 20, le)? as usize;
    let cells = across as usize * down as usize;
    let glyph_count = sheet_count as usize * cells;
    if cells == 0 || glyph_count >= NO_GLYPH as usize {
        bail!("a font of {sheet_count} sheets of {across} x {down} cells");
    }
    // Widths: the first table holding a glyph decides.
    let default = disc_widths(part(bytes, f + 4, f + 7)?);
    let mut widths = vec![None::<GlyphWidths>; glyph_count];
    let mut next = u32_at(bytes, f + 0xC, le)? as usize;
    let mut walked = 0;
    while next != 0 {
        walked += 1;
        if walked > blocks {
            bail!("a font's width tables loop");
        }
        let (first, last) = (u16_at(bytes, next, le)? as usize, u16_at(bytes, next + 2, le)? as usize);
        for index in first..=last {
            let w = disc_widths(part(bytes, next + 8 + 3 * (index - first), next + 11 + 3 * (index - first))?);
            if let Some(slot) = widths.get_mut(index) {
                if slot.is_none() {
                    *slot = Some(w);
                }
            }
        }
        next = u32_at(bytes, next + 4, le)? as usize;
    }
    // Codes: the first map whose range holds a code decides it (`owner`: that map's place in the chain).
    const DISC_NONE: u16 = 0xFFFF;
    let mut owner = vec![u32::MAX; 0x10000];
    let mut glyph_of = vec![DISC_NONE; 0x10000];
    let mut next = u32_at(bytes, f + 0x10, le)? as usize;
    let mut map = 0u32;
    while next != 0 {
        if map as usize >= blocks {
            bail!("a font's code maps loop");
        }
        let (first, last, method) = (u16_at(bytes, next, le)?, u16_at(bytes, next + 2, le)?, u16_at(bytes, next + 4, le)?);
        let info = next + 0xC;
        if method > 2 {
            bail!("code map method {method}");
        }
        for code in first..=last {
            if owner[code as usize] != u32::MAX {
                continue;
            }
            owner[code as usize] = map;
            glyph_of[code as usize] = match method {
                0 => u16_at(bytes, info, le)?.wrapping_add(code - first),
                1 => u16_at(bytes, info + 2 * (code - first) as usize, le)?,
                _ => DISC_NONE, // a scan names its codes below
            };
        }
        if method == 2 {
            for k in 0..u16_at(bytes, info, le)? as usize {
                let (code, glyph) = (u16_at(bytes, info + 2 + 4 * k, le)?, u16_at(bytes, info + 4 + 4 * k, le)?);
                if owner[code as usize] == map && (first..=last).contains(&code) {
                    glyph_of[code as usize] = glyph;
                }
            }
        }
        next = u32_at(bytes, next + 8, le)? as usize;
        map += 1;
    }
    let codes = (0..0x10000u32)
        .filter_map(|code| {
            let glyph = glyph_of[code as usize];
            (glyph != DISC_NONE && (glyph as usize) < glyph_count).then_some((code, u32::from(glyph)))
        })
        .collect();
    let field = Format::from_code(format as u32).is_some_and(distance::is_field_format);
    Ok(FontModel {
        font_type: bytes[f],
        encoding: bytes[f + 7],
        field_range: if field { distance::RANGE as u8 } else { 0 },
        linefeed: i16::from(bytes[f + 1] as i8),
        height: u16::from(bytes[f + 0x14]),
        width: u16::from(bytes[f + 0x15]),
        ascent: u16::from(bytes[f + 0x16]),
        cell_width: u16::from(bytes[g]),
        cell_height: u16::from(bytes[g + 1]),
        baseline: i16::from(bytes[g + 2] as i8),
        widest: u16::from(bytes[g + 3]),
        default_widths: default,
        alternate: u32::from(u16_at(bytes, f + 2, le)?),
        sheet_kind: sheet_kind(format),
        sheet_width: u16_at(bytes, g + 16, le)?,
        sheet_height: u16_at(bytes, g + 18, le)?,
        across,
        down,
        sheet_count,
        sheet_stride: sheet_size as u32,
        sheets: bytes.get(image..image + sheet_count as usize * sheet_size).context("font sheets past the file's end")?.to_vec(),
        glyphs: widths.into_iter().map(|w| w.unwrap_or(default)).collect(),
        codes,
    })
}

/// The J3D animation types (file header bytes 4-8) the game loads (J3DAnmLoaderDataBase::load).
const ANM_TYPES: [&[u8; 4]; 12] =
    [b"bck1", b"bpk1", b"blk1", b"btk1", b"brk1", b"bxk1", b"bca1", b"bpa1", b"btp1", b"bva1", b"bla1", b"bxa1"];

/// Whether these bytes are a J3D animation as the disc has it.
pub fn is_animation_file(bytes: &[u8]) -> bool {
    bytes.len() >= 0x20 && &bytes[0..4] == b"J3D1" && ANM_TYPES.iter().any(|t| &bytes[4..8] == *t)
}

/// Whether these bytes are a J3D model or material table as the disc has it.
const MODEL_TYPES: [&[u8; 4]; 3] = [b"bmd3", b"bdl4", b"bmt3"];

pub fn is_model_file(bytes: &[u8]) -> bool {
    bytes.len() >= 0x20 && &bytes[0..4] == b"J3D2" && MODEL_TYPES.iter().any(|t| &bytes[4..8] == *t)
}

pub const BAS_MAGIC: &[u8; 4] = b"NBAS";
const BAS_SOUND: usize = 28;

/// A sound animation (BAS) as SoundAnimation reads it (NBAS, little-endian): "NBAS", the sound count (u32), then a
/// 28-byte record a sound: id, note-on and note-off times, base pitch, flags (u32 each), base volume, pitch delta,
/// play time, base pan, volume delta, repeat interval (bytes), 2 zero bytes. The disc's 0x20-byte sounds keep these at
/// the same offsets; its slot after the count (a control object's, 0 on disc) and each sound's bytes 0x1A-0x1F are
/// not read by the game and are left out.
pub fn bas(bytes: &[u8]) -> Result<Vec<u8>> {
    if bytes.starts_with(BAS_MAGIC) {
        return Ok(bytes.to_vec());
    }
    if bytes.len() < 8 {
        bail!("a sound animation shorter than its header");
    }
    let count = be16(bytes, 0)? as usize;
    if 8 + 0x20 * count > bytes.len() {
        bail!("{count} sounds past the sound animation's end");
    }
    let mut out = Vec::with_capacity(8 + BAS_SOUND * count);
    out.extend_from_slice(BAS_MAGIC);
    out.extend_from_slice(&(count as u32).to_le_bytes());
    for i in 0..count {
        let s = 8 + 0x20 * i;
        for o in [0, 4, 8, 0xC, 0x10] {
            out.extend_from_slice(&be32(bytes, s + o)?.to_le_bytes());
        }
        out.extend_from_slice(part(bytes, s + 0x14, s + 0x1A)?);
        out.extend_from_slice(&[0, 0]);
    }
    Ok(out)
}

/// A chord table (CIT, "CITS", the rhythm library's JaiChord.arc members) in host order: the size word, the chord and
/// scale counts, the chord and scale offset tables and each scale's up and down note offsets (all from the file's
/// start); the first word (0) and the note bytes stay.
pub fn cit(bytes: &[u8]) -> Result<Vec<u8>> {
    if bytes.len() < 16 || &bytes[4..8] != b"CITS" {
        bail!("not a chord table");
    }
    let mut out = bytes.to_vec();
    host32(bytes, &mut out, 8)?;
    let chords = host16(bytes, &mut out, 12)? as usize;
    let scales = host16(bytes, &mut out, 14)? as usize;
    for i in 0..chords {
        host32(bytes, &mut out, 16 + 4 * i)?;
    }
    let mut seen: HashSet<usize> = HashSet::new();
    for i in 0..scales {
        let scale = host32(bytes, &mut out, 16 + 4 * (chords + i))? as usize;
        if seen.insert(scale) {
            host32(bytes, &mut out, scale)?;
            host32(bytes, &mut out, scale + 4)?;
        }
    }
    Ok(out)
}

/// A disc table of named records (an ME table, the speaker's sound table): the count, the record and name table
/// offsets, then 8-byte records and a name offset per record. Cooked: the count, the record and name table offsets (12
/// bytes), the records as `record` writes them, the name offsets (4-aligned) and the names, each ending in 0.
fn named_records(bytes: &[u8], record: impl Fn(&[u8], usize) -> Result<Vec<u8>>) -> Result<Vec<u8>> {
    let count = be32(bytes, 0)? as usize;
    let records = be32(bytes, 4)? as usize;
    let names = be32(bytes, 8)? as usize;
    let mut body = Vec::new();
    for i in 0..count {
        body.extend_from_slice(&record(bytes, records + 8 * i)?);
    }
    let names_at = (12 + body.len() + 3) & !3;
    let mut strings = Vec::new();
    let mut offsets = Vec::with_capacity(count);
    for i in 0..count {
        let at = be32(bytes, names + 4 * i)? as usize;
        let end = bytes.get(at..).and_then(|s| s.iter().position(|&b| b == 0)).context("a name past the file's end")?;
        offsets.push((names_at + 4 * count + strings.len()) as u32);
        strings.extend_from_slice(&bytes[at..at + end + 1]);
    }
    let mut out = Vec::with_capacity(names_at + 4 * count + strings.len());
    for word in [count as u32, 12, names_at as u32] {
        out.extend_from_slice(&word.to_le_bytes());
    }
    out.extend_from_slice(&body);
    out.resize(names_at, 0);
    for offset in offsets {
        out.extend_from_slice(&offset.to_le_bytes());
    }
    out.extend_from_slice(&strings);
    Ok(out)
}

/// The rhythm library's files (AudioRes/Info JaiMe.arc, JaiRemixSeq.arc): a remix sequence (BRS) is all 32-bit words, in
/// host order; an ME table (BMT) is named records of 6 bytes: priority, chord volume, pan, dolby, the fade time (u16).
/// ME programs (BME) are cook::sound's.
pub fn rhythm(bytes: &[u8], extension: &str) -> Result<Vec<u8>> {
    match extension {
        "brs" => {
            if bytes.len() % 4 != 0 {
                bail!("a remix sequence of {} bytes (not whole words)", bytes.len());
            }
            let mut out = bytes.to_vec();
            for at in (0..bytes.len()).step_by(4) {
                host32(bytes, &mut out, at)?;
            }
            Ok(out)
        }
        "bmt" => named_records(bytes, |b, at| {
            let mut r = part(b, at, at + 4)?.to_vec();
            r.extend_from_slice(&be16(b, at + 4)?.to_le_bytes());
            Ok(r)
        }),
        _ => bail!("not a rhythm library file"),
    }
}

/// The Wii Remote speaker's files (AudioRes/SpkRes/SpkRes.arc). BCT (the sound table): named records of 8 bytes: the
/// wave id (u32, the disc's u16), the release time (u16), the volume (u8), 0. CSW (the waves), in host order: the size word, the wave count, the
/// offsets, and each wave's size, loop start, loop end and 16-bit samples up to the next wave.
pub fn speaker(bytes: &[u8], extension: &str) -> Result<Vec<u8>> {
    if extension == "bct" {
        return named_records(bytes, |b, at| {
            let mut r = u32::from(be16(b, at)?).to_le_bytes().to_vec();
            r.extend_from_slice(&be16(b, at + 4)?.to_le_bytes());
            r.extend_from_slice(&[byte(b, at + 3)?, 0]);
            Ok(r)
        });
    }
    let mut out = bytes.to_vec();
    match extension {
        "csw" => {
            host32(bytes, &mut out, 0)?;
            let count = host32(bytes, &mut out, 4)? as usize;
            let mut starts: Vec<usize> = Vec::with_capacity(count);
            for i in 0..count {
                starts.push(host32(bytes, &mut out, 8 + 4 * i)? as usize);
            }
            let mut sorted = starts.clone();
            sorted.sort_unstable();
            sorted.dedup();
            for (k, &at) in sorted.iter().enumerate() {
                let end = sorted.get(k + 1).copied().unwrap_or(bytes.len());
                if at + 12 > end {
                    bail!("a speaker wave at {at:#x} shorter than its header");
                }
                for o in [0, 4, 8] {
                    host32(bytes, &mut out, at + o)?;
                }
                let mut p = at + 12;
                while p + 2 <= end {
                    host16(bytes, &mut out, p)?;
                    p += 2;
                }
            }
        }
        _ => bail!("not a speaker file"),
    }
    Ok(out)
}

#[cfg(test)]
mod font_tests {
    use super::*;

    fn put16(v: &mut Vec<u8>, x: u16) {
        v.extend_from_slice(&x.to_be_bytes());
    }
    fn put32(v: &mut Vec<u8>, x: u32) {
        v.extend_from_slice(&x.to_be_bytes());
    }
    fn block(v: &mut Vec<u8>, kind: &[u8; 4], body: &[u8]) -> usize {
        let at = v.len();
        v.extend_from_slice(kind);
        put32(v, (8 + body.len()) as u32);
        v.extend_from_slice(body);
        at + 8
    }

    // A BRFNT of one RGB5A3 sheet (2 x 2 cells of 4 x 4) with two width tables and three code maps whose ranges
    // overlap: the first holding a code or glyph decides, as the console's chain walk did.
    fn sample() -> Vec<u8> {
        let mut v = b"RFNT\xFE\xFF\x01\x04".to_vec();
        put32(&mut v, 0); // size
        put16(&mut v, 0x10);
        put16(&mut v, 6);
        let finf = v.len() + 8;
        let tglp = finf + 0x18 + 8;
        let cwdh1 = tglp + 0x18 + 8;
        let cwdh2 = cwdh1 + 8 + 6 + 8;
        let cmap1 = cwdh2 + 8 + 3 + 8;
        let cmap2 = cmap1 + 0xC + 2 + 8;
        let cmap3 = cmap2 + 0xC + 4 + 8;
        let sheet = cmap3 + 0xC + 2 + 8 + 8 + 4;
        let mut f = vec![1, 20];
        f.extend_from_slice(&3u16.to_be_bytes()); // alternate glyph
        f.extend_from_slice(&[0, 4, 5, 1]); // default widths, encoding
        f.extend_from_slice(&(tglp as u32).to_be_bytes());
        f.extend_from_slice(&(cwdh1 as u32).to_be_bytes());
        f.extend_from_slice(&(cmap1 as u32).to_be_bytes());
        f.extend_from_slice(&[16, 15, 12, 0]);
        assert_eq!(block(&mut v, b"FINF", &f), finf);
        let mut g = vec![4, 4, 3, 5];
        g.extend_from_slice(&32u32.to_be_bytes());
        for x in [1u16, 5, 2, 2, 10, 10] {
            g.extend_from_slice(&x.to_be_bytes());
        }
        g.extend_from_slice(&(sheet as u32).to_be_bytes());
        assert_eq!(block(&mut v, b"TGLP", &g), tglp);
        // Glyphs 1-2 widths, then 2-2 (glyph 2 already decided by the first).
        let mut w1 = vec![0, 1, 0, 2];
        w1.extend_from_slice(&(cwdh2 as u32).to_be_bytes());
        w1.extend_from_slice(&[1, 2, 3, 4, 5, 6]);
        assert_eq!(block(&mut v, b"CWDH", &w1), cwdh1);
        let mut w2 = vec![0, 2, 0, 2, 0, 0, 0, 0];
        w2.extend_from_slice(&[9, 9, 9]);
        assert_eq!(block(&mut v, b"CWDH", &w2), cwdh2);
        // 'A'-'B' direct from glyph 1; 'B'-'C' table [3, 0]; 'A'-0x3042 scan {'C' -> 2, 0x3042 -> 0}.
        let mut m1 = vec![0, 0x41, 0, 0x42, 0, 0, 0, 0];
        m1.extend_from_slice(&(cmap2 as u32).to_be_bytes());
        m1.extend_from_slice(&1u16.to_be_bytes());
        assert_eq!(block(&mut v, b"CMAP", &m1), cmap1);
        let mut m2 = vec![0, 0x42, 0, 0x43, 0, 1, 0, 0];
        m2.extend_from_slice(&(cmap3 as u32).to_be_bytes());
        m2.extend_from_slice(&[0, 3, 0, 0]);
        assert_eq!(block(&mut v, b"CMAP", &m2), cmap2);
        let mut m3 = vec![0, 0x41, 0x30, 0x42, 0, 2, 0, 0, 0, 0, 0, 0];
        m3.extend_from_slice(&[0, 2, 0, 0x43, 0, 2, 0x30, 0x42, 0, 0]);
        assert_eq!(block(&mut v, b"CMAP", &m3), cmap3);
        block(&mut v, b"GLGR", &[0; 4]);
        v.resize(sheet, 0);
        v.extend((0..32u8).map(|i| i ^ 0x5A));
        let size = v.len() as u32;
        v[8..12].copy_from_slice(&size.to_be_bytes());
        v
    }

    fn le16(b: &[u8], at: usize) -> u16 {
        u16::from_le_bytes([b[at], b[at + 1]])
    }
    fn le32(b: &[u8], at: usize) -> usize {
        u32::from_le_bytes(b[at..at + 4].try_into().unwrap()) as usize
    }
    /// A code's glyph as the game finds it (ResFontBase::FindGlyphIndex): its range, then its entry.
    fn glyph_of(n: &[u8], code: u32) -> u32 {
        let (ranges, entries) = (le32(n, 0x44), le32(n, 0x48));
        for r in 0..le32(n, 0x40) {
            let at = ranges + 12 * r;
            let (first, last, entry) = (le32(n, at) as u32, le32(n, at + 4) as u32, le32(n, at + 8));
            if (first..=last).contains(&code) {
                return le32(n, entries + 4 * (entry + (code - first) as usize)) as u32;
            }
        }
        NO_GLYPH
    }

    #[test]
    fn codes_and_widths_decide_as_the_chain_did() {
        let n = font_native(&sample()).unwrap();
        assert_eq!(&n[0..4], b"NFNT");
        assert_eq!(le32(&n, 4), FONT_VERSION as usize);
        assert_eq!(le32(&n, 8), n.len());
        assert_eq!((n[0xC], n[0xD]), (1, 1), "font type, encoding");
        assert_eq!(n[0xE], 0, "a colour font has no distance range");
        // Line feed, height, width, ascent; the default widths; the alternate glyph.
        assert_eq!([le16(&n, 0x10), le16(&n, 0x12), le16(&n, 0x14), le16(&n, 0x16)], [20, 16, 15, 12]);
        assert_eq!([le16(&n, 0x20), le16(&n, 0x22), le16(&n, 0x24)], [0, 4, 5]);
        assert_eq!(le32(&n, 0x28), 3);
        assert_eq!(le32(&n, 0x3C), 4, "one sheet of 2 x 2 cells");
        // 'A' and 'B' from the direct map; 'C' from the table (the scan's 'C' comes later); 0x3042 from the scan.
        assert_eq!([glyph_of(&n, 0x41), glyph_of(&n, 0x42), glyph_of(&n, 0x43), glyph_of(&n, 0x3042)], [1, 2, 0, 0]);
        // In the scan's range but not in it, and outside every map.
        assert_eq!([glyph_of(&n, 0x44), glyph_of(&n, 0x20)], [NO_GLYPH, NO_GLYPH]);
        // 'A' to 'C' are one range, 0x3042 another.
        assert_eq!(le32(&n, 0x40), 2);
        // Glyph 3: sheet 0, cell (1, 1) -> (6, 6); default widths. Glyph 2: the first table's.
        let glyphs = le32(&n, 0x4C);
        assert_eq!(&n[glyphs + 36..glyphs + 48], &[0, 0, 6, 0, 6, 0, 0, 0, 4, 0, 5, 0]);
        assert_eq!(&n[glyphs + 24..glyphs + 36], &[0, 0, 1, 0, 6, 0, 4, 0, 5, 0, 6, 0]);
        // The sheet, from a 32-byte boundary.
        let sheets = le32(&n, 0x50);
        assert_eq!(sheets % 32, 0);
        assert_eq!(n[sheets..sheets + 32], (0..32u8).map(|i| i ^ 0x5A).collect::<Vec<_>>()[..]);
    }

    #[test]
    fn codes_past_u_ffff_and_wide_widths_keep_their_values() {
        let w = |left, glyph, advance| GlyphWidths { left, glyph, advance };
        let font = FontModel {
            linefeed: 300,
            height: 260,
            ascent: 200,
            cell_width: 280,
            cell_height: 270,
            baseline: 210,
            widest: 290,
            across: 1,
            down: 1,
            sheet_count: 3,
            sheet_stride: 32,
            sheets: vec![7; 96],
            glyphs: vec![w(-200, 280, 250), w(0, 0, 0), w(3, 4, 5)],
            codes: vec![(0x41, 2), (0x44, 1), (0x1F600, 0), (0x10FFFF, 1)],
            ..FontModel::default()
        };
        let n = font_write(&font).unwrap();
        assert_eq!([le16(&n, 0x10), le16(&n, 0x12), le16(&n, 0x18), le16(&n, 0x1A), le16(&n, 0x1C), le16(&n, 0x1E)], [300, 260, 280, 270, 210, 290]);
        assert_eq!([glyph_of(&n, 0x41), glyph_of(&n, 0x44), glyph_of(&n, 0x1F600), glyph_of(&n, 0x10FFFF)], [2, 1, 0, 1]);
        // Two codes without a glyph inside the first range; past it and between ranges, none.
        assert_eq!([glyph_of(&n, 0x42), glyph_of(&n, 0x45), glyph_of(&n, 0x1F5FF), glyph_of(&n, 0x1F601)], [NO_GLYPH; 4]);
        assert_eq!(le32(&n, 0x40), 3);
        let glyphs = le32(&n, 0x4C);
        assert_eq!(&n[glyphs..glyphs + 12], &[0, 0, 1, 0, 1, 0, 0x38, 0xFF, 24, 1, 250, 0]);
        // Codes out of order, a glyph past the font and sheets of another size are refused.
        assert!(font_write(&FontModel { codes: vec![(0x42, 0), (0x41, 0)], ..font.clone() }).is_err());
        assert!(font_write(&FontModel { codes: vec![(0x42, 3)], ..font.clone() }).is_err());
        assert!(font_write(&FontModel { sheets: vec![0; 64], ..font }).is_err());
    }

    #[test]
    fn switch_tnfr_font_cooks_to_nfnt() {
        let mut v = b"TNFR\xFF\xFE\x04\x01".to_vec();
        v.extend_from_slice(&0u32.to_le_bytes());
        v.extend_from_slice(&0x10u16.to_le_bytes());
        v.extend_from_slice(&4u16.to_le_bytes());
        let finf = v.len() + 8;
        let tglp = finf + 0x18 + 8;
        let cwdh = tglp + 0x18 + 8;
        let cmap = cwdh + 8 + 6 + 8;
        let sheet = cmap + 0xC + 2 + 8;
        let blk = |v: &mut Vec<u8>, tag: &[u8; 4], body: &[u8]| {
            v.extend_from_slice(tag);
            v.extend_from_slice(&((8 + body.len()) as u32).to_le_bytes());
            v.extend_from_slice(body);
        };
        let mut f = vec![1, 20];
        f.extend_from_slice(&1u16.to_le_bytes());
        f.extend_from_slice(&[0, 4, 5, 1]);
        f.extend_from_slice(&(tglp as u32).to_le_bytes());
        f.extend_from_slice(&(cwdh as u32).to_le_bytes());
        f.extend_from_slice(&(cmap as u32).to_le_bytes());
        f.extend_from_slice(&[16, 15, 12, 0]);
        blk(&mut v, b"FNIF", &f);
        let mut g = vec![4, 4, 3, 5];
        g.extend_from_slice(&32u32.to_le_bytes());
        for x in [1u16, 5, 2, 2, 10, 10] {
            g.extend_from_slice(&x.to_le_bytes());
        }
        g.extend_from_slice(&(sheet as u32).to_le_bytes());
        blk(&mut v, b"PLGT", &g);
        let mut w = vec![0, 0, 1, 0, 0, 0, 0, 0];
        w[2..4].copy_from_slice(&1u16.to_le_bytes());
        w.extend_from_slice(&[1, 2, 3, 4, 5, 6]);
        blk(&mut v, b"HDWC", &w);
        let mut m = Vec::new();
        for x in [0x41u16, 0x42, 0, 0] {
            m.extend_from_slice(&x.to_le_bytes());
        }
        m.extend_from_slice(&0u32.to_le_bytes());
        m.extend_from_slice(&0u16.to_le_bytes());
        blk(&mut v, b"PAMC", &m);
        v.resize(sheet, 0);
        v.extend((0..32u8).map(|i| i ^ 0x33));
        let len = v.len() as u32;
        v[8..12].copy_from_slice(&len.to_le_bytes());
        let n = font_native(&v).unwrap();
        assert_eq!(&n[0..4], b"NFNT");
        assert_eq!([glyph_of(&n, 0x41), glyph_of(&n, 0x42), glyph_of(&n, 0x43)], [0, 1, NO_GLYPH]);
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    /// A disc table of two named records (8 bytes each) with the names after the name offsets.
    fn table(records: [[u8; 8]; 2]) -> Vec<u8> {
        let mut out = Vec::new();
        for word in [2u32, 0x10, 0x20, 0] {
            out.extend_from_slice(&word.to_be_bytes());
        }
        for r in records {
            out.extend_from_slice(&r);
        }
        for word in [0x28u32, 0x2B] {
            out.extend_from_slice(&word.to_be_bytes());
        }
        out.extend_from_slice(b"ab\0cde\0");
        out
    }

    #[test]
    fn me_and_speaker_tables_cook_to_packed_records() {
        let me = rhythm(&table([[1, 2, 3, 4, 0x01, 0x02, 9, 9], [5, 6, 7, 8, 0, 3, 9, 9]]), "bmt").unwrap();
        assert_eq!(&me[0..12], &[2, 0, 0, 0, 12, 0, 0, 0, 24, 0, 0, 0]);
        assert_eq!(&me[12..24], &[1, 2, 3, 4, 0x02, 0x01, 5, 6, 7, 8, 3, 0]);
        assert_eq!(&me[24..32], &[32, 0, 0, 0, 35, 0, 0, 0]);
        assert_eq!(&me[32..], b"ab\0cde\0");
        let spk = speaker(&table([[0, 7, 9, 100, 0, 40, 9, 9], [1, 0, 9, 50, 0, 80, 9, 9]]), "bct").unwrap();
        assert_eq!(&spk[0..12], &[2, 0, 0, 0, 12, 0, 0, 0, 28, 0, 0, 0]);
        assert_eq!(&spk[12..28], &[7, 0, 0, 0, 40, 0, 100, 0, 0, 1, 0, 0, 80, 0, 50, 0]);
        assert_eq!(&spk[36..], b"ab\0cde\0");
    }

    #[test]
    fn sound_animations_cook_to_native_records() {
        let mut disc = vec![0, 2, 0, 0, 0, 0, 0, 0];
        for k in 0..2u8 {
            for word in [0x1000u32 + k as u32, 0x3F80_0000, 0x4000_0000, 0x4040_0000, 0x81] {
                disc.extend_from_slice(&word.to_be_bytes());
            }
            disc.extend_from_slice(&[10 + k, 0xFE, 3, 64, 0xFF, 5, 0x77, 0, 0xAA, 0xBB, 0xCC, 0xDD]);
        }
        let out = bas(&disc).unwrap();
        assert_eq!(out.len(), 8 + 2 * BAS_SOUND);
        assert_eq!(&out[0..8], b"NBAS\x02\0\0\0");
        let s = &out[8 + BAS_SOUND..];
        assert_eq!(&s[0..4], &0x1001u32.to_le_bytes());
        assert_eq!(&s[4..8], &1.0f32.to_le_bytes());
        assert_eq!(&s[12..16], &3.0f32.to_le_bytes());
        assert_eq!(&s[16..20], &0x81u32.to_le_bytes());
        assert_eq!(&s[20..], &[11, 0xFE, 3, 64, 0xFF, 5, 0, 0]);
        assert_eq!(bas(&out).unwrap(), out);
        assert!(bas(&disc[..8 + 0x20]).is_err());
    }

    /// A particle file of one resource holding one BSP1 block of `size` bytes, its primary colour's key table at `prm`
    /// with `keys` keys switched on.
    fn one_base_shape(size: usize, prm: u16, keys: u8) -> Vec<u8> {
        let mut out = b"JPAC2-10".to_vec();
        out.extend_from_slice(&1u16.to_be_bytes()); // resources
        out.extend_from_slice(&0u16.to_be_bytes()); // textures
        out.extend_from_slice(&0u32.to_be_bytes()); // texture offset
        out.extend_from_slice(&[0, 0, 0, 1, 0, 0, 0, 0]); // user index, one block
        let at = out.len();
        out.resize(at + size, 0);
        out[at..at + 4].copy_from_slice(b"BSP1");
        out[at + 4..at + 8].copy_from_slice(&(size as u32).to_be_bytes());
        if size >= 0x24 {
            out[at + 0xC..at + 0xE].copy_from_slice(&prm.to_be_bytes());
            out[at + 0x21] = 0x02;
            out[at + 0x22] = keys;
        }
        out
    }

    #[test]
    fn a_base_shape_reads_nothing_outside_its_block() {
        // P-310: the flag bytes at 0x21 to 0x23 were read with only 8 bytes checked, and the colour-key tables at offsets
        // the block names were turned without a check against the block.
        let short = jpc_host(&one_base_shape(0x20, 0, 0)).unwrap_err().to_string();
        assert!(short.contains("BSP1 block at 0x18: its fields ends at 0x26"), "{short}");
        let past = jpc_host(&one_base_shape(0x40, 0x30, 5)).unwrap_err().to_string();
        assert!(past.contains("its primary colour's key table ends at 0x4e, past the block's 0x40 bytes"), "{past}");
        // The same table whole inside the block is read.
        assert!(jpc_host(&one_base_shape(0x40, 0x30, 2)).is_ok());
    }
}
