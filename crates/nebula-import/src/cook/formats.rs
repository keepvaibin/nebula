//! The disc's texture containers, each rewritten with its images as texture records: a texture header (ResTIMG,
//! TPL image header, font sheet description) keeps its fields, its image offset names the record, and a
//! colour-indexed image becomes RGBA8 without a palette (the record holds the palette's colours).
//!
//! - BTI: one ResTIMG, then its data.
//! - BMD/BDL: the TEX1 block (ResTIMG array, names, data); the model's other blocks are kept.
//! - JPC (particles): each texture block (0x20 bytes, then a ResTIMG and its data).
//! - TPL (layouts): rewritten whole as the game's layout texture file, each image's texture info then its record (tpl).
//! - BRFNT (fonts): the TGLP block's sheets; the records follow the file's last block. Intensity sheets become
//!   distance fields (cook::distance) at `distance::SCALE` times their size; colour sheets stay images.

use super::distance;
use super::texture::{self, Format, Image, PaletteFormat};
use super::Stats;
use anyhow::{bail, Context, Result};
use std::collections::HashMap;

fn be32(bytes: &[u8], at: usize) -> Result<u32> {
    Ok(u32::from_be_bytes(bytes.get(at..at + 4).context("a field past the file's end")?.try_into().unwrap()))
}

fn be16(bytes: &[u8], at: usize) -> Result<u16> {
    Ok(u16::from_be_bytes(bytes.get(at..at + 2).context("a field past the file's end")?.try_into().unwrap()))
}

fn le32(bytes: &[u8], at: usize) -> Result<u32> {
    Ok(u32::from_le_bytes(bytes.get(at..at + 4).context("a field past the file's end")?.try_into().unwrap()))
}

fn le16(bytes: &[u8], at: usize) -> Result<u16> {
    Ok(u16::from_le_bytes(bytes.get(at..at + 2).context("a field past the file's end")?.try_into().unwrap()))
}

fn put32(bytes: &mut [u8], at: usize, value: u32) {
    bytes[at..at + 4].copy_from_slice(&value.to_be_bytes());
}

fn put16(bytes: &mut [u8], at: usize, value: u16) {
    bytes[at..at + 2].copy_from_slice(&value.to_be_bytes());
}

fn pad32(bytes: &mut Vec<u8>) {
    bytes.resize((bytes.len() + 31) & !31, 0);
}

const RES_TIMG: usize = 0x20;
const RGBA8: u8 = 0x6;

/// One texture's image as a record, for a ResTIMG at `header` in `bytes` (offsets from the header).
pub fn timg_record(bytes: &[u8], header: usize, stats: &mut Stats) -> Result<Vec<u8>> {
    let image = timg_image(bytes, header)?;
    stats.note(&image);
    texture::cook(&image)
}

/// The palette hash of the ResTIMG at `header` (texture::source_palette_hash), for its record's name.
pub fn timg_palette_hash(bytes: &[u8], header: usize) -> Result<u64> {
    Ok(texture::source_palette_hash(&timg_image(bytes, header)?))
}

/// What a surface's signature knows the ResTIMG at `header` by (texture::surface_hash), with its record.
pub fn timg_surface_hash(bytes: &[u8], header: usize, record: &[u8]) -> Result<u64> {
    texture::surface_hash(&timg_image(bytes, header)?, record)
}

fn timg_image(bytes: &[u8], header: usize) -> Result<Image<'_>> {
    let h = bytes.get(header..header + RES_TIMG).context("a texture's header past the file's end")?;
    let code = h[0];
    let format = Format::from_code(code as u32).with_context(|| format!("texture format {code:#x}"))?;
    let width = be16(h, 2)? as u32;
    let height = be16(h, 4)? as u32;
    let palette_format = h[9];
    let palette_entries = be16(h, 0x0A)? as usize;
    let palette_offset = be32(h, 0x0C)? as i32 as isize;
    let levels = h[0x18].max(1) as u32;
    let image_offset = be32(h, 0x1C)? as i32 as isize;
    let image_at = (header as isize + if image_offset != 0 { image_offset } else { RES_TIMG as isize }) as usize;
    let data = bytes.get(image_at..).context("a texture's image past the file's end")?;
    let palette = if format.indexed() {
        let at = (header as isize + palette_offset) as usize;
        let entries = bytes.get(at..).and_then(|b| b.get(..palette_entries * 2)).context("a palette past the file's end")?;
        let palette_format = PaletteFormat::from_code(palette_format as u32).context("a palette format")?;
        Some((entries, palette_format))
    } else {
        None
    };
    Ok(Image { format, width, height, levels, data, palette })
}

/// Rewrites the ResTIMG at `header` (in `out`) for its record at `record_at` (offsets from the header).
fn point_timg(out: &mut [u8], header: usize, record_at: usize) {
    if Format::from_code(out[header] as u32).is_some_and(Format::indexed) {
        out[header] = RGBA8;
        out[header + 8] = 0; // no palette
        out[header + 9] = 0;
        put16(out, header + 0x0A, 0);
        put32(out, header + 0x0C, 0);
    }
    put32(out, header + 0x1C, (record_at - header) as u32);
}

/// A BTI file: its ResTIMG, then the record, named `name` (its file's stem).
pub fn bti(bytes: &[u8], name: &str, stats: &mut Stats) -> Result<Vec<u8>> {
    if bytes.starts_with(b"NBTI") {
        super::native_data::verify_nbti(bytes)?;
        return Ok(bytes.to_vec());
    }
    if bytes.len() < RES_TIMG {
        bail!("a texture file shorter than its header");
    }
    let mut record = timg_record(bytes, 0, stats)?;
    if texture::is_swapped_normal_map(name) {
        texture::swap_normal_map(&mut record);
    }
    texture::name_record(&mut record, name, timg_palette_hash(bytes, 0)?);
    let mut out = bytes[..RES_TIMG].to_vec();
    point_timg(&mut out, 0, RES_TIMG);
    out.extend_from_slice(&record);
    Ok(out)
}

/// A ResTIMG array's records (images shared by several headers cooked once), appended to `out` from its length; the
/// headers in `out` at `headers[i]` point at them.
fn timg_array(source: &[u8], source_headers: &[usize], out: &mut Vec<u8>, headers: &[usize], stats: &mut Stats) -> Result<()> {
    let mut cooked: HashMap<Vec<u8>, usize> = HashMap::new();
    let mut records = Vec::with_capacity(source_headers.len());
    for &h in source_headers {
        // Two headers name one image when their image, palette and the fields that shape them agree.
        let mut key = source[h..h + 0x10].to_vec();
        key.extend_from_slice(&(h as i64 + be32(source, h + 0x0C)? as i32 as i64).to_le_bytes());
        key.extend_from_slice(&(h as i64 + be32(source, h + 0x1C)? as i32 as i64).to_le_bytes());
        key.push(source[h + 0x18]);
        let at = match cooked.get(&key) {
            Some(&at) => at,
            None => {
                let record = timg_record(source, h, stats)?;
                pad32(out);
                let at = out.len();
                out.extend_from_slice(&record);
                cooked.insert(key, at);
                at
            }
        };
        records.push(at);
    }
    for (&h, at) in headers.iter().zip(records) {
        point_timg(out, h, at);
    }
    pad32(out);
    Ok(())
}

/// Where the block after the one at `at` lies. A block that gives itself less than its name and size take would be read
/// again and again for as many blocks as the file says it has; only the last one's size is never used.
fn next_block(at: usize, size: usize, more: bool) -> Result<usize> {
    if more && size < 8 {
        bail!("a block at {at:#x} of {size} bytes, less than its name and size take");
    }
    Ok(at + size)
}

/// A BMD or BDL model: the blocks before TEX1 as they are, TEX1 rebuilt (header, ResTIMG array, names, records),
/// the blocks after it.
pub fn j3d_model(bytes: &[u8], stats: &mut Stats) -> Result<Vec<u8>> {
    let blocks = be32(bytes, 0x0C)? as usize;
    let mut at = 0x20usize;
    let mut out = bytes.get(..0x20).context("a model file shorter than its header")?.to_vec();
    for n in 0..blocks {
        let magic = bytes.get(at..at + 4).context("a model block past the file's end")?;
        let size = be32(bytes, at + 4)? as usize;
        let block = bytes.get(at..at + size).context("a model block past the file's end")?;
        if magic == b"TEX1" {
            let count = be16(block, 8)? as usize;
            let headers_at = be32(block, 0x0C)? as usize;
            let names_at = be32(block, 0x10)? as usize;
            // The names: a string table (count, entries, strings) whose size is its last string's end.
            let names_end = if names_at != 0 && count != 0 {
                let entries = be16(block, names_at)? as usize;
                let mut end = names_at + 4 + entries * 4;
                for e in 0..entries {
                    let s = names_at + be16(block, names_at + 4 + e * 4 + 2)? as usize;
                    let len = block.get(s..).and_then(|b| b.iter().position(|b| *b == 0)).context("a texture name without its end")?;
                    end = end.max(s + len + 1);
                }
                end
            } else {
                names_at
            };
            let start = out.len();
            let mut tex1 = block.get(..0x20).context("a TEX1 block shorter than its header")?.to_vec();
            put32(&mut tex1, 0x0C, 0x20);
            tex1.extend_from_slice(block.get(headers_at..headers_at + count * RES_TIMG).context("TEX1 headers")?);
            let new_names = tex1.len();
            if names_at != 0 {
                tex1.extend_from_slice(block.get(names_at..names_end).context("TEX1 names")?);
                put32(&mut tex1, 0x10, new_names as u32);
            }
            let source_headers: Vec<usize> = (0..count).map(|i| headers_at + i * RES_TIMG).collect();
            let headers: Vec<usize> = (0..count).map(|i| 0x20 + i * RES_TIMG).collect();
            timg_array(block, &source_headers, &mut tex1, &headers, stats)?;
            let size = tex1.len() as u32;
            put32(&mut tex1, 4, size);
            debug_assert_eq!(start, out.len());
            out.extend_from_slice(&tex1);
        } else {
            out.extend_from_slice(block);
        }
        at = next_block(at, size, n + 1 < blocks)?;
    }
    let size = out.len() as u32;
    put32(&mut out, 0x08, size);
    Ok(out)
}

/// A JPC particle resource file: everything before its texture blocks, then each texture block rebuilt.
pub fn jpc(bytes: &[u8], stats: &mut Stats) -> Result<Vec<u8>> {
    let count = be16(bytes, 0x0A)? as usize;
    let mut at = be32(bytes, 0x0C)? as usize;
    // The header (to 0x10) is copied with what follows it and its texture offset rewritten in the copy.
    if at < 0x10 {
        bail!("JPC textures at {at:#x}, inside the file's header");
    }
    let mut out = bytes.get(..at).context("JPC textures past the file's end")?.to_vec();
    pad32(&mut out);
    let textures_at = out.len() as u32;
    put32(&mut out, 0x0C, textures_at);
    for n in 0..count {
        let size = be32(bytes, at + 4)? as usize;
        let block = bytes.get(at..at + size).context("a JPC texture past the file's end")?;
        if size < 0x20 + RES_TIMG {
            bail!("JPC texture {n} at {at:#x}: its block of {size:#x} bytes is shorter than its header ({:#x})", 0x20 + RES_TIMG);
        }
        let start = out.len();
        out.extend_from_slice(&block[..0x20 + RES_TIMG]);
        timg_array(block, &[0x20], &mut out, &[start + 0x20], stats)?;
        let new_size = (out.len() - start) as u32;
        put32(&mut out, start + 4, new_size);
        at += size;
    }
    Ok(out)
}

/// The palette hash of each texture of a disc particle file (timg_palette_hash), in its order.
pub fn jpc_palettes(bytes: &[u8]) -> Result<Vec<u64>> {
    let count = be16(bytes, 0x0A)? as usize;
    let mut at = be32(bytes, 0x0C)? as usize;
    let mut out = Vec::with_capacity(count);
    for _ in 0..count {
        let size = be32(bytes, at + 4)? as usize;
        let block = bytes.get(at..at + size).context("a JPC texture past the file's end")?;
        out.push(timg_palette_hash(block, 0x20)?);
        at += size;
    }
    Ok(out)
}

const TPL_IMAGE: usize = 0x24;
/// The cooked layout texture file ("NTPL", TexMap.hpp): a header, then each image's NebulaTextureInfo
/// (nebula_cooked_texture.h) in the source's order, then each image's record, 32-byte aligned; host order.
pub const TPL_MAGIC: &[u8; 4] = b"NTPL";
pub const TPL_VERSION: u32 = 1;
pub const TPL_HEADER: usize = 16;
const TEXTURE_INFO: usize = 64;
const TEXTURE_INFO_MAGIC: u32 = 0x4954_424E; // NBTI

/// A TPL as the game's layout texture file: header (magic, version, image count, reserved), then per image its texture
/// info (size, levels, LOD range and bias as floats, format, wrap and filter codes as the source's image header gives
/// them; `image_at` from the info to its record), then the records. Its images are named `name` (its file's stem), or
/// `<name>/<i>` when it holds several. Every offset the source holds is checked.
pub fn tpl(bytes: &[u8], name: &str, stats: &mut Stats) -> Result<Vec<u8>> {
    let magic = be32(bytes, 0)?;
    let le = if magic == 2_142_000 {
        false
    } else if magic == 2_142_000u32.swap_bytes() {
        true
    } else {
        bail!("not a texture palette file");
    };
    let r32 = |b: &[u8], at: usize| if le { le32(b, at) } else { be32(b, at) };
    let r16 = |b: &[u8], at: usize| if le { le16(b, at) } else { be16(b, at) };
    let count = r32(bytes, 4)? as usize;
    let table = r32(bytes, 8)? as usize;
    if count == 0 || count > 1024 {
        bail!("a texture palette file of {count} images");
    }
    let mut out = vec![0u8; TPL_HEADER + count * TEXTURE_INFO];
    out[0..4].copy_from_slice(TPL_MAGIC);
    out[4..8].copy_from_slice(&TPL_VERSION.to_le_bytes());
    out[8..12].copy_from_slice(&(count as u32).to_le_bytes());
    pad32(&mut out);
    for i in 0..count {
        let header = r32(bytes, table + i * 8)? as usize;
        let palette_header = r32(bytes, table + i * 8 + 4)? as usize;
        let h = bytes.get(header..header + TPL_IMAGE).context("a TPL image header past the file's end")?;
        let height = r16(h, 0)? as u32;
        let width = r16(h, 2)? as u32;
        let code = r32(h, 4)?;
        let format = Format::from_code(code).with_context(|| format!("texture format {code:#x}"))?;
        let data_at = r32(h, 8)? as usize;
        let levels = u32::from(h[34]) + 1;
        if width == 0 || height == 0 {
            bail!("a TPL image of {width} x {height}");
        }
        let swapped_palette: Vec<u8>;
        let palette = if format.indexed() {
            if palette_header == 0 {
                bail!("a colour-indexed TPL image without a palette");
            }
            let entries = r16(bytes, palette_header)? as usize;
            let palette_format = PaletteFormat::from_code(r32(bytes, palette_header + 4)?).context("a palette format")?;
            let at = r32(bytes, palette_header + 8)? as usize;
            let pal_end = at.checked_add(entries * 2).context("a TPL palette")?;
            let raw = bytes.get(at..pal_end).context("a TPL palette")?;
            if le {
                let mut pal = raw.to_vec();
                for word in pal.chunks_exact_mut(2) {
                    word.swap(0, 1);
                }
                swapped_palette = pal;
                Some((swapped_palette.as_slice(), palette_format))
            } else {
                Some((raw, palette_format))
            }
        } else {
            None
        };
        let raw_data = bytes.get(data_at..).context("a TPL image past the file's end")?;
        let swapped_data: Vec<u8>;
        let data = if le && matches!(format, Format::Ia8 | Format::Rgb565 | Format::Rgb5a3 | Format::C14x2) {
            let mut need = 0usize;
            for l in 0..levels {
                let lw = width.checked_shr(l).unwrap_or(0).max(1);
                let lh = height.checked_shr(l).unwrap_or(0).max(1);
                need = need.saturating_add(format.level_bytes(lw, lh));
            }
            let mut buf = raw_data[..need.min(raw_data.len())].to_vec();
            for word in buf.chunks_exact_mut(2) {
                word.swap(0, 1);
            }
            swapped_data = buf;
            swapped_data.as_slice()
        } else {
            raw_data
        };
        let image = Image { format, width, height, levels, data, palette };
        stats.note(&image);
        let mut record = texture::cook(&image)?;
        let image_name = if count == 1 { name.to_string() } else { format!("{name}/{i}") };
        texture::name_record(&mut record, &image_name, texture::source_palette_hash(&image));
        let info = TPL_HEADER + i * TEXTURE_INFO;
        let record_at = out.len();
        let mut words = Vec::with_capacity(TEXTURE_INFO);
        for w in [TEXTURE_INFO_MAGIC, 1, width, height, levels, (record_at - info) as u32] {
            words.extend_from_slice(&w.to_le_bytes());
        }
        // LOD range and bias: the source's levels as floats, its bias a float already.
        for v in [f32::from(h[33]), f32::from(h[34]), f32::from_bits(r32(h, 0x1C)?)] {
            words.extend_from_slice(&v.to_le_bytes());
        }
        let shown = if format.indexed() { RGBA8 } else { code as u8 };
        words.extend_from_slice(&[shown, 0, r32(h, 0x0C)? as u8, r32(h, 0x10)? as u8, u8::from(levels > 1), 1, r32(h, 0x14)? as u8, r32(h, 0x18)? as u8]);
        words.resize(TEXTURE_INFO, 0);
        out[info..info + TEXTURE_INFO].copy_from_slice(&words);
        out.extend_from_slice(&record);
        pad32(&mut out);
    }
    Ok(out)
}

/// A font's sheets (one format and size, `cells` on each) as records one after another: distance fields when the format
/// is one (cook::distance), else images named `<name>/<sheet>`, every record taking the widest layout among them. The
/// records and their stride: a sheet is found by its index times one size.
pub fn font_sheets(images: &[Image], cells: distance::Cells, name: &str, stats: &mut Stats) -> Result<(Vec<u8>, usize)> {
    let mut out = Vec::new();
    let mut stride = 0;
    let Some(first) = images.first() else { return Ok((out, stride)) };
    let (format, width, height) = (first.format, first.width, first.height);
    if distance::is_field_format(format) {
        let two = distance::two_fields(format);
        let decoded: Vec<Vec<[u8; 4]>> = images.iter().map(texture::texels).collect::<Result<_>>()?;
        for image in images {
            stats.note(image);
        }
        // Sheets are independent. In a cook of many files this runs on the file's own worker.
        let fields = super::workers::map(&decoded, |texels| distance::sheet(texels, width, height, cells, two));
        for field in fields {
            let mut record = texture::field_record(width * distance::SCALE, height * distance::SCALE, two, field)?;
            record.resize((record.len() + 31) & !31, 0);
            stride = record.len();
            out.extend_from_slice(&record);
        }
        return Ok((out, stride));
    }
    let mut wide = 1u8; // L8
    for image in images {
        let l = texture::sheet_layout(image)?;
        if l == 0 || (l == 2 && wide == 1) {
            wide = l;
        }
    }
    for (s, image) in images.iter().enumerate() {
        stats.note(image);
        let mut record = texture::cook_sheet(image, wide)?;
        texture::name_record(&mut record, &format!("{name}/{s}"), 0);
        record.resize((record.len() + 31) & !31, 0);
        stride = record.len();
        out.extend_from_slice(&record);
    }
    Ok((out, stride))
}

/// What a player can do about a font that does not hold what it says.
const DAMAGED_FONT: &str = "The font is damaged, or a translation or a mod changed it. If it is from a disc image, make the \
                            image again from your disc";

/// The sheets of the font whose TGLP fields are at `g`, each with its picture's bytes; `like` is their format and size. A
/// sheet's place is its index times the header's sheet size, and its picture is whole tiles of width x height: what the
/// size has beyond that is padding no reader looks at, so the last sheet of a file that a tool wrote again may end without
/// it. Sheets missing at the end that no character lies on are left off, as the game never reads one. A missing sheet
/// with characters on it is refused: the font is damaged.
fn sheet_images<'a>(bytes: &'a [u8], g: usize, like: Image, name: &str) -> Result<Vec<Image<'a>>> {
    let sheet_size = be32(bytes, g + 4)? as usize;
    let sheets = be16(bytes, g + 8)? as usize;
    let image_at = be32(bytes, g + 20)? as usize;
    let Image { format, width, height, .. } = like;
    // A texel takes four bits at least: a picture larger than the file is nowhere in it, whatever its format.
    let fits = u64::from(width) * u64::from(height) / 2 <= bytes.len() as u64;
    let picture = if fits { format.level_bytes(width, height) } else { usize::MAX };
    if sheets > 1 && sheet_size < picture {
        bail!("its header gives a sheet {sheet_size} bytes, less than one of {width}x{height} takes. {DAMAGED_FONT}");
    }
    let images: Vec<Image> = (0..sheets as u64)
        .map_while(|s| {
            let start = usize::try_from(image_at as u64 + s * sheet_size as u64).ok()?;
            let data = bytes.get(start..start.checked_add(picture)?)?;
            Some(Image { format, width, height, levels: 1, data, palette: None })
        })
        .collect();
    if images.len() < sheets {
        let cells = be16(bytes, g + 12)? as usize * be16(bytes, g + 14)? as usize;
        let lost = characters_on(bytes, images.len() * cells..sheets * cells).context(DAMAGED_FONT)?;
        let there = format!(
            "its header names {sheets} sheets of {sheet_size} bytes from {image_at:#x}, and the file of {} bytes holds {} of them",
            bytes.len(),
            images.len()
        );
        if lost != 0 || images.is_empty() {
            bail!("{there}: {lost} characters have no picture. {DAMAGED_FONT}");
        }
        println!("NOTE the font {name}: {there}. No character is on the others: they are left off");
    }
    Ok(images)
}

/// How many characters of a font its code maps (CMAP) give a glyph in `glyphs`; the one drawn for a character the font
/// lacks (FINF) counts too.
fn characters_on(bytes: &[u8], glyphs: std::ops::Range<usize>) -> Result<usize> {
    let blocks = be16(bytes, 0x0E)? as usize;
    let mut at = be16(bytes, 0x0C)? as usize;
    let mut count = 0;
    let mut see = |glyph: u16| count += usize::from(glyph != 0xFFFF && glyphs.contains(&usize::from(glyph)));
    for n in 0..blocks {
        let kind = bytes.get(at..at + 4).context("a font block past the file's end")?;
        let info = at + 8;
        if kind == b"FINF" {
            see(be16(bytes, info + 2)?);
        } else if kind == b"CMAP" {
            let (first, last, method) = (be16(bytes, info)?, be16(bytes, info + 2)?, be16(bytes, info + 4)?);
            let entries = info + 0xC;
            match method {
                0 => {
                    let glyph = be16(bytes, entries)?;
                    (first..=last).for_each(|code| see(glyph.wrapping_add(code - first)));
                }
                1 => {
                    for code in first..=last {
                        see(be16(bytes, entries + 2 * usize::from(code - first))?);
                    }
                }
                _ => {
                    for pair in 0..usize::from(be16(bytes, entries)?) {
                        see(be16(bytes, entries + 4 + 4 * pair)?);
                    }
                }
            }
        }
        at = next_block(at, be32(bytes, at + 4)? as usize, n + 1 < blocks)?;
    }
    Ok(count)
}

/// Normalizes a Switch little-endian `TNFR\xff\xfe` font into big-endian `RFNT\xfe\xff` so the shared BRFNT sheet cooker
/// and `native_data::font_native` consume both identically.
fn tnfr_to_rfnt(bytes: &[u8]) -> Result<Vec<u8>> {
    if bytes.len() < 0x10 || bytes.get(0..6) != Some(b"TNFR\xff\xfe") {
        bail!("not a Switch TNFR font");
    }
    let header_size = le16(bytes, 0x0C)? as usize;
    let blocks = le16(bytes, 0x0E)? as usize;
    if header_size < 0x10 || header_size > bytes.len() {
        bail!("{DAMAGED_FONT}");
    }
    let mut out = bytes.to_vec();
    out[0..4].copy_from_slice(b"RFNT");
    out[4..6].copy_from_slice(&[0xFE, 0xFF]);
    put16(&mut out, 0x06, le16(bytes, 0x06)?);
    put32(&mut out, 0x08, le32(bytes, 0x08)?);
    put16(&mut out, 0x0C, header_size as u16);
    put16(&mut out, 0x0E, blocks as u16);
    let mut at = header_size;
    for n in 0..blocks {
        let tag: [u8; 4] = bytes.get(at..at + 4).context("a font block past the file's end")?.try_into().unwrap();
        let size = le32(bytes, at + 4)? as usize;
        let next = next_block(at, size, n + 1 < blocks).context(DAMAGED_FONT)?;
        let block_end = at.saturating_add(size).min(bytes.len());
        out[at..at + 4].copy_from_slice(&[tag[3], tag[2], tag[1], tag[0]]);
        put32(&mut out, at + 4, size as u32);
        let info = at + 8;
        match &tag {
            b"FNIF" => {
                if info + 0x18 > block_end {
                    bail!("a TNFR FINF block past its end");
                }
                put16(&mut out, info + 2, le16(bytes, info + 2)?);
                put32(&mut out, info + 8, le32(bytes, info + 8)?);
                put32(&mut out, info + 12, le32(bytes, info + 12)?);
                put32(&mut out, info + 16, le32(bytes, info + 16)?);
            }
            b"PLGT" => {
                if info + 0x18 > block_end {
                    bail!("a TNFR TGLP block past its end");
                }
                let sheet_size = le32(bytes, info + 4)?;
                let sheets = le16(bytes, info + 8)?;
                let code = le16(bytes, info + 10)?;
                let image_at = le32(bytes, info + 20)?;
                put32(&mut out, info + 4, sheet_size);
                put16(&mut out, info + 8, sheets);
                put16(&mut out, info + 10, code);
                put16(&mut out, info + 12, le16(bytes, info + 12)?);
                put16(&mut out, info + 14, le16(bytes, info + 14)?);
                put16(&mut out, info + 16, le16(bytes, info + 16)?);
                put16(&mut out, info + 18, le16(bytes, info + 18)?);
                put32(&mut out, info + 20, image_at);
                if matches!(Format::from_code(u32::from(code)), Some(Format::Ia8 | Format::Rgb565 | Format::Rgb5a3 | Format::C14x2)) {
                    let start = image_at as usize;
                    if let Some(slice) = out.get_mut(start..) {
                        let span = usize::from(sheets).saturating_mul(sheet_size as usize).min(slice.len());
                        for word in slice[..span].chunks_exact_mut(2) {
                            word.swap(0, 1);
                        }
                    }
                }
            }
            b"HDWC" => {
                if info + 8 > block_end {
                    bail!("a TNFR CWDH block past its end");
                }
                put16(&mut out, info, le16(bytes, info)?);
                put16(&mut out, info + 2, le16(bytes, info + 2)?);
                put32(&mut out, info + 4, le32(bytes, info + 4)?);
            }
            b"PAMC" => {
                if info + 0x0C > block_end {
                    bail!("a TNFR CMAP block past its end");
                }
                let first = le16(bytes, info)?;
                let last = le16(bytes, info + 2)?;
                let method = le16(bytes, info + 4)?;
                let reserved = le16(bytes, info + 6)?;
                let next_map = le32(bytes, info + 8)?;
                put16(&mut out, info, first);
                put16(&mut out, info + 2, last);
                put16(&mut out, info + 4, method);
                put16(&mut out, info + 6, reserved);
                put32(&mut out, info + 8, next_map);
                let entries = info + 0x0C;
                match method {
                    0 => {
                        if entries + 2 > block_end {
                            bail!("a TNFR CMAP method 0 entry past its block");
                        }
                        put16(&mut out, entries, le16(bytes, entries)?);
                    }
                    1 => {
                        let span = last.checked_sub(first).context("a TNFR CMAP with inverted range")?;
                        let count = usize::from(span) + 1;
                        let end = entries.checked_add(count * 2).filter(|&e| e <= block_end).context("a TNFR CMAP method 1 table past its block")?;
                        for p in (entries..end).step_by(2) {
                            put16(&mut out, p, le16(bytes, p)?);
                        }
                    }
                    _ => {
                        if entries + 2 > block_end {
                            bail!("a TNFR CMAP method 2 count past its block");
                        }
                        let count = le16(bytes, entries)? as usize;
                        put16(&mut out, entries, count as u16);
                        let end = entries
                            .checked_add(2 + count.saturating_mul(4))
                            .filter(|&e| e <= block_end)
                            .context("a TNFR CMAP method 2 table past its block")?;
                        for p in (entries + 2..end).step_by(4) {
                            put16(&mut out, p, le16(bytes, p)?);
                            put16(&mut out, p + 2, le16(bytes, p + 2)?);
                        }
                    }
                }
            }
            _ => {}
        }
        at = next;
    }
    Ok(out)
}

/// A BRFNT or Switch TNFR font: the file as it is (TNFR normalized to BE RFNT), with the TGLP block's sheets as records
/// after its last block (font_sheets). A sheet kept as an image is named `<name>/<sheet>` (`name`: the file's stem);
/// one made into distance fields has no name.
pub fn font(bytes: &[u8], name: &str, stats: &mut Stats) -> Result<Vec<u8>> {
    if bytes.starts_with(b"TNFR") {
        let normalized = tnfr_to_rfnt(bytes)?;
        return font(&normalized, name, stats);
    }
    let header_size = be16(bytes, 0x0C)? as usize;
    let blocks = be16(bytes, 0x0E)? as usize;
    let mut out = bytes.to_vec();
    let mut at = header_size;
    for n in 0..blocks {
        let size = be32(bytes, at + 4)? as usize;
        if bytes.get(at..at + 4) == Some(b"TGLP") {
            let g = at + 8;
            let sheets = be16(bytes, g + 8)? as usize;
            let code = be16(bytes, g + 10)? as u32;
            let format = Format::from_code(code).with_context(|| format!("font sheet format {code:#x}"))?;
            let width = be16(bytes, g + 16)? as u32;
            let height = be16(bytes, g + 18)? as u32;
            pad32(&mut out);
            let first = out.len();
            let images = sheet_images(bytes, g, Image { format, width, height, levels: 1, data: &[], palette: None }, name)?;
            if images.len() < sheets {
                put16(&mut out, g + 8, images.len() as u16);
            }
            let cells = distance::Cells {
                width: bytes[g] as u32,
                height: bytes[g + 1] as u32,
                across: be16(bytes, g + 12)? as u32,
                down: be16(bytes, g + 14)? as u32,
            };
            let (records, stride) = font_sheets(&images, cells, name, stats)?;
            out.extend_from_slice(&records);
            put32(&mut out, g + 4, stride as u32);
            put32(&mut out, g + 20, first as u32);
        }
        at = next_block(at, size, n + 1 < blocks).context(DAMAGED_FONT)?;
    }
    let size = out.len() as u32;
    put32(&mut out, 0x08, size);
    Ok(out)
}
#[cfg(test)]
mod tests {
    /// A disc TPL of one 8 x 8 I8 image: header, table, image header (negative LOD bias, levels 0 to 0), data.
    fn disc_tpl(count: u32, bias: f32) -> Vec<u8> {
        let mut b = Vec::new();
        for w in [2_142_000u32, count, 12, 0x20, 0] {
            b.extend_from_slice(&w.to_be_bytes());
        }
        b.resize(0x20, 0);
        b.extend_from_slice(&8u16.to_be_bytes());
        b.extend_from_slice(&8u16.to_be_bytes());
        for w in [1u32, 0x60, 1, 2, 1, 1, bias.to_bits()] {
            b.extend_from_slice(&w.to_be_bytes());
        }
        b.extend_from_slice(&[0, 0, 0, 0]);
        b.resize(0x60, 0);
        b.extend((0..64).map(|i| i as u8));
        b
    }

    #[test]
    fn a_layout_texture_file_holds_each_images_info_then_its_record() {
        let le32 = |b: &[u8], at: usize| u32::from_le_bytes(b[at..at + 4].try_into().unwrap());
        let out = super::tpl(&disc_tpl(1, -1.0), "Icon", &mut crate::cook::Stats::default()).unwrap();
        assert_eq!(&out[0..4], super::TPL_MAGIC);
        assert_eq!((le32(&out, 4), le32(&out, 8)), (super::TPL_VERSION, 1));
        let info = super::TPL_HEADER;
        assert_eq!([le32(&out, info), le32(&out, info + 8), le32(&out, info + 12), le32(&out, info + 16)], [0x4954_424E, 8, 8, 1]);
        let record = info + le32(&out, info + 20) as usize;
        assert_eq!((record % 32, &out[record..record + 8]), (0, &b"NbTextur"[..]));
        // The bias a float, -1.0 as it is (not read back as 255.0), the wraps and filters as the image header gives them.
        assert_eq!(f32::from_le_bytes(out[info + 32..info + 36].try_into().unwrap()), -1.0);
        assert_eq!(&out[info + 36..info + 44], &[1, 0, 1, 2, 0, 1, 1, 1]);
    }

    #[test]
    fn a_layout_texture_file_without_an_image_or_cut_short_is_refused() {
        let refusal = |b: &[u8]| format!("{:#}", super::tpl(b, "x", &mut crate::cook::Stats::default()).unwrap_err());
        assert!(refusal(&disc_tpl(0, 0.0)).contains("of 0 images"));
        assert!(refusal(&disc_tpl(1, 0.0)[..0x30]).contains("past the file's end"));
        assert!(refusal(b"RLYT0000000000").contains("not a texture palette file"));
    }

    use super::*;

    #[test]
    fn a_particle_texture_shorter_than_its_header_is_refused() {
        // P-310: a texture block shorter than its 0x20 bytes and its image header was sliced past its end.
        let mut file = b"JPAC2-10".to_vec();
        file.extend_from_slice(&0u16.to_be_bytes()); // resources
        file.extend_from_slice(&1u16.to_be_bytes()); // textures
        file.extend_from_slice(&0x10u32.to_be_bytes()); // texture offset
        file.extend_from_slice(b"TEX1");
        file.extend_from_slice(&0x20u32.to_be_bytes());
        file.resize(0x30, 0);
        let refused = jpc(&file, &mut Stats::default()).unwrap_err().to_string();
        assert!(refused.contains("JPC texture 0 at 0x10: its block of 0x20 bytes is shorter than its header (0x40)"), "{refused}");
    }

    #[test]
    fn particle_textures_inside_the_header_are_refused() {
        // Found by cook_fuzz (tests/fuzz/cook_fuzz/crash-53689f44...): textures at 0 left an empty copy whose texture
        // offset was then written past its end.
        let mut file = b"JPAC2-10".to_vec();
        file.extend_from_slice(&[0xFF, 0xFF, 0xFF, 0xF0, 0, 0, 0, 0]);
        file.extend_from_slice(&[0, 0, 0, 0xC7, 0x09, 0x8D, 0x54, 0x41]);
        for at in [0u32, 0x0F] {
            file[0x0C..0x10].copy_from_slice(&at.to_be_bytes());
            let refused = jpc(&file, &mut Stats::default()).unwrap_err().to_string();
            assert!(refused.contains("inside the file's header"), "{refused}");
        }
    }

    /// A BRFNT of three sheets of 2 x 2 cells, laid behind its last block as a tool may write them, `size` bytes from one
    /// to the next; 'A' and the `characters` after it are its glyphs in order.
    fn font_file(format: Format, size: u32, characters: u16) -> Vec<u8> {
        let mut b = b"RFNT\xFE\xFF\x01\x04\0\0\0\0\0\x10\0\x04".to_vec();
        let mut block = |tag: &[u8; 4], fields: &[&[u16]], bytes: &[u8]| {
            let words: Vec<u8> = fields.concat().iter().flat_map(|h| h.to_be_bytes()).chain(bytes.iter().copied()).collect();
            b.extend_from_slice(tag);
            b.extend_from_slice(&(8 + words.len() as u32).to_be_bytes());
            b.extend(words);
        };
        block(b"FINF", &[&[0x0114, 0, 0x0006, 0x0701], &[0, 0x38, 0, 0x58, 0, 0x74], &[0x100F, 0x0C00]], &[]);
        block(b"TGLP", &[&[0x0707, 0x0607], &[0, size as u16, 3, format as u16, 2, 2, 16, 16], &[0, 0xA0]], &[]);
        block(b"CWDH", &[&[0, 3, 0, 0]], &[0, 6, 7, 1, 5, 7, 0, 4, 6, 0, 3, 5]);
        block(b"CMAP", &[&[0x41, 0x40 + characters, 0, 0, 0, 0, 0, 0]], &[]);
        assert_eq!((&b[0x30..0x34], &b[0x50..0x54], &b[0x6C..0x70]), (&b"TGLP"[..], &b"CWDH"[..], &b"CMAP"[..]));
        b.resize(0xA0, 0);
        let picture = format.level_bytes(16, 16) as u32;
        for sheet in 0..3 {
            b.extend((0..size).map(|i| if i < picture { (i * 37 + sheet * 91) as u8 | 1 } else { 0 }));
        }
        b
    }

    fn cooked_font(bytes: &[u8]) -> Result<Vec<u8>> {
        crate::cook::native_data::font_native(&font(bytes, "x", &mut Stats::default())?)
    }

    #[test]
    fn a_fonts_last_sheet_may_end_without_its_padding() {
        // One font as distance fields, one kept as images.
        for format in [Format::I4, Format::Ia4, Format::Rgb5a3] {
            let picture = format.level_bytes(16, 16);
            let whole = font_file(format, picture as u32 + 32, 12);
            let cooked = cooked_font(&whole).unwrap();
            for missing in [1, 31, 32] {
                assert!(cooked_font(&whole[..whole.len() - missing]).unwrap() == cooked, "{format:?} without {missing} bytes");
            }
            // One byte of the picture is not padding.
            let refused = format!("{:#}", cooked_font(&whole[..whole.len() - 33]).unwrap_err());
            assert!(refused.contains("holds 2 of them: 4 characters have no picture") && refused.contains("from your disc"), "{refused}");
        }
    }

    #[test]
    fn a_fonts_missing_sheet_is_left_off_only_without_a_character() {
        let le32 = |b: &[u8], at: usize| u32::from_le_bytes(b[at..at + 4].try_into().unwrap());
        let size = Format::I4.level_bytes(16, 16);
        // Eight characters take two sheets of the three the header names: the third may be missing.
        let whole = font_file(Format::I4, size as u32, 8);
        let (cooked, short) = (cooked_font(&whole).unwrap(), cooked_font(&whole[..0xA0 + 2 * size]).unwrap());
        assert_eq!((le32(&cooked, 0x3C), le32(&short, 0x3C)), (12, 8), "glyphs: four a sheet");
        let sheets = |b: &[u8]| b[le32(b, 0x50) as usize..][..2 * le32(b, 0x38) as usize].to_vec();
        assert!(sheets(&cooked) == sheets(&short), "the sheets with characters are the same");
        // A ninth character lies on the third, and so does the one drawn for a character the font lacks.
        for (at, characters) in [(None, 9), (Some(0x1A), 8)] {
            let mut file = font_file(Format::I4, size as u32, characters);
            if let Some(alternate) = at {
                file[alternate..alternate + 2].copy_from_slice(&8u16.to_be_bytes());
            }
            assert!(cooked_font(&file).is_ok());
            let refused = format!("{:#}", cooked_font(&file[..0xA0 + 2 * size]).unwrap_err());
            assert!(refused.contains("1 characters have no picture"), "{refused}");
        }
    }

    #[test]
    fn a_fonts_header_that_cannot_be_right_is_refused() {
        let refusal = |at: usize, halves: &[u16]| {
            let mut file = font_file(Format::Rgba8, 1024, 12);
            halves.iter().enumerate().for_each(|(i, h)| file[at + 2 * i..at + 2 * i + 2].copy_from_slice(&h.to_be_bytes()));
            format!("{:#}", cooked_font(&file).unwrap_err())
        };
        assert!(refusal(0x3C, &[0, 1023]).contains("less than one of 16x16 takes"), "sheets that lie over each other");
        assert!(refusal(0x48, &[0xFFFF, 0xFFFF]).contains("less than one of 65535x65535 takes"), "a picture larger than any file");
        assert!(refusal(0x4C, &[0xFFFF, 0xFFFF]).contains("holds 0 of them"), "a place past any file");
        assert!(refusal(0x3C, &[0xFFFF, 0xFFFF]).contains("holds 1 of them"), "a size past any file");
        // Cut so early that its characters are gone with its sheets.
        let cut = format!("{:#}", cooked_font(&font_file(Format::I4, 128, 12)[..0x70]).unwrap_err());
        assert!(cut.contains("from your disc"), "{cut}");
    }

    /// A model file whose only block is a TEX1 of one 8 x 8 picture with a palette and a name.
    fn model_file() -> Vec<u8> {
        let mut tex1 = b"TEX1\0\0\0\0\0\x01\xFF\xFF\0\0\0\x20\0\0\0\x40".to_vec();
        tex1.resize(0x20, 0);
        tex1.extend_from_slice(&palette_picture(0x40));
        tex1.extend_from_slice(b"\0\x01\xFF\xFF\0\0\0\x08one\0"); // the names, to 0x4C
        tex1.resize(0x60, 0);
        tex1.extend((0..64).map(|i| i as u8 & 15)); // the picture: from its header 0x40
        tex1.extend([0x7F, 0xFF].repeat(16));
        let size = tex1.len() as u32;
        put32(&mut tex1, 4, size);
        let mut b = b"J3D2bdl4\0\0\0\0\0\0\0\x01".to_vec();
        b.resize(0x20, 0);
        b.extend(tex1);
        b
    }

    /// The header of an 8 x 8 picture of a byte a texel with a palette of 16, its texels `at` bytes from the header.
    fn palette_picture(at: u32) -> [u8; 0x20] {
        let mut h = [0u8; 0x20];
        h[..0x0C].copy_from_slice(&[9, 0, 0, 8, 0, 8, 0, 0, 1, 2, 0, 16]);
        h[0x0C..0x10].copy_from_slice(&(at + 64).to_be_bytes());
        h[0x18] = 1;
        h[0x1C..].copy_from_slice(&at.to_be_bytes());
        h
    }

    /// A Switch little-endian TPL of one 8 x 8 image in `format`.
    fn switch_tpl(format: Format, bias: f32) -> Vec<u8> {
        let mut b = Vec::new();
        for w in [2_142_000u32, 1, 12, 0x20, 0] {
            b.extend_from_slice(&w.to_le_bytes());
        }
        b.resize(0x20, 0);
        b.extend_from_slice(&8u16.to_le_bytes());
        b.extend_from_slice(&8u16.to_le_bytes());
        for w in [format as u32, 0x60, 1, 2, 1, 1, bias.to_bits()] {
            b.extend_from_slice(&w.to_le_bytes());
        }
        b.extend_from_slice(&[0, 0, 0, 0]);
        b.resize(0x60, 0);
        let len = format.level_bytes(8, 8);
        match format {
            Format::Rgb565 | Format::Rgb5a3 | Format::Ia8 => {
                for i in 0..(len / 2) {
                    let word = ((i as u16) * 257).wrapping_add(0x1234);
                    b.extend_from_slice(&word.to_le_bytes());
                }
            }
            _ => b.extend((0..len).map(|i| i as u8)),
        }
        b
    }

    /// A Switch little-endian TNFR font matching `font_file` plus CMAP methods 1 and 2.
    fn switch_tnfr(format: Format, size: u32, characters: u16) -> Vec<u8> {
        let mut b = b"TNFR\xff\xfe\x04\x01\0\0\0\0\x10\0\x05\0".to_vec();
        let mut block = |tag: &[u8; 4], fields: &[u16], raw: &[u8]| {
            let sz = 8 + fields.len() * 2 + raw.len();
            b.extend_from_slice(tag);
            b.extend_from_slice(&(sz as u32).to_le_bytes());
            for &h in fields {
                b.extend_from_slice(&h.to_le_bytes());
            }
            b.extend_from_slice(raw);
        };
        // FNIF (0x20): type=1, lf=20, alt=6, def=(0,7,1), tglp=0x38, cwdh=0x58, cmap=0x74, hw=(16,15,12,0)
        block(b"FNIF", &[0x1401, 6, 0x0700, 0x0107, 0x38, 0, 0x58, 0, 0x74, 0, 0x0F10, 0x000C], &[]);
        // PLGT (0x20)
        block(b"PLGT", &[0x0707, 0x0706, size as u16, 0, 3, format as u16, 2, 2, 16, 16, 0xC0, 0], &[]);
        // HDWC (0x1C)
        block(b"HDWC", &[0, 3, 0, 0], &[0, 6, 7, 1, 5, 7, 0, 4, 6, 0, 3, 5]);
        // PAMC method 0 -> next PAMC method 2 body at 0x8A -> images at 0xC0
        block(b"PAMC", &[0x41, 0x40 + characters, 0, 0, 0x8A, 0, 0], &[]);
        // PAMC method 2 at offset 0x82 (body at 0x8A): maps 'a' -> 0, 'b' -> 1
        block(b"PAMC", &[0x61, 0x62, 2, 0, 0, 0, 2, 0x61, 0, 0x62, 1], &[]);
        assert_eq!(b.len(), 0xA0);
        b.resize(0xC0, 0);
        let picture = format.level_bytes(16, 16) as u32;
        for sheet in 0..3 {
            b.extend((0..size).map(|i| if i < picture { (i * 37 + sheet * 91) as u8 | 1 } else { 0 }));
        }
        let total = b.len() as u32;
        b[8..12].copy_from_slice(&total.to_le_bytes());
        b
    }

    #[test]
    fn switch_le_tpl_swaps_16bpp_and_keeps_byte_formats() {
        let mut be = Vec::new();
        for w in [2_142_000u32, 1, 12, 0x20, 0] {
            be.extend_from_slice(&w.to_be_bytes());
        }
        be.resize(0x20, 0);
        be.extend_from_slice(&8u16.to_be_bytes());
        be.extend_from_slice(&8u16.to_be_bytes());
        for w in [Format::Rgb565 as u32, 0x60, 1, 2, 1, 1, (-0.5f32).to_bits()] {
            be.extend_from_slice(&w.to_be_bytes());
        }
        be.extend_from_slice(&[0, 0, 0, 0]);
        be.resize(0x60, 0);
        for i in 0..(Format::Rgb565.level_bytes(8, 8) / 2) {
            let word = ((i as u16) * 257).wrapping_add(0x1234);
            be.extend_from_slice(&word.to_be_bytes());
        }
        let cooked_be = tpl(&be, "x", &mut Stats::default()).unwrap();
        let cooked_le = tpl(&switch_tpl(Format::Rgb565, -0.5), "x", &mut Stats::default()).unwrap();
        assert_eq!(cooked_be, cooked_le, "LE RGB565 TPL must match BE RGB565 TPL identically");

        // Byte/BE-block formats like RGBA8 should cook cleanly without 16-bit swapping.
        let le_rgba8 = tpl(&switch_tpl(Format::Rgba8, 0.0), "rgba", &mut Stats::default()).unwrap();
        assert_eq!(&le_rgba8[0..4], TPL_MAGIC);
    }

    #[test]
    fn switch_le_tnfr_cooks_to_rfnt_and_nfnt() {
        let tnfr = switch_tnfr(Format::I4, Format::I4.level_bytes(16, 16) as u32, 8);
        let rfnt = font(&tnfr, "x", &mut Stats::default()).unwrap();
        assert_eq!(&rfnt[0..6], b"RFNT\xFE\xFF");
        let nfnt = crate::cook::native_data::font_native(&rfnt).unwrap();
        assert_eq!(&nfnt[0..4], b"NFNT");
        let le32 = |b: &[u8], at: usize| u32::from_le_bytes(b[at..at + 4].try_into().unwrap());
        assert_eq!(le32(&nfnt, 0x3C), 12); // 3 sheets * 4 cells
    }

    #[test]
    fn switch_romfs_tpl_and_tnfr_cook_when_present() {
        let romfs = std::path::Path::new(r"C:\Users\User\Downloads\Super Mario Galaxy (XCI)\romfs");
        let ch10 = romfs.join(r"LayoutData\PictureBookChapter10.arc");
        if ch10.exists() {
            let expanded = crate::cook::archive::expand(&std::fs::read(&ch10).unwrap()).unwrap();
            let tpls: Vec<_> = crate::cook::archive::members(&expanded)
                .unwrap()
                .into_iter()
                .filter(|m| m.path.ends_with(".tpl"))
                .collect();
            assert_eq!(tpls.len(), 9);
            for member in &tpls {
                let stem = member.path.rsplit('/').next().unwrap().split('.').next().unwrap();
                let cooked = tpl(&member.bytes, stem, &mut Stats::default()).unwrap();
                assert_eq!(&cooked[0..4], TPL_MAGIC);
                let width = u32::from_le_bytes(cooked[TPL_HEADER + 8..TPL_HEADER + 12].try_into().unwrap());
                let height = u32::from_le_bytes(cooked[TPL_HEADER + 12..TPL_HEADER + 16].try_into().unwrap());
                assert_eq!((width, height), (1024, 512), "{}", member.path);
                let rec_at = TPL_HEADER + u32::from_le_bytes(cooked[TPL_HEADER + 20..TPL_HEADER + 24].try_into().unwrap()) as usize;
                crate::cook::texture::verify_record(&cooked[rec_at..]).unwrap();
            }
        }
        let font_arc = romfs.join(r"UsPortuguese\LayoutData\Font.arc");
        if font_arc.exists() {
            let expanded = crate::cook::archive::expand(&std::fs::read(&font_arc).unwrap()).unwrap();
            let fonts: Vec<_> = crate::cook::archive::members(&expanded)
                .unwrap()
                .into_iter()
                .filter(|m| m.path.ends_with(".brfnt"))
                .collect();
            assert!(fonts.len() >= 5);
            for member in &fonts {
                let stem = member.path.rsplit('/').next().unwrap().split('.').next().unwrap();
                let rfnt = font(&member.bytes, stem, &mut Stats::default()).unwrap();
                assert_eq!(&rfnt[0..4], b"RFNT", "{}", member.path);
                let nfnt = crate::cook::native_data::font_native(&rfnt).unwrap();
                assert_eq!(&nfnt[0..4], b"NFNT", "{}", member.path);
            }
        }
    }

    type Reader = fn(&[u8]);

    /// Every function of this file that is given a file's bytes, with whole files it reads and the bytes of them to
    /// damage: the headers.
    fn readers() -> Vec<(&'static str, Reader, Vec<(Vec<u8>, std::ops::Range<usize>)>)> {
        let headers = |file: Vec<u8>| vec![(file.clone(), 0..file.len().min(0xA0))];
        let texture = [&palette_picture(0x20)[..], &[3; 64], &[0x7F; 32]].concat();
        let mut particles = b"JPAC2-10\0\0\0\x01\0\0\0\x10TEX1\0\0\0\xA0".to_vec();
        particles.resize(0x30, 0);
        particles.extend_from_slice(&texture);
        particles.resize(0xB0, 0);
        // Distance fields take their time in a test build: only what says how the sheets lie is damaged there.
        let fonts = [
            (font_file(Format::Rgb5a3, Format::Rgb5a3.level_bytes(16, 16) as u32, 12), 0..0xA0),
            (font_file(Format::I4, Format::I4.level_bytes(16, 16) as u32, 12), 0x38..0x50),
            (switch_tnfr(Format::I4, Format::I4.level_bytes(16, 16) as u32, 8), 0..0x98),
        ];
        vec![
            ("timg_record", |b| drop(timg_record(b, 0, &mut Stats::default())), headers(texture.clone())),
            ("timg_palette_hash", |b| drop(timg_palette_hash(b, 0)), headers(texture.clone())),
            ("timg_surface_hash", |b| drop(timg_surface_hash(b, 0, &[0; 64])), headers(texture.clone())),
            ("bti", |b| drop(bti(b, "x", &mut Stats::default())), headers(texture)),
            ("j3d_model", |b| drop(j3d_model(b, &mut Stats::default())), headers(model_file())),
            ("jpc", |b| drop(jpc(b, &mut Stats::default())), headers(particles.clone())),
            ("jpc_palettes", |b| drop(jpc_palettes(b)), headers(particles)),
            ("tpl", |b| drop(tpl(b, "x", &mut Stats::default())), vec![(disc_tpl(1, 0.0), 0..0x60), (switch_tpl(Format::Rgb565, 0.0), 0..0x60)]),
            ("font", |b| drop(font(b, "x", &mut Stats::default())), fonts.to_vec()),
        ]
    }

    /// No length, count or place a file gives is believed before it is looked at: a file cut at any byte, and one with
    /// any field of its headers at the ends of its range, is an error, never a panic. A reader
    /// added to this file is added to the list above, or the first check fails.
    #[test]
    fn a_wrong_length_anywhere_is_an_error_in_every_reader_of_this_file() {
        let listed = readers();
        for line in include_str!("formats.rs").lines().filter(|l| l.starts_with("pub fn ") && l.contains("(bytes: &[u8]")) {
            let name = line["pub fn ".len()..].split('(').next().unwrap();
            assert!(listed.iter().any(|(n, ..)| *n == name), "{name} reads a file's bytes and is not in readers()");
        }
        let quiet = std::panic::take_hook();
        std::panic::set_hook(Box::new(|_| {}));
        let mut found = Vec::new();
        for (name, reader, files) in listed {
            for (file, fields) in files {
                let mut see = |bytes: &[u8], what: String| {
                    if std::panic::catch_unwind(|| reader(bytes)).is_err() {
                        found.push(format!("{name}: {what}"));
                    }
                };
                for cut in 0..file.len() {
                    see(&file[..cut], format!("cut to {cut:#x} of {:#x} bytes", file.len()));
                }
                for at in fields {
                    for (size, value) in [(1, 0u32), (1, 0xFF), (2, 0), (2, 0x7FFF), (2, 0xFFFF), (4, 0), (4, 0x7FFF_FFFF), (4, 0x8000_0000), (4, 0xFFFF_FFFF)] {
                        let mut damaged = file.clone();
                        if at % size == 0 && at + size <= file.len() {
                            damaged[at..at + size].copy_from_slice(&value.to_be_bytes()[4 - size..]);
                            see(&damaged, format!("{value:#x} in the {size} bytes at {at:#x}"));
                        }
                    }
                }
            }
        }
        std::panic::set_hook(quiet);
        assert!(found.is_empty(), "readers that panicked on a damaged file:\n{}", found.join("\n"));
    }

    /// A block that gives itself no size, in a file that says it has many blocks, is not read again for each of them: a font
    /// of 65,535 blocks would have its sheets cooked as often.
    #[test]
    fn a_block_without_a_size_is_refused() {
        let mut model = model_file();
        model[0x0F] = 100;
        model[0x20..0x28].copy_from_slice(b"VTX1\0\0\0\0");
        let said = format!("{:#}", j3d_model(&model, &mut Stats::default()).unwrap_err());
        assert!(said.contains("less than its name and size take"), "{said}");
        for block in [0x10, 0x30, 0x50, 0x6C] {
            let mut damaged = font_file(Format::Rgb5a3, 512, 12);
            damaged[0x0F] = 100;
            damaged[block + 4..block + 8].fill(0);
            for bytes in [&damaged[..], &damaged[..0xA0]] {
                let said = format!("{:#}", font(bytes, "x", &mut Stats::default()).unwrap_err());
                assert!(said.contains("less than its name and size take"), "{block:#x}: {said}");
            }
        }
    }
}
