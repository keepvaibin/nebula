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
    let code = bytes[header];
    let format = Format::from_code(code as u32).with_context(|| format!("texture format {code:#x}"))?;
    let width = be16(bytes, header + 2)? as u32;
    let height = be16(bytes, header + 4)? as u32;
    let palette_format = bytes[header + 9];
    let palette_entries = be16(bytes, header + 0x0A)? as usize;
    let palette_offset = be32(bytes, header + 0x0C)? as i32 as isize;
    let levels = bytes[header + 0x18].max(1) as u32;
    let image_offset = be32(bytes, header + 0x1C)? as i32 as isize;
    let image_at = (header as isize + if image_offset != 0 { image_offset } else { RES_TIMG as isize }) as usize;
    let data = bytes.get(image_at..).context("a texture's image past the file's end")?;
    let palette = if format.indexed() {
        let at = (header as isize + palette_offset) as usize;
        let entries = bytes.get(at..at + palette_entries * 2).context("a palette past the file's end")?;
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

/// A BMD or BDL model: the blocks before TEX1 as they are, TEX1 rebuilt (header, ResTIMG array, names, records),
/// the blocks after it.
pub fn j3d_model(bytes: &[u8], stats: &mut Stats) -> Result<Vec<u8>> {
    let blocks = be32(bytes, 0x0C)? as usize;
    let mut at = 0x20usize;
    let mut out = bytes[..0x20].to_vec();
    for _ in 0..blocks {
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
                    let len = block[s..].iter().position(|b| *b == 0).context("a texture name without its end")?;
                    end = end.max(s + len + 1);
                }
                end
            } else {
                names_at
            };
            let start = out.len();
            let mut tex1 = block[..0x20].to_vec();
            put32(&mut tex1, 0x0C, 0x20);
            tex1.extend_from_slice(block.get(headers_at..headers_at + count * RES_TIMG).context("TEX1 headers")?);
            let new_names = tex1.len();
            if names_at != 0 {
                tex1.extend_from_slice(&block[names_at..names_end]);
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
        at += size;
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
    if be32(bytes, 0)? != 2_142_000 {
        bail!("not a texture palette file");
    }
    let count = be32(bytes, 4)? as usize;
    let table = be32(bytes, 8)? as usize;
    if count == 0 || count > 1024 {
        bail!("a texture palette file of {count} images");
    }
    let mut out = vec![0u8; TPL_HEADER + count * TEXTURE_INFO];
    out[0..4].copy_from_slice(TPL_MAGIC);
    out[4..8].copy_from_slice(&TPL_VERSION.to_le_bytes());
    out[8..12].copy_from_slice(&(count as u32).to_le_bytes());
    pad32(&mut out);
    for i in 0..count {
        let header = be32(bytes, table + i * 8)? as usize;
        let palette_header = be32(bytes, table + i * 8 + 4)? as usize;
        let h = bytes.get(header..header + TPL_IMAGE).context("a TPL image header past the file's end")?;
        let height = be16(h, 0)? as u32;
        let width = be16(h, 2)? as u32;
        let code = be32(h, 4)?;
        let format = Format::from_code(code).with_context(|| format!("texture format {code:#x}"))?;
        let data_at = be32(h, 8)? as usize;
        let levels = u32::from(h[34]) + 1;
        if width == 0 || height == 0 {
            bail!("a TPL image of {width} x {height}");
        }
        let palette = if format.indexed() {
            if palette_header == 0 {
                bail!("a colour-indexed TPL image without a palette");
            }
            let entries = be16(bytes, palette_header)? as usize;
            let palette_format = PaletteFormat::from_code(be32(bytes, palette_header + 4)?).context("a palette format")?;
            let at = be32(bytes, palette_header + 8)? as usize;
            Some((bytes.get(at..at + entries * 2).context("a TPL palette")?, palette_format))
        } else {
            None
        };
        let data = bytes.get(data_at..).context("a TPL image past the file's end")?;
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
        for v in [f32::from(h[33]), f32::from(h[34]), f32::from_bits(be32(h, 0x1C)?)] {
            words.extend_from_slice(&v.to_le_bytes());
        }
        let shown = if format.indexed() { RGBA8 } else { code as u8 };
        words.extend_from_slice(&[shown, 0, be32(h, 0x0C)? as u8, be32(h, 0x10)? as u8, u8::from(levels > 1), 1, be32(h, 0x14)? as u8, be32(h, 0x18)? as u8]);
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
        // Sheets are independent: one thread each, at most as many as the machine runs at once.
        let threads = std::thread::available_parallelism().map_or(1, |n| n.get()).max(1);
        let mut fields: Vec<Vec<[u8; 4]>> = vec![Vec::new(); decoded.len()];
        for (chunk_in, chunk_out) in decoded.chunks(threads).zip(fields.chunks_mut(threads)) {
            std::thread::scope(|scope| {
                for (texels, out) in chunk_in.iter().zip(chunk_out.iter_mut()) {
                    scope.spawn(move || *out = distance::sheet(texels, width, height, cells, two));
                }
            });
        }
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

/// A BRFNT font: the file as it is, with the TGLP block's sheets as records after its last block (font_sheets). A sheet
/// kept as an image is named `<name>/<sheet>` (`name`: the file's stem); one made into distance fields has no name.
pub fn font(bytes: &[u8], name: &str, stats: &mut Stats) -> Result<Vec<u8>> {
    let header_size = be16(bytes, 0x0C)? as usize;
    let blocks = be16(bytes, 0x0E)? as usize;
    let mut out = bytes.to_vec();
    let mut at = header_size;
    for _ in 0..blocks {
        let size = be32(bytes, at + 4)? as usize;
        if bytes.get(at..at + 4) == Some(b"TGLP") {
            let g = at + 8;
            let sheet_size = be32(bytes, g + 4)? as usize;
            let sheets = be16(bytes, g + 8)? as usize;
            let code = be16(bytes, g + 10)? as u32;
            let format = Format::from_code(code).with_context(|| format!("font sheet format {code:#x}"))?;
            let width = be16(bytes, g + 16)? as u32;
            let height = be16(bytes, g + 18)? as u32;
            let image_at = be32(bytes, g + 20)? as usize;
            pad32(&mut out);
            let first = out.len();
            // Sheets are found by index times one size: every record takes the widest layout among them.
            let images: Vec<Image> = (0..sheets)
                .map(|s| {
                    let start = image_at + s * sheet_size;
                    let data = bytes.get(start..start + sheet_size).context("a font sheet past the file's end")?;
                    Ok(Image { format, width, height, levels: 1, data, palette: None })
                })
                .collect::<Result<_>>()?;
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
        at += size;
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
}
