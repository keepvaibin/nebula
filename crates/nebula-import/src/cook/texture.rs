//! A disc texture cooked into Nebula's texture record (native/include/nebula_cooked_texture.h): its image decoded
//! once from the disc's tiled formats into texels the renderer samples as they are, palettes applied.
//!
//! The arithmetic is the renderer's own before cooking (texture_cache.cpp's scalar loops): bit replication for 3-, 4-,
//! 5- and 6-bit channels, CMPR's 5/8 + 3/8 colours and its averaged three-colour mode, RGBA8's AR/GB tile halves. The
//! texels are stored in the smallest layout that holds them exactly; the renderer widens them to RGBA8 as it uploads.

use super::block_forms::{self, BlockForm, Source};
use super::known::{self, Key, Made};
use anyhow::{bail, Context, Result};

/// The disc's texel formats.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub enum Format {
    I4 = 0x0,
    I8 = 0x1,
    Ia4 = 0x2,
    Ia8 = 0x3,
    Rgb565 = 0x4,
    Rgb5a3 = 0x5,
    Rgba8 = 0x6,
    C4 = 0x8,
    C8 = 0x9,
    C14x2 = 0xA,
    Cmpr = 0xE,
}

impl Format {
    pub fn from_code(code: u32) -> Option<Format> {
        Some(match code {
            0x0 => Format::I4,
            0x1 => Format::I8,
            0x2 => Format::Ia4,
            0x3 => Format::Ia8,
            0x4 => Format::Rgb565,
            0x5 => Format::Rgb5a3,
            0x6 => Format::Rgba8,
            0x8 => Format::C4,
            0x9 => Format::C8,
            0xA => Format::C14x2,
            0xE => Format::Cmpr,
            _ => return None,
        })
    }

    pub fn indexed(self) -> bool {
        matches!(self, Format::C4 | Format::C8 | Format::C14x2)
    }

    /// Texels per tile across and down, and the tile's bytes.
    fn tile(self) -> (u32, u32, u32) {
        match self {
            Format::I4 | Format::C4 | Format::Cmpr => (8, 8, 32),
            Format::I8 | Format::Ia4 | Format::C8 => (8, 4, 32),
            Format::Ia8 | Format::Rgb565 | Format::Rgb5a3 | Format::C14x2 => (4, 4, 32),
            Format::Rgba8 => (4, 4, 64),
        }
    }

    /// The bytes of one level, in whole tiles.
    pub fn level_bytes(self, width: u32, height: u32) -> usize {
        let (tw, th, bytes) = self.tile();
        (width.div_ceil(tw) * height.div_ceil(th) * bytes) as usize
    }

    /// The palette entries an indexed format addresses.
    pub fn palette_entries(self) -> usize {
        match self {
            Format::C4 => 16,
            Format::C8 => 256,
            Format::C14x2 => 16384,
            _ => 0,
        }
    }
}

/// A palette's entry format (the file's format number).
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub enum PaletteFormat {
    Ia8 = 0,
    Rgb565 = 1,
    Rgb5a3 = 2,
}

impl PaletteFormat {
    pub fn from_code(code: u32) -> Option<PaletteFormat> {
        Some(match code {
            0 => PaletteFormat::Ia8,
            1 => PaletteFormat::Rgb565,
            2 => PaletteFormat::Rgb5a3,
            _ => return None,
        })
    }
}

/// A disc image to cook: its format, size, level count and bytes (every level, in order), and its palette.
pub struct Image<'a> {
    pub format: Format,
    pub width: u32,
    pub height: u32,
    pub levels: u32,
    pub data: &'a [u8],
    pub palette: Option<(&'a [u8], PaletteFormat)>,
}

const MAGIC: &[u8; 8] = b"NbTextur";
const VERSION: u32 = 4;
pub const HEADER: usize = 64;
const MAX_LEVELS: u32 = 32;
const LAYOUT_RGBA8: u8 = 0;
pub(super) const LAYOUT_L8: u8 = 1;
const LAYOUT_LA8: u8 = 2;
/// The disc's CMPR blocks in the form the cooking device samples (nebula_cooked_texture.h, block_forms.rs).
const LAYOUT_BC1: u8 = 3;
const LAYOUT_ASTC4: u8 = 4;
/// A computer's form: every level encoded from its 8-bit texels (block_forms.rs to_bc7).
const LAYOUT_BC7: u8 = 5;

fn is_block_layout(layout: u8) -> bool {
    layout == LAYOUT_BC1 || layout == LAYOUT_ASTC4 || layout == LAYOUT_BC7
}
/// The source format of a record that has no source image (nebula_cooked_texture.h NEBULA_TEXTURE_MADE).
const MADE: u8 = 0xFF;
/// Levels below the first were made here (nebula_cooked_texture.h NEBULA_TEXTURE_GENERATED_LEVELS).
const GENERATED_LEVELS: u8 = 1;

fn expand5(v: u16) -> u8 {
    let v = (v & 0x1F) as u8;
    (v << 3) | (v >> 2)
}

fn expand6(v: u16) -> u8 {
    let v = (v & 0x3F) as u8;
    (v << 2) | (v >> 4)
}

fn expand4(v: u16) -> u8 {
    let v = (v & 0xF) as u8;
    (v << 4) | v
}

fn be16(bytes: &[u8], at: usize) -> u16 {
    u16::from_be_bytes([bytes[at], bytes[at + 1]])
}

/// One 16-bit colour of a palette or a direct-colour texel.
fn colour(value: u16, format: PaletteFormat) -> [u8; 4] {
    match format {
        PaletteFormat::Ia8 => {
            let i = (value & 0xFF) as u8;
            [i, i, i, (value >> 8) as u8]
        }
        PaletteFormat::Rgb565 => [expand5(value >> 11), expand6(value >> 5), expand5(value), 0xFF],
        PaletteFormat::Rgb5a3 => {
            if value & 0x8000 != 0 {
                [expand5(value >> 10), expand5(value >> 5), expand5(value), 0xFF]
            } else {
                let a3 = ((value >> 12) & 7) as u8;
                [expand4(value >> 8), expand4(value >> 4), expand4(value), (a3 << 5) | (a3 << 2) | (a3 >> 1)]
            }
        }
    }
}

/// Decodes one level (`src` holds at least its whole tiles) into `out` (width * height texels, RGBA).
fn decode_level(image: &Image, src: &[u8], width: u32, height: u32, palette: &[[u8; 4]], out: &mut [[u8; 4]]) {
    let (tw, th, tile_bytes) = image.format.tile();
    let (w, h) = (width as usize, height as usize);
    let tiles_x = width.div_ceil(tw) as usize;
    let tiles_y = height.div_ceil(th) as usize;
    let (tw, th, tile_bytes) = (tw as usize, th as usize, tile_bytes as usize);
    let mut at = 0usize;
    for ty in 0..tiles_y {
        for tx in 0..tiles_x {
            let tile = &src[at..at + tile_bytes];
            at += tile_bytes;
            if image.format == Format::Cmpr {
                for sub in 0..4 {
                    let ox = tx * 8 + (sub & 1) * 4;
                    let oy = ty * 8 + (sub >> 1) * 4;
                    cmpr_block(&tile[sub * 8..sub * 8 + 8], ox, oy, w, h, out);
                }
                continue;
            }
            for py in 0..th {
                let y = ty * th + py;
                if y >= h {
                    break;
                }
                for px in 0..tw {
                    let x = tx * tw + px;
                    if x >= w {
                        break;
                    }
                    let i = py * tw + px;
                    out[y * w + x] = match image.format {
                        Format::I4 => {
                            let nibble = (tile[i / 2] >> if i % 2 == 0 { 4 } else { 0 }) & 0xF;
                            let v = nibble * 17;
                            [v, v, v, v]
                        }
                        Format::I8 => {
                            let v = tile[i];
                            [v, v, v, v]
                        }
                        Format::Ia4 => {
                            let byte = tile[i];
                            let v = (byte & 0xF) * 17;
                            [v, v, v, (byte >> 4) * 17]
                        }
                        Format::Ia8 => {
                            let v = tile[i * 2 + 1];
                            [v, v, v, tile[i * 2]]
                        }
                        Format::Rgb565 => colour(be16(tile, i * 2), PaletteFormat::Rgb565),
                        Format::Rgb5a3 => colour(be16(tile, i * 2), PaletteFormat::Rgb5a3),
                        Format::Rgba8 => [tile[i * 2 + 1], tile[32 + i * 2], tile[32 + i * 2 + 1], tile[i * 2]],
                        Format::C4 => palette[((tile[i / 2] >> if i % 2 == 0 { 4 } else { 0 }) & 0xF) as usize],
                        Format::C8 => palette[tile[i] as usize],
                        Format::C14x2 => palette[(be16(tile, i * 2) & 0x3FFF) as usize],
                        Format::Cmpr => unreachable!(),
                    };
                }
            }
        }
    }
}

/// One 4x4 CMPR block at (ox, oy): DXT1 with big-endian colours, 5/8 + 3/8 interpolation, and its
/// three-colour mode's fourth entry the average with zero alpha.
fn cmpr_block(block: &[u8], ox: usize, oy: usize, w: usize, h: usize, out: &mut [[u8; 4]]) {
    if ox >= w || oy >= h {
        return;
    }
    let c0 = be16(block, 0);
    let c1 = be16(block, 2);
    let a = colour(c0, PaletteFormat::Rgb565);
    let b = colour(c1, PaletteFormat::Rgb565);
    let mix = |p: u8, s: u8| ((5 * p as u32 + 3 * s as u32) >> 3) as u8;
    let half = |p: u8, s: u8| ((p as u32 + s as u32) / 2) as u8;
    let entries = if c0 > c1 {
        [a, b, [mix(a[0], b[0]), mix(a[1], b[1]), mix(a[2], b[2]), 0xFF], [mix(b[0], a[0]), mix(b[1], a[1]), mix(b[2], a[2]), 0xFF]]
    } else {
        let m = [half(a[0], b[0]), half(a[1], b[1]), half(a[2], b[2])];
        [a, b, [m[0], m[1], m[2], 0xFF], [m[0], m[1], m[2], 0]]
    };
    for py in 0..4.min(h - oy) {
        let selectors = block[4 + py];
        for px in 0..4.min(w - ox) {
            out[(oy + py) * w + ox + px] = entries[((selectors >> (6 - px * 2)) & 3) as usize];
        }
    }
}

/// xxh64 with seed 0 (texture packs' hash of a texture's level 0).
pub fn xxh64(data: &[u8]) -> u64 {
    let mut hash = Xxh64::default();
    hash.add(data);
    hash.finish()
}

/// xxh64 with seed 0 of bytes that come in parts.
pub struct Xxh64 {
    lanes: [u64; 4],
    length: u64,
    /// The bytes past the last whole 32, `length % 32` of them.
    rest: [u8; 32],
}

impl Default for Xxh64 {
    fn default() -> Self {
        Self { lanes: [Self::K1.wrapping_add(Self::K2), Self::K2, 0, 0u64.wrapping_sub(Self::K1)], length: 0, rest: [0; 32] }
    }
}

impl Xxh64 {
    const K1: u64 = 0x9E37_79B1_85EB_CA87;
    const K2: u64 = 0xC2B2_AE3D_27D4_EB4F;
    const K3: u64 = 0x1656_67B1_9E37_79F9;
    const K4: u64 = 0x85EB_CA77_C2B2_AE63;
    const K5: u64 = 0x27D4_EB2F_1656_67C5;

    fn round(acc: u64, lane: u64) -> u64 {
        acc.wrapping_add(lane.wrapping_mul(Self::K2)).rotate_left(31).wrapping_mul(Self::K1)
    }

    fn whole(&mut self, data: &[u8]) {
        let mut lanes = self.lanes;
        for part in data.chunks_exact(32) {
            for (lane, value) in lanes.iter_mut().zip(part.chunks_exact(8)) {
                *lane = Self::round(*lane, u64::from_le_bytes(value.try_into().unwrap()));
            }
        }
        self.lanes = lanes;
    }

    /// The bytes added so far.
    pub fn length(&self) -> u64 {
        self.length
    }

    pub fn add(&mut self, data: &[u8]) {
        let held = (self.length % 32) as usize;
        self.length += data.len() as u64;
        let mut data = data;
        if held != 0 {
            let now = data.len().min(32 - held);
            self.rest[held..held + now].copy_from_slice(&data[..now]);
            data = &data[now..];
            if held + now < 32 {
                return;
            }
            let rest = self.rest;
            self.whole(&rest);
        }
        let whole = data.len() / 32 * 32;
        self.whole(&data[..whole]);
        self.rest[..data.len() - whole].copy_from_slice(&data[whole..]);
    }

    pub fn finish(&self) -> u64 {
        let mut acc = if self.length >= 32 {
            let v = self.lanes;
            let acc = v[0].rotate_left(1).wrapping_add(v[1].rotate_left(7)).wrapping_add(v[2].rotate_left(12)).wrapping_add(v[3].rotate_left(18));
            v.iter().fold(acc, |acc, value| (acc ^ Self::round(0, *value)).wrapping_mul(Self::K1).wrapping_add(Self::K4))
        } else {
            Self::K5
        };
        acc = acc.wrapping_add(self.length);
        let rest = &self.rest[..(self.length % 32) as usize];
        let (eights, rest) = rest.split_at(rest.len() / 8 * 8);
        for eight in eights.chunks_exact(8) {
            acc = (acc ^ Self::round(0, u64::from_le_bytes(eight.try_into().unwrap()))).rotate_left(27).wrapping_mul(Self::K1).wrapping_add(Self::K4);
        }
        let (four, ones) = rest.split_at(rest.len() / 4 * 4);
        if let Ok(four) = four.try_into() {
            acc = (acc ^ u64::from(u32::from_le_bytes(four)).wrapping_mul(Self::K1)).rotate_left(23).wrapping_mul(Self::K2).wrapping_add(Self::K3);
        }
        for one in ones {
            acc = (acc ^ u64::from(*one).wrapping_mul(Self::K5)).rotate_left(11).wrapping_mul(Self::K1);
        }
        acc ^= acc >> 33;
        acc = acc.wrapping_mul(Self::K2);
        acc ^= acc >> 29;
        acc = acc.wrapping_mul(Self::K3);
        acc ^= acc >> 32;
        acc
    }
}

/// The hash texture packs name an indexed texture's palette by: xxh64 of the entries from the lowest to the highest
/// index its level 0 uses (texture_pack.cpp's texture_pack_tlut_hash).
fn palette_hash(format: Format, level0: &[u8], palette: &[u8]) -> u64 {
    let (mut lo, mut hi) = (u32::MAX, 0u32);
    let mut see = |v: u32| {
        lo = lo.min(v);
        hi = hi.max(v);
    };
    match format {
        Format::C4 => level0.iter().for_each(|b| {
            see((b >> 4) as u32);
            see((b & 0xF) as u32);
        }),
        Format::C8 => level0.iter().for_each(|b| see(*b as u32)),
        Format::C14x2 => level0.chunks_exact(2).for_each(|p| see((u16::from_be_bytes([p[0], p[1]]) & 0x3FFF) as u32)),
        _ => return 0,
    }
    if lo > hi {
        return 0;
    }
    let (start, end) = (lo as usize * 2, (hi as usize + 1) * 2);
    if end > palette.len() {
        // The renderer read entries past the palette's end from whatever followed it; cooked, they hash as zeros.
        let mut padded = palette[start.min(palette.len())..].to_vec();
        padded.resize(end - start, 0);
        return xxh64(&padded);
    }
    xxh64(&palette[start..end])
}

/// The levels a disc image holds (at most `image.levels`, the full chain and what its bytes cover).
pub fn held_levels(image: &Image) -> u32 {
    let mut chain = 1;
    while chain < 32 && ((image.width >> chain) | (image.height >> chain)) != 0 {
        chain += 1;
    }
    let wanted = image.levels.clamp(1, chain.min(MAX_LEVELS));
    let mut levels = 0;
    let mut used = 0usize;
    while levels < wanted {
        let bytes = image.format.level_bytes((image.width >> levels).max(1), (image.height >> levels).max(1));
        if used + bytes > image.data.len() {
            break;
        }
        used += bytes;
        levels += 1;
    }
    levels
}

fn texel_count(width: u32, height: u32) -> Result<usize> {
    let count = u64::from(width) * u64::from(height);
    if width == 0 || height == 0 || count > (u32::MAX as u64 - HEADER as u64) / 4 {
        bail!("a {width}x{height} image exceeds the native texture block");
    }
    Ok(count as usize)
}

/// The texture record of a disc image.
pub fn cook(image: &Image) -> Result<Vec<u8>> {
    let cook = || cook_with(image, LAYOUT_L8, true);
    if !known::importing() {
        return cook();
    }
    match known::of(Key::Cooked(source_hash(image)), || Ok(Made::Cooked(cook()?.into())))? {
        Made::Cooked(record) => Ok(record.to_vec()),
        _ => cook(),
    }
}

/// The hash of all that an image's record is made from.
fn source_hash(image: &Image) -> u64 {
    let mut hash = Xxh64::default();
    for n in [image.format as u32, image.width, image.height, image.levels] {
        hash.add(&n.to_le_bytes());
    }
    let levels: usize = (0..held_levels(image)).map(|l| image.format.level_bytes((image.width >> l).max(1), (image.height >> l).max(1))).sum();
    // What it lacks says as much as what it has: the colours past a palette's end are clear, and a level cut off is none.
    let (palette, format) = image.palette.map_or((&[][..], 0), |(bytes, format)| (bytes, 1 + format as u32));
    for part in [&image.data[..levels.min(image.data.len())], palette] {
        hash.add(&(part.len() as u64).to_le_bytes());
        hash.add(part);
    }
    hash.add(&format.to_le_bytes());
    hash.finish()
}

/// A texture the game's normal-mapped objects (NormalMapBase) read as a normal map whose channels they swap: named with
/// "Zormal" (a model's texture, or a separate file).
pub fn is_swapped_normal_map(name: &str) -> bool {
    name.contains("Zormal")
}

/// The normal map final (P-190): each RGBA8 texel's normal, x in alpha, y in blue and z in green (each 128 less, in
/// 128ths), written as 0, y, z, x in 127ths about 128, every level; the game read the old copy's texels this way at each
/// actor's start (NormalMapBase::swapColorGB). A record in another layout is left as it is, as the game left it.
pub fn swap_normal_map(record: &mut [u8]) {
    if record.len() < HEADER || record[28] != LAYOUT_RGBA8 {
        return;
    }
    let word = |at: usize| u32::from_le_bytes(record[at..at + 4].try_into().unwrap());
    let (width, height, levels) = (word(16), word(20), word(24));
    let unit = |v: u8| ((128.0f32 + 127.0f32 * (((i32::from(v) - 128) as i8) as f32 / 128.0f32)) as i32) as u8;
    let mut at = HEADER;
    for level in 0..levels {
        let texels = ((width >> level).max(1) * (height >> level).max(1)) as usize;
        for t in record.get_mut(at..at + texels * 4).into_iter().flat_map(|l| l.chunks_exact_mut(4)) {
            let (x, y, z) = (t[3], t[2], t[1]);
            t.copy_from_slice(&[0, unit(y), unit(z), unit(x)]);
        }
        at += texels * 4;
    }
}

/// The record of one sheet of a font in at least layout `wider`: glyphs read it at its own size, so one level.
pub fn cook_sheet(image: &Image, wider: u8) -> Result<Vec<u8>> {
    cook_with(image, wider, false)
}

/// The first level of a disc image without a palette, as RGBA texels.
pub fn texels(image: &Image) -> Result<Vec<[u8; 4]>> {
    let count = texel_count(image.width, image.height)?;
    if image.format.indexed() || held_levels(image) == 0 {
        bail!("a {}x{} {:?} image without its first level, or with a palette", image.width, image.height, image.format);
    }
    let mut out = vec![[0u8; 4]; count];
    decode_level(image, image.data, image.width, image.height, &[], &mut out);
    Ok(out)
}

/// The record of a font sheet made into distance fields (cook::distance): one level, L8 with one field, LA8 with two.
/// It was never a disc image, so no texture pack names it.
pub fn field_record(width: u32, height: u32, two: bool, texels: Vec<[u8; 4]>) -> Result<Vec<u8>> {
    texel_count(width, height)?;
    let layout = if two { LAYOUT_LA8 } else { LAYOUT_L8 };
    record_of(width, height, MADE, 0, layout, [0, 0], &[], &[texels])
}

/// How wide a layout's texels are (L8 < LA8 < RGBA8).
fn rank(layout: u8) -> u8 {
    match layout {
        LAYOUT_L8 => 0,
        LAYOUT_LA8 => 1,
        _ => 2,
    }
}

/// The layout a font sheet's record takes (a font's sheets share the widest of theirs).
pub fn sheet_layout(image: &Image) -> Result<u8> {
    Ok(cook_sheet(image, LAYOUT_L8)?[28])
}

/// What a level 0 holds, as a number: its size and its texels, whatever file or name it came from.
pub fn texels_hash(width: u32, height: u32, texels: &[[u8; 4]]) -> u64 {
    let mut bytes = Vec::with_capacity(8 + texels.len() * 4);
    bytes.extend(width.to_le_bytes());
    bytes.extend(height.to_le_bytes());
    bytes.extend(texels.iter().flatten());
    xxh64(&bytes)
}

/// What a model's surface is known by in the part its image has (materials_table.rs `signature`): the same number on
/// every device, whatever block form its GPU samples. An opaque CMPR image counts as its BC1 blocks show it, the form
/// data/materials.tsv was reviewed in; its record holds BC7 on a computer and ASTC on a phone, each of which shows other
/// texels by a few 255ths. Every other image counts as its record holds it (`record`: the image's own, a normal map's
/// after swap_normal_map).
pub fn surface_hash(image: &Image, record: &[u8]) -> Result<u64> {
    if image.format != Format::Cmpr {
        let (width, height, texels) = record_level0(record).context("a texture record without its first level")?;
        return Ok(texels_hash(width, height, &texels));
    }
    if !known::importing() {
        return shown_hash(image);
    }
    match known::of(Key::Surface(source_hash(image)), || Ok(Made::Surface(shown_hash(image)?)))? {
        Made::Surface(hash) => Ok(hash),
        _ => shown_hash(image),
    }
}

/// `surface_hash` of a CMPR image.
fn shown_hash(image: &Image) -> Result<u64> {
    let (levels, filtered) = source_levels(image)?;
    if let Some(blocks) = opaque_blocks(image, filtered) {
        let first: Vec<u8> = blocks[..record_level_bytes(image.width, image.height, LAYOUT_BC1)].chunks_exact(block_forms::BC1_BLOCK).flat_map(block_forms::to_bc1).collect();
        let shown = block_texels(LAYOUT_BC1, &first, image.width, image.height).context("a level's BC1 blocks")?;
        return Ok(texels_hash(image.width, image.height, &shown));
    }
    Ok(texels_hash(image.width, image.height, &levels[0]))
}

/// The image's own levels as RGBA texels, and whether one of them lost a checker of two colours.
fn source_levels(image: &Image) -> Result<(Vec<Vec<[u8; 4]>>, bool)> {
    texel_count(image.width, image.height)?;
    let levels = held_levels(image);
    if levels == 0 {
        bail!("a {}x{} {:?} texture whose file holds less than its first level", image.width, image.height, image.format);
    }
    let mut palette = Vec::new();
    if image.format.indexed() {
        let Some((bytes, format)) = image.palette else { bail!("a colour-indexed texture without its palette") };
        let entries = image.format.palette_entries();
        palette = (0..entries)
            .map(|e| if e * 2 + 1 < bytes.len() { colour(be16(bytes, e * 2), format) } else { [0, 0, 0, 0] })
            .collect();
    }
    let mut texels: Vec<Vec<[u8; 4]>> = Vec::with_capacity(levels as usize);
    let mut at = 0usize;
    for l in 0..levels {
        let (w, h) = ((image.width >> l).max(1), (image.height >> l).max(1));
        let mut out = vec![[0u8; 4]; (w * h) as usize];
        decode_level(image, &image.data[at..], w, h, &palette, &mut out);
        at += image.format.level_bytes(w, h);
        texels.push(out);
    }
    // A level stippled into a checker of two colours, or with one over its detail, loses it here, once.
    let mut filtered = false;
    for (l, level) in texels.iter_mut().enumerate() {
        let (w, h) = ((image.width >> l).max(1) as usize, (image.height >> l).max(1) as usize);
        filtered |= flatten_texel_checker(level, w, h) || remove_texel_checker(level, w, h);
    }
    Ok((texels, filtered))
}

/// Every level of a CMPR image as the disc's blocks, when they can stay blocks: whole ones, opaque, no checker taken out.
fn opaque_blocks(image: &Image, filtered: bool) -> Option<Vec<u8>> {
    if filtered || image.format != Format::Cmpr || image.width % 4 != 0 || image.height % 4 != 0 {
        return None;
    }
    let (mut blocks, mut at) = (Vec::new(), 0usize);
    for l in 0..held_levels(image) {
        let (w, h) = ((image.width >> l).max(1), (image.height >> l).max(1));
        cmpr_blocks(&image.data[at..], w, h, &mut blocks);
        at += image.format.level_bytes(w, h);
    }
    blocks_opaque(&blocks).then_some(blocks)
}

fn cook_with(image: &Image, wider: u8, minified: bool) -> Result<Vec<u8>> {
    let (mut texels, filtered) = source_levels(image)?;
    let levels = held_levels(image);
    // An image of one level: its lower levels, made in linear light (add_generated_levels), whatever its format and size.
    // Original draws keep to the first level; Enhanced and Ray Traced sample the chain (draw_walker.cpp keeps_first_level).
    let generate = minified && levels == 1 && image.width.max(image.height) > 1;
    if generate {
        add_generated_levels(&mut texels, image.width, image.height, level_mix(image.format));
    }
    let fits = fitting_layout(&texels);
    let form = block_forms::device_form();
    // CMPR stays in blocks in the form the device's GPU samples: opaque, whole blocks. A computer's BC7 is encoded from
    // the decoded texels, every level alike; BC1 and ASTC carry the disc's blocks over.
    let mut blocks = Vec::new();
    let bc7 = form == BlockForm::Bc7
        && image.format == Format::Cmpr
        && image.width % 4 == 0
        && image.height % 4 == 0
        && texels.iter().flatten().all(|t| t[3] == 255);
    if bc7 {
        for (l, level) in texels.iter().enumerate() {
            block_forms::bc7_blocks(level, (image.width >> l).max(1) as usize, (image.height >> l).max(1) as usize, &mut blocks);
        }
    } else if form != BlockForm::Bc7 {
        blocks = opaque_blocks(image, filtered).unwrap_or_default();
    }
    let layout = if bc7 {
        LAYOUT_BC7
    } else if !blocks.is_empty() {
        let mut made = Vec::new();
        for l in levels..texels.len() as u32 {
            encode_blocks(&texels[l as usize], (image.width >> l).max(1) as usize, (image.height >> l).max(1) as usize, &mut made);
        }
        let (layout, formed) = formed_blocks(form, &blocks, &made);
        blocks = formed;
        layout
    } else if rank(wider) > rank(fits) {
        wider
    } else {
        fits
    };
    let flags = if generate { GENERATED_LEVELS } else { 0 };
    // Its image id groups a model's draws by image (Model.cpp); its name, which packs replace it by, comes from what holds
    // it (name_record).
    let image_id = xxh64(&image.data[..image.format.level_bytes(image.width, image.height)]);
    record_of(image.width, image.height, image.format as u8, flags, layout, [image_id, 0], &blocks, &texels)
}

/// The record of a picture the importer makes itself for a computer's tracer (finished.rs): every level, in BC7. Its
/// sides are whole blocks. Its image id is its texels' hash, so that two of the same are one; it has no name, so no
/// pack replaces it and no dump writes it (texture_store.cpp takes a made record for none of the game's).
pub fn made_record(width: u32, height: u32, level0: Vec<[u8; 4]>) -> Result<Vec<u8>> {
    made_by(width, height, level0, LevelMix::Colour)
}

/// A record's picture again, its levels changed (undither.rs): in BC7, as `made_record` lays one, and with the levels the
/// record had, so that hand-drawn ones stay.
pub fn again_record(record: &[u8], levels: &[Vec<[u8; 4]>]) -> Result<Vec<u8>> {
    if !is_record(record) {
        bail!("no texture record");
    }
    let [width, height] = [16, 20].map(|at| u32::from_le_bytes([record[at], record[at + 1], record[at + 2], record[at + 3]]));
    let sizes = |l: usize| [width, height].map(|n| (n >> l).max(1) as usize);
    if width % 4 != 0 || height % 4 != 0 || levels.is_empty() || levels.iter().enumerate().any(|(l, t)| t.len() != sizes(l)[0] * sizes(l)[1]) {
        bail!("a picture of {width}x{height} with {} levels", levels.len());
    }
    let mut id = [&width.to_le_bytes()[..], &height.to_le_bytes()].concat();
    let mut blocks = Vec::new();
    for (l, level) in levels.iter().enumerate() {
        id.extend_from_slice(level.as_flattened());
        block_forms::bc7_blocks(level, sizes(l)[0], sizes(l)[1], &mut blocks);
    }
    record_of(width, height, MADE, record[30] & GENERATED_LEVELS, LAYOUT_BC7, [xxh64(&id), 0], &blocks, levels)
}

/// `made_record` for a picture whose colour is light and whose alpha is a height (lava_picture.rs): each level's light is
/// the mean of the light under it, whatever the height says, so that a lava gives the same light near and far.
pub fn glow_record(width: u32, height: u32, level0: Vec<[u8; 4]>) -> Result<Vec<u8>> {
    made_by(width, height, level0, LevelMix::Apart)
}

fn made_by(width: u32, height: u32, level0: Vec<[u8; 4]>, mix: LevelMix) -> Result<Vec<u8>> {
    if width % 4 != 0 || height % 4 != 0 || level0.len() != (width as usize) * (height as usize) {
        bail!("a made picture of {width}x{height} and {} texels", level0.len());
    }
    let id = xxh64(&[&width.to_le_bytes()[..], &height.to_le_bytes(), level0.as_flattened()].concat());
    let mut texels = vec![level0];
    add_generated_levels(&mut texels, width, height, mix);
    let mut blocks = Vec::new();
    for (l, level) in texels.iter().enumerate() {
        block_forms::bc7_blocks(level, (width >> l).max(1) as usize, (height >> l).max(1) as usize, &mut blocks);
    }
    record_of(width, height, MADE, GENERATED_LEVELS, LAYOUT_BC7, [id, 0], &blocks, &texels)
}

/// The disc's CMPR blocks and the cook's own BC1 blocks (of levels it made, after them) in a block form: the record's
/// layout and its blocks.
fn formed_blocks(form: BlockForm, cmpr: &[u8], made: &[u8]) -> (u8, Vec<u8>) {
    match form {
        BlockForm::Bc1 => {
            let mut out = Vec::with_capacity(cmpr.len() + made.len());
            for b in cmpr.chunks_exact(block_forms::BC1_BLOCK) {
                out.extend_from_slice(&block_forms::to_bc1(b));
            }
            out.extend_from_slice(made);
            (LAYOUT_BC1, out)
        }
        BlockForm::Astc => {
            let mut out = Vec::with_capacity((cmpr.len() + made.len()) * 2);
            for b in cmpr.chunks_exact(block_forms::BC1_BLOCK) {
                out.extend_from_slice(&block_forms::to_astc(b, Source::Cmpr));
            }
            for b in made.chunks_exact(block_forms::BC1_BLOCK) {
                out.extend_from_slice(&block_forms::to_astc(b, Source::Bc1));
            }
            (LAYOUT_ASTC4, out)
        }
        BlockForm::Bc7 => {
            let mut out = Vec::with_capacity((cmpr.len() + made.len()) * 2);
            for b in cmpr.chunks_exact(block_forms::BC1_BLOCK) {
                out.extend_from_slice(&block_forms::to_bc7(&block_forms::cmpr_texels(b)));
            }
            for b in made.chunks_exact(block_forms::BC1_BLOCK) {
                out.extend_from_slice(&block_forms::to_bc7(&block_forms::bc1_texels(b)));
            }
            (LAYOUT_BC7, out)
        }
    }
}

/// Where a record keeps its image id and its name's hash (nebula_cooked_texture.h).
pub const IMAGE_ID_AT: usize = 32;
/// The byte that names the disc's format; MADE for a picture the importer made.
pub const FORMAT_AT: usize = 29;
const NAME_HASH_AT: usize = 40;

/// A texture's name as packs and the dump name it, hashed: FNV-1a 64 of its bytes in ASCII lower case (the game's
/// galaxy::textures::name_hash).
pub fn name_hash(name: &str) -> u64 {
    let mut h = 0xcbf2_9ce4_8422_2325u64;
    for b in name.bytes() {
        h ^= u64::from(b.to_ascii_lowercase());
        h = h.wrapping_mul(0x0000_0100_0000_01b3);
    }
    h
}

/// A row of the store's texture names (NebulaData/TextureNames.tsv): the name, the image id, the hash of the palette
/// entries the source image used (0 for one without a palette: how a Dolphin pack's file names one), its size and source
/// format.
#[derive(Clone, Debug, PartialEq, Eq, PartialOrd, Ord)]
pub struct NameRow {
    pub name: String,
    /// The file that holds it, as the store names it (the category of a pack's texture comes from it).
    pub file: String,
    pub image_id: u64,
    pub palette: u64,
    pub width: u32,
    pub height: u32,
    pub format: u8,
}

/// Where the store keeps the names table.
pub const NAMES_PATH: &str = "NebulaData/TextureNames.tsv";

thread_local! {
    static NAMING_FILE: std::cell::RefCell<String> = const { std::cell::RefCell::new(String::new()) };
}

/// While it lives, the file being cooked on this thread, for the names table (a member of an archive inside its own).
pub struct NamingFile(String);

impl NamingFile {
    pub fn set(path: &str) -> NamingFile {
        NamingFile(NAMING_FILE.with(|f| std::mem::replace(&mut *f.borrow_mut(), path.to_string())))
    }
}

impl Drop for NamingFile {
    fn drop(&mut self) {
        NAMING_FILE.with(|f| *f.borrow_mut() = std::mem::take(&mut self.0));
    }
}

/// The file being cooked on this thread (see NamingFile; empty when none is).
pub fn naming_file() -> String {
    NAMING_FILE.with(|f| f.borrow().clone())
}

/// Set while a store is cooked: every named record's row.
pub static NAMES: std::sync::Mutex<Option<Vec<NameRow>>> = std::sync::Mutex::new(None);

/// Names a record by what holds it: `<model stem>/<texture>` for a model's texture, `<file stem>` for a texture file.
/// `palette`: source_palette_hash of its source. A record the game makes (no source) keeps no name.
pub fn name_record(record: &mut [u8], name: &str, palette: u64) {
    if !is_record(record) || record[29] == MADE || name.is_empty() {
        return;
    }
    record[NAME_HASH_AT..NAME_HASH_AT + 8].copy_from_slice(&name_hash(name).to_le_bytes());
    if let Some(rows) = NAMES.lock().unwrap_or_else(|e| e.into_inner()).as_mut() {
        rows.push(NameRow {
            name: name.to_string(),
            file: NAMING_FILE.with(|f| f.borrow().clone()),
            image_id: u64::from_le_bytes(record[IMAGE_ID_AT..IMAGE_ID_AT + 8].try_into().unwrap()),
            palette,
            width: u32::from_le_bytes(record[16..20].try_into().unwrap()),
            height: u32::from_le_bytes(record[20..24].try_into().unwrap()),
            format: record[29],
        });
    }
}

/// The hash of the palette entries a colour-indexed image uses, as a Dolphin pack's file names it; 0 for the others.
pub fn source_palette_hash(image: &Image) -> u64 {
    let level0 = &image.data[..image.format.level_bytes(image.width, image.height).min(image.data.len())];
    image.palette.map_or(0, |(bytes, _)| palette_hash(image.format, level0, bytes))
}

/// The names table as the store keeps it: sorted, one row a line.
pub fn names_table(rows: &mut Vec<NameRow>) -> Vec<u8> {
    rows.sort();
    rows.dedup();
    let mut out = String::from("name\timage\tpalette\twidth\theight\tformat\tfile\n");
    for r in rows.iter() {
        out.push_str(&format!("{}\t{:016x}\t{:016x}\t{}\t{}\t{}\t{}\n", r.name, r.image_id, r.palette, r.width, r.height, r.format, r.file));
    }
    out.into_bytes()
}

/// The record of an image that was never in a disc format (a mod's PNG): its levels as they are.
pub fn cook_rgba(width: u32, height: u32, rgba: &[u8]) -> Result<Vec<u8>> {
    let pixels = texel_count(width, height)?;
    if rgba.len() != pixels * 4 { bail!("the RGBA image length does not match its dimensions"); }
    let mut texels = vec![rgba.chunks_exact(4).map(|p| [p[0], p[1], p[2], p[3]]).collect::<Vec<_>>()];
    let generate = width.max(height) > 1;
    if generate {
        add_generated_levels(&mut texels, width, height, LevelMix::Colour);
    }
    let layout = fitting_layout(&texels);
    let flags = if generate { GENERATED_LEVELS } else { 0 };
    record_of(width, height, Format::Rgba8 as u8, flags, layout, [xxh64(rgba), 0], &[], &texels)
}

/// How a made level mixes its texels.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum LevelMix {
    /// Colour in linear light weighted by alpha (premultiplied), alpha as it is.
    Colour,
    /// Colour in linear light, alpha as it is, neither weighted by the other: a light with a height beside it.
    Apart,
    /// Every channel as it is and alike: an intensity image (I4, I8), whose one value is its colour and its alpha both.
    Value,
}

fn level_mix(format: Format) -> LevelMix {
    if matches!(format, Format::I4 | Format::I8) {
        LevelMix::Value
    } else {
        LevelMix::Colour
    }
}

/// The Kaiser window's shape and the filter's half width in lobes of the smaller level (NVIDIA Texture Tools' mipmap
/// filter: alpha 4, width 3).
const KAISER_BETA: f64 = 4.0;
const KAISER_LOBES: f64 = 3.0;

/// The zeroth modified Bessel function of the first kind, by its series.
fn bessel_i0(x: f64) -> f64 {
    let (mut sum, mut term, mut k) = (1.0f64, 1.0f64, 1.0f64);
    while term > sum * 1e-12 {
        term *= (x / (2.0 * k)) * (x / (2.0 * k));
        sum += term;
        k += 1.0;
    }
    sum
}

/// The filter at `x` smaller-level texels from a texel's middle: sinc under a Kaiser window `KAISER_LOBES` wide.
fn kaiser_sinc(x: f64) -> f64 {
    let t = x / KAISER_LOBES;
    if t.abs() >= 1.0 {
        return 0.0;
    }
    let sinc = if x.abs() < 1e-9 { 1.0 } else { (std::f64::consts::PI * x).sin() / (std::f64::consts::PI * x) };
    sinc * bessel_i0(KAISER_BETA * (1.0 - t * t).sqrt()) / bessel_i0(KAISER_BETA)
}

/// Each texel of a row `to` long from a row `from` long: its first source texel and its weights (summing to 1), the
/// source's edge repeated past its ends.
fn kaiser_taps(from: usize, to: usize) -> Vec<(isize, Vec<f32>)> {
    let scale = from as f64 / to as f64;
    (0..to)
        .map(|x| {
            let centre = (x as f64 + 0.5) * scale - 0.5;
            let reach = KAISER_LOBES * scale;
            let first = (centre - reach).ceil() as isize;
            let last = (centre + reach).floor() as isize;
            let mut weights: Vec<f64> = (first..=last).map(|s| kaiser_sinc((s as f64 - centre) / scale)).collect();
            let sum: f64 = weights.iter().sum();
            for w in &mut weights {
                *w /= sum;
            }
            (first, weights.into_iter().map(|w| w as f32).collect())
        })
        .collect()
}

/// A level's texels in the mix's space: premultiplied linear colour, alpha, and the linear colour without alpha (for a
/// made texel that keeps no alpha), or the four values as they are.
type MixTexel = [f32; 8];

fn to_mix(t: [u8; 4], mix: LevelMix, curve: &SrgbCurve) -> MixTexel {
    match mix {
        LevelMix::Colour => {
            let a = t[3] as f32 / 255.0;
            let c = [curve.to_linear[t[0] as usize], curve.to_linear[t[1] as usize], curve.to_linear[t[2] as usize]];
            [c[0] * a, c[1] * a, c[2] * a, a, c[0], c[1], c[2], 0.0]
        }
        LevelMix::Apart => {
            // In the channels the filter does not hold within the alpha.
            let [r, g, b] = [t[0], t[1], t[2]].map(|v| curve.to_linear[usize::from(v)]);
            [0.0, 0.0, 0.0, f32::from(t[3]) / 255.0, r, g, b, 0.0]
        }
        LevelMix::Value => [t[0] as f32 / 255.0, t[1] as f32 / 255.0, t[2] as f32 / 255.0, t[3] as f32 / 255.0, 0.0, 0.0, 0.0, 0.0],
    }
}

fn from_mix(p: &MixTexel, mix: LevelMix, curve: &SrgbCurve) -> [u8; 4] {
    let byte = |v: f32| (v.clamp(0.0, 1.0) * 255.0).round() as u8;
    match mix {
        LevelMix::Colour => {
            let a = p[3].clamp(0.0, 1.0);
            // Below half a 255th of alpha the premultiplied colour holds nothing: the colour without alpha stands.
            let c = if a * 255.0 >= 0.5 { [p[0] / a, p[1] / a, p[2] / a] } else { [p[4], p[5], p[6]] };
            let srgb = |v: f32| curve.srgb(v).round().clamp(0.0, 255.0) as u8;
            [srgb(c[0]), srgb(c[1]), srgb(c[2]), byte(a)]
        }
        LevelMix::Apart => {
            let srgb = |v: f32| curve.srgb(v).round().clamp(0.0, 255.0) as u8;
            [srgb(p[4]), srgb(p[5]), srgb(p[6]), byte(p[3])]
        }
        LevelMix::Value => [byte(p[0]), byte(p[1]), byte(p[2]), byte(p[3])],
    }
}

/// One level smaller in the mix's space: the Kaiser-windowed sinc across, then down. Ringing past the values a texel can
/// hold is cut (premultiplied colour within its alpha). `row` gives a row of the larger level, each once and in turn: of
/// a large picture no more is held than the rows a texel is made of.
fn kaiser_level(row: &mut dyn FnMut(usize, &mut [MixTexel]), (sw, sh): (usize, usize), (w, h): (usize, usize)) -> Vec<MixTexel> {
    let across = kaiser_taps(sw, w);
    let down = kaiser_taps(sh, h);
    let mut source = vec![[0f32; 8]; sw];
    // The rows of the larger level, already across: row s at s % rows.
    let rows = down.iter().map(|(_, weights)| weights.len()).max().unwrap_or(1);
    let mut wide = vec![[0f32; 8]; w * rows];
    let mut read = 0;
    let mut out = vec![[0f32; 8]; w * h];
    for (y, (first, weights)) in down.iter().enumerate() {
        let last = (first + weights.len() as isize - 1).clamp(0, sh as isize - 1) as usize;
        while read <= last {
            row(read, &mut source);
            for (x, (first, weights)) in across.iter().enumerate() {
                let mut sum = [0f32; 8];
                for (k, &wt) in weights.iter().enumerate() {
                    let s = (first + k as isize).clamp(0, sw as isize - 1) as usize;
                    let t = &source[s];
                    for c in 0..8 {
                        sum[c] += wt * t[c];
                    }
                }
                wide[read % rows * w + x] = sum;
            }
            read += 1;
        }
        for x in 0..w {
            let mut sum = [0f32; 8];
            for (k, &wt) in weights.iter().enumerate() {
                let s = (first + k as isize).clamp(0, sh as isize - 1) as usize;
                let t = &wide[s % rows * w + x];
                for c in 0..8 {
                    sum[c] += wt * t[c];
                }
            }
            let a = sum[3].clamp(0.0, 1.0);
            sum[3] = a;
            for c in 0..3 {
                sum[c] = sum[c].clamp(0.0, a.max(if a == 0.0 { 1.0 } else { a }));
            }
            for v in &mut sum[4..7] {
                *v = v.clamp(0.0, 1.0);
            }
            out[y * w + x] = sum;
        }
    }
    out
}

/// The levels below the first, each a half of the one above (at least a texel), to 1x1: filtered from the one above in
/// linear light (kaiser_level), the chain kept in floats so no level is rounded twice.
fn add_generated_levels(texels: &mut Vec<Vec<[u8; 4]>>, width: u32, height: u32, mix: LevelMix) {
    let curve = srgb_curve();
    let chain = 32 - width.max(height).leading_zeros();
    let mut level: Vec<MixTexel> = Vec::new();
    let mut size = (width as usize, height as usize);
    for l in 1..chain.min(MAX_LEVELS) {
        let next = (((width >> l).max(1)) as usize, ((height >> l).max(1)) as usize);
        let from = |y: usize| y * size.0..(y + 1) * size.0;
        level = if l == 1 {
            let first = &texels[0];
            kaiser_level(&mut |y, row| row.iter_mut().zip(&first[from(y)]).for_each(|(to, &t)| *to = to_mix(t, mix, curve)), size, next)
        } else {
            kaiser_level(&mut |y, row| row.copy_from_slice(&level[from(y)]), size, next)
        };
        texels.push(level.iter().map(|p| from_mix(p, mix, curve)).collect());
        size = next;
    }
}

fn fitting_layout(texels: &[Vec<[u8; 4]>]) -> u8 {
    let all = texels.iter().flatten();
    if all.clone().all(|t| t[0] == t[1] && t[1] == t[2] && t[2] == t[3]) {
        LAYOUT_L8
    } else if all.clone().all(|t| t[0] == t[1] && t[1] == t[2]) {
        LAYOUT_LA8
    } else {
        LAYOUT_RGBA8
    }
}

#[allow(clippy::too_many_arguments)]
fn record_of(width: u32, height: u32, format: u8, flags: u8, layout: u8, hashes: [u64; 2], blocks: &[u8], texels: &[Vec<[u8; 4]>]) -> Result<Vec<u8>> {
    // Its own size and no more: a finished picture's record is held to the import's end.
    let each = if layout == LAYOUT_L8 { 1 } else if layout == LAYOUT_LA8 { 2 } else { 4 };
    let own = if is_block_layout(layout) { 0 } else { each * texels.iter().map(Vec::len).sum::<usize>() };
    let mut record = Vec::with_capacity(HEADER + blocks.len() + own);
    record.extend_from_slice(MAGIC);
    record.extend_from_slice(&VERSION.to_le_bytes());
    record.extend_from_slice(&0u32.to_le_bytes()); // size, below
    record.extend_from_slice(&width.to_le_bytes());
    record.extend_from_slice(&height.to_le_bytes());
    record.extend_from_slice(&(texels.len() as u32).to_le_bytes());
    record.push(layout);
    record.push(format);
    record.push(flags);
    record.push(0);
    record.extend_from_slice(&hashes[0].to_le_bytes());
    record.extend_from_slice(&hashes[1].to_le_bytes());
    record.resize(HEADER, 0);
    record.extend_from_slice(blocks);
    for level in texels.iter().filter(|_| !is_block_layout(layout)) {
        for t in level {
            match layout {
                LAYOUT_L8 => record.push(t[0]),
                LAYOUT_LA8 => record.extend_from_slice(&[t[0], t[3]]),
                _ => record.extend_from_slice(t),
            }
        }
    }
    let size = u32::try_from(record.len()).map_err(|_| anyhow::anyhow!("native texture block exceeds u32 byte offsets"))?;
    record[12..16].copy_from_slice(&size.to_le_bytes());
    // Decided once here: the run time reads the bit and judges no cooked record (P-059).
    if flags & GENERATED_LEVELS == 0 && authored_levels(&record) {
        record[30] |= AUTHORED_LEVELS;
    }
    Ok(record)
}

/// A record's own levels were drawn by hand (nebula_cooked_texture.h NEBULA_TEXTURE_AUTHORED_LEVELS).
const AUTHORED_LEVELS: u8 = 2;
/// 255ths between a level and every box-filtered copy of the first that mark it drawn by hand (texture_store.h
/// kAuthoredLevelsChange).
const AUTHORED_LEVELS_CHANGE: f64 = 8.0;

/// sRGB both ways as the runtime reads it (texture_store.cpp SrgbCurve): an 8-bit value to linear light, and linear light
/// to an sRGB value in 255ths from 4096 steps.
struct SrgbCurve {
    to_linear: [f32; 256],
    to_srgb: [f32; 4097],
}

fn srgb_curve() -> &'static SrgbCurve {
    static CURVE: std::sync::OnceLock<SrgbCurve> = std::sync::OnceLock::new();
    CURVE.get_or_init(|| {
        let mut curve = SrgbCurve { to_linear: [0.0; 256], to_srgb: [0.0; 4097] };
        for (c, out) in curve.to_linear.iter_mut().enumerate() {
            let v = c as f64 / 255.0;
            *out = (if v <= 0.04045 { v / 12.92 } else { ((v + 0.055) / 1.055).powf(2.4) }) as f32;
        }
        for (i, out) in curve.to_srgb.iter_mut().enumerate() {
            let v = i as f64 / 4096.0;
            *out = (255.0 * (if v <= 0.0031308 { v * 12.92 } else { 1.055 * v.powf(1.0 / 2.4) - 0.055 })) as f32;
        }
        curve
    })
}

impl SrgbCurve {
    fn srgb(&self, linear: f32) -> f32 {
        let at = linear.clamp(0.0, 1.0) * 4096.0;
        let i = (at as i32).min(4095) as usize;
        self.to_srgb[i] + (self.to_srgb[i + 1] - self.to_srgb[i]) * (at - i as f32)
    }
}

/// The bytes of one level of a record (nebula_cooked_texture.h nebula_texture_level_bytes).
fn record_level_bytes(width: u32, height: u32, layout: u8) -> usize {
    let (w, h) = (width as usize, height as usize);
    match layout {
        LAYOUT_BC1 => w.div_ceil(4) * h.div_ceil(4) * block_forms::BC1_BLOCK,
        LAYOUT_ASTC4 => w.div_ceil(4) * h.div_ceil(4) * block_forms::ASTC_BLOCK,
        LAYOUT_BC7 => w.div_ceil(4) * h.div_ceil(4) * block_forms::BC7_BLOCK,
        LAYOUT_L8 => w * h,
        LAYOUT_LA8 => w * h * 2,
        _ => w * h * 4,
    }
}

/// One level of a record as RGBA8, as the runtime reads it (texture_store.cpp detail::expand_record_level).
fn expand_record_level(layout: u8, src: &[u8], width: u32, height: u32) -> Vec<[u8; 4]> {
    let count = width as usize * height as usize;
    match layout {
        LAYOUT_L8 => src[..count].iter().map(|&l| [l, l, l, l]).collect(),
        LAYOUT_LA8 => src[..count * 2].chunks_exact(2).map(|p| [p[0], p[0], p[0], p[1]]).collect(),
        LAYOUT_BC1 | LAYOUT_ASTC4 | LAYOUT_BC7 => block_texels(layout, src, width, height).expect("a record's blocks"),
        _ => src[..count * 4].chunks_exact(4).map(|p| [p[0], p[1], p[2], p[3]]).collect(),
    }
}

/// Whether a record's levels were drawn by hand rather than made smaller from the first: the runtime's
/// detail::authored_levels (texture_store.cpp, where the reasons are written), step for step in the same float and double
/// arithmetic, so the two give the same answer for every record (galaxy_authored_levels_check runs both over a store).
/// Each level (while it holds 4 texels or more a side) is compared with the first made smaller by a box filter in sRGB
/// values or in linear light, straight or premultiplied, one-bit alpha kept or cut at half again; a level more than
/// AUTHORED_LEVELS_CHANGE 255ths from every copy in its mean colour (weighted by alpha) or mean alpha marks the record.
pub fn authored_levels(record: &[u8]) -> bool {
    let u32_at = |at: usize| u32::from_le_bytes([record[at], record[at + 1], record[at + 2], record[at + 3]]);
    let (width, height, levels, layout) = (u32_at(16), u32_at(20), u32_at(24), record[28]);
    if levels < 2 || width == 0 || height == 0 {
        return false;
    }
    let (mut w, mut h) = ((width >> 1).max(1), (height >> 1).max(1));
    if w.min(h) < 4 || width != w * 2 || height != h * 2 {
        return false;
    }
    let texels = &record[HEADER..];
    let first = expand_record_level(layout, texels, width, height);
    let one_bit = first.iter().all(|t| t[3] == 0 || t[3] == 255);
    let curve = srgb_curve();
    // The ways: sRGB values, sRGB premultiplied, linear light, linear premultiplied.
    let mut count = (w * h) as usize;
    let mut colour: [Vec<f32>; 4] = std::array::from_fn(|_| vec![0f32; count * 3]);
    let mut alpha = vec![0f32; count];
    for y in 0..h {
        for x in 0..w {
            let i = (y * w + x) as usize;
            let mut a_sum = 0f32;
            let mut sums = [[0f32; 3]; 4];
            for q in 0..4u32 {
                let t = first[((y * 2 + q / 2) * width + x * 2 + q % 2) as usize];
                let a = t[3] as f32 / 255.0;
                a_sum += a;
                for k in 0..3 {
                    let value = t[k] as f32;
                    let linear = curve.to_linear[t[k] as usize];
                    sums[0][k] += value;
                    sums[1][k] += value * a;
                    sums[2][k] += linear;
                    sums[3][k] += linear * a;
                }
            }
            alpha[i] = a_sum * 0.25;
            for way in 0..4 {
                for k in 0..3 {
                    colour[way][i * 3 + k] = sums[way][k] * 0.25;
                }
            }
        }
    }

    let mut level_at = record_level_bytes(width, height, layout);
    for l in 1..levels {
        if l > 1 {
            let (lw, lh) = ((width >> l).max(1), (height >> l).max(1));
            if lw.min(lh) < 4 || w != lw * 2 || h != lh * 2 {
                break;
            }
            // Halve in place: texel i is written after every texel it reads, and every later read is past it.
            let wu = w as usize;
            for y in 0..lh {
                for x in 0..lw {
                    let i = (y * lw + x) as usize;
                    let s = (y * 2 * w + x * 2) as usize;
                    alpha[i] = (alpha[s] + alpha[s + 1] + alpha[s + wu] + alpha[s + wu + 1]) * 0.25;
                    for c in colour.iter_mut() {
                        for k in 0..3 {
                            c[i * 3 + k] = (c[s * 3 + k] + c[(s + 1) * 3 + k] + c[(s + wu) * 3 + k] + c[(s + wu + 1) * 3 + k]) * 0.25;
                        }
                    }
                }
            }
            w = lw;
            h = lh;
            count = (w * h) as usize;
        }

        let level = expand_record_level(layout, &texels[level_at..], w, h);
        let mut drawn = [0f64; 4];
        for t in &level[..count] {
            drawn[0] += t[0] as f64 * t[3] as f64;
            drawn[1] += t[1] as f64 * t[3] as f64;
            drawn[2] += t[2] as f64 * t[3] as f64;
            drawn[3] += t[3] as f64;
        }
        for c in 0..3 {
            drawn[c] = if drawn[3] > 0.0 { drawn[c] / drawn[3] } else { 0.0 };
        }
        drawn[3] /= count as f64;

        let mut closest = f64::INFINITY;
        for (way, values) in colour.iter().enumerate() {
            let premultiplied = way == 1 || way == 3;
            let linear = way >= 2;
            for cut in 0..(if one_bit { 2 } else { 1 }) {
                let mut copy = [0f64; 4];
                for i in 0..count {
                    let a = alpha[i];
                    let weight = if cut != 0 { if a >= 0.5 { 255.0 } else { 0.0 } } else { a as f64 * 255.0 };
                    if weight == 0.0 {
                        continue;
                    }
                    for k in 0..3 {
                        let mut value = values[i * 3 + k];
                        if premultiplied {
                            value /= a;
                        }
                        copy[k] += weight * (if linear { curve.srgb(value) } else { value }) as f64;
                    }
                    copy[3] += weight;
                }
                for k in 0..3 {
                    copy[k] = if copy[3] > 0.0 { copy[k] / copy[3] } else { 0.0 };
                }
                copy[3] /= count as f64;
                let mut apart = 0f64;
                for k in 0..4 {
                    apart = apart.max((drawn[k] - copy[k]).abs());
                }
                closest = closest.min(apart);
            }
        }
        if closest > AUTHORED_LEVELS_CHANGE {
            return true;
        }
        level_at += record_level_bytes(w, h, layout);
    }
    false
}

/// An opaque level as four-colour blocks: end points along the block's main axis of colour.
fn encode_blocks(level: &[[u8; 4]], w: usize, h: usize, out: &mut Vec<u8>) {
    let to565 = |c: [f32; 3]| -> u16 {
        let q = |v: f32, max: f32| ((v / 255.0 * max + 0.5) as u16).min(max as u16);
        (q(c[0], 31.0) << 11) | (q(c[1], 63.0) << 5) | q(c[2], 31.0)
    };
    let from565 = |c: u16| -> [f32; 3] { [expand5(c >> 11) as f32, expand6(c >> 5) as f32, expand5(c) as f32] };
    for by in (0..h).step_by(4) {
        for bx in (0..w).step_by(4) {
            let mut texels = [[0f32; 3]; 16];
            let mut mean = [0f32; 3];
            for i in 0..16 {
                let t = level[(by + i / 4).min(h - 1) * w + (bx + i % 4).min(w - 1)];
                texels[i] = [t[0] as f32, t[1] as f32, t[2] as f32];
                for c in 0..3 {
                    mean[c] += texels[i][c] / 16.0;
                }
            }
            let mut cov = [0f32; 6];
            for t in &texels {
                let d = [t[0] - mean[0], t[1] - mean[1], t[2] - mean[2]];
                for (slot, (a, b)) in cov.iter_mut().zip([(0, 0), (0, 1), (0, 2), (1, 1), (1, 2), (2, 2)]) {
                    *slot += d[a] * d[b];
                }
            }
            let mut axis = [1f32, 1.0, 1.0];
            for _ in 0..4 {
                let next = [
                    cov[0] * axis[0] + cov[1] * axis[1] + cov[2] * axis[2],
                    cov[1] * axis[0] + cov[3] * axis[1] + cov[4] * axis[2],
                    cov[2] * axis[0] + cov[4] * axis[1] + cov[5] * axis[2],
                ];
                let scale = next.iter().fold(0f32, |m, v| m.max(v.abs()));
                if scale <= f32::EPSILON {
                    break;
                }
                axis = [next[0] / scale, next[1] / scale, next[2] / scale];
            }
            let along = |t: &[f32; 3]| t[0] * axis[0] + t[1] * axis[1] + t[2] * axis[2];
            let (mut low, mut high) = (texels[0], texels[0]);
            for t in &texels {
                if along(t) < along(&low) {
                    low = *t;
                }
                if along(t) > along(&high) {
                    high = *t;
                }
            }
            let (mut c0, mut c1) = (to565(high), to565(low));
            if c0 < c1 {
                std::mem::swap(&mut c0, &mut c1);
            }
            let mut indices = 0u32;
            if c0 != c1 {
                let (a, b) = (from565(c0), from565(c1));
                let palette = [
                    a,
                    b,
                    [(2.0 * a[0] + b[0]) / 3.0, (2.0 * a[1] + b[1]) / 3.0, (2.0 * a[2] + b[2]) / 3.0],
                    [(a[0] + 2.0 * b[0]) / 3.0, (a[1] + 2.0 * b[1]) / 3.0, (a[2] + 2.0 * b[2]) / 3.0],
                ];
                for (i, t) in texels.iter().enumerate() {
                    let distance = |p: &[f32; 3]| (t[0] - p[0]).powi(2) + (t[1] - p[1]).powi(2) + (t[2] - p[2]).powi(2);
                    let mut best = 0u32;
                    for (n, p) in palette.iter().enumerate() {
                        if distance(p) < distance(&palette[best as usize]) {
                            best = n as u32;
                        }
                    }
                    indices |= best << (2 * i);
                }
            }
            out.extend_from_slice(&c0.to_le_bytes());
            out.extend_from_slice(&c1.to_le_bytes());
            out.extend_from_slice(&indices.to_le_bytes());
        }
    }
}

/// Whether no block's texel takes the transparent colour of a three-colour block.
fn blocks_opaque(blocks: &[u8]) -> bool {
    blocks.chunks_exact(8).all(|b| {
        let (c0, c1) = (u16::from_le_bytes([b[0], b[1]]), u16::from_le_bytes([b[2], b[3]]));
        let indices = u32::from_le_bytes([b[4], b[5], b[6], b[7]]);
        c0 > c1 || indices & (indices >> 1) & 0x5555_5555 == 0
    })
}

/// A level of nothing but two colours in a checker becomes their mean.
fn flatten_texel_checker(p: &mut [[u8; 4]], w: usize, h: usize) -> bool {
    if w < 4 || h < 4 || p.len() < w * h || p[0] == p[1] {
        return false;
    }
    let (even, odd) = (p[0], p[1]);
    for y in 0..h {
        for x in 0..w {
            if p[y * w + x] != if (x + y) & 1 == 0 { even } else { odd } {
                return false;
            }
        }
    }
    let mut flat = [0u8; 4];
    for c in 0..4 {
        flat[c] = ((even[c] as u32 + odd[c] as u32 + 1) >> 1) as u8;
    }
    p[..w * h].fill(flat);
    true
}

/// A level whose detail is mostly a checker in one phase loses the checker: each colour channel less
/// its local amplitude (alpha stays).
fn remove_texel_checker(p: &mut [[u8; 4]], w: usize, h: usize) -> bool {
    let count = w * h;
    if w < 4 || h < 4 || p.len() < count {
        return false;
    }
    fn detail(p: &[[u8; 4]], w: usize, h: usize, x: usize, y: usize, value: &dyn Fn(&[u8; 4]) -> i32) -> i32 {
        let at = |x: usize, y: usize| value(&p[y * w + x]);
        let sum = at(x.saturating_sub(1), y) + at((x + 1).min(w - 1), y) + at(x, y.saturating_sub(1)) + at(x, (y + 1).min(h - 1));
        let d = 4 * at(x, y) - sum;
        if (x + y) & 1 == 0 { d } else { -d }
    }
    let luma = |t: &[u8; 4]| 54 * t[0] as i32 + 183 * t[1] as i32 + 19 * t[2] as i32;
    let (mut strong, mut phase) = (0usize, 0i64);
    for y in 0..h {
        for x in 0..w {
            let d = detail(p, w, h, x, y, &luma);
            if d >= 8 * 256 || d <= -8 * 256 {
                strong += 1;
                phase += if d > 0 { 1 } else { -1 };
            }
        }
    }
    if strong * 5 < count || (phase.unsigned_abs() as usize) * 100 < strong * 95 {
        return false;
    }
    let mut out: Vec<[u8; 4]> = p[..count].to_vec();
    let mut details = vec![0i32; count];
    for c in 0..3 {
        let channel = move |t: &[u8; 4]| t[c] as i32;
        for y in 0..h {
            for x in 0..w {
                details[y * w + x] = detail(p, w, h, x, y, &channel);
            }
        }
        for y in 0..h {
            for x in 0..w {
                let (x0, x1, y0, y1) = (x.saturating_sub(1), (x + 1).min(w - 1), y.saturating_sub(1), (y + 1).min(h - 1));
                let mut sum = 0i32;
                for sy in y0..=y1 {
                    for sx in x0..=x1 {
                        sum += details[sy * w + sx];
                    }
                }
                let taps = ((x1 - x0 + 1) * (y1 - y0 + 1)) as i32;
                let scale = 8 * taps;
                let amplitude = (if sum >= 0 { sum + scale / 2 } else { sum - scale / 2 }) / scale;
                let value = p[y * w + x][c] as i32 - if (x + y) & 1 == 0 { amplitude } else { -amplitude };
                out[y * w + x][c] = value.clamp(0, 255) as u8;
            }
        }
    }
    p[..count].copy_from_slice(&out);
    true
}

/// One CMPR level's blocks in row order, ceil(w / 4) across, each 8 bytes: the two RGB565 colours (little-endian) and
/// sixteen 2-bit indices (little-endian, texel (x, y) at bit 2 * (4y + x)), BC1's layout with the console's colours
/// between them: 5/8 + 3/8 in four-colour blocks (c0 > c1), the average and transparent black in three-colour ones.
/// block_forms.rs makes the device's form of them.
fn cmpr_blocks(src: &[u8], width: u32, height: u32, out: &mut Vec<u8>) {
    let tiles_x = width.div_ceil(8) as usize;
    for by in 0..height.div_ceil(4) as usize {
        for bx in 0..width.div_ceil(4) as usize {
            // The 8x8 tile holding the block, then its 4x4 subblock (top-left, top-right, bottom-left, bottom-right).
            let tile = (by / 2) * tiles_x + bx / 2;
            let sub = (by % 2) * 2 + bx % 2;
            let b = &src[tile * 32 + sub * 8..tile * 32 + sub * 8 + 8];
            out.extend_from_slice(&[b[1], b[0], b[3], b[2]]);
            let mut indices = 0u32;
            for row in 0..4 {
                for column in 0..4 {
                    let index = (b[4 + row] >> (6 - column * 2)) & 3;
                    indices |= (index as u32) << (2 * (row * 4 + column));
                }
            }
            out.extend_from_slice(&indices.to_le_bytes());
        }
    }
}

/// A level of a block layout as a GPU that samples it shows it (block_forms.rs bc1_texels, astc_texels; the run time's
/// expand_record_level decodes alike), or None when the bytes are short of it or hold a block the cook does not write.
fn block_texels(layout: u8, src: &[u8], width: u32, height: u32) -> Option<Vec<[u8; 4]>> {
    let bytes = match layout {
        LAYOUT_ASTC4 => block_forms::ASTC_BLOCK,
        LAYOUT_BC7 => block_forms::BC7_BLOCK,
        _ => block_forms::BC1_BLOCK,
    };
    let (w, h) = (width as usize, height as usize);
    let across = w.div_ceil(4);
    let mut out = vec![[0u8; 4]; w * h];
    for by in 0..h.div_ceil(4) {
        for bx in 0..across {
            let block = src.get((by * across + bx) * bytes..(by * across + bx + 1) * bytes)?;
            let texels = match layout {
                LAYOUT_ASTC4 => block_forms::astc_texels(block)?,
                LAYOUT_BC7 => block_forms::bc7_texels(block),
                _ => block_forms::bc1_texels(block),
            };
            for row in 0..4 {
                for column in 0..4 {
                    let (x, y) = (bx * 4 + column, by * 4 + row);
                    if x < w && y < h {
                        out[y * w + x] = texels[row * 4 + column];
                    }
                }
            }
        }
    }
    Some(out)
}

/// Whether `bytes` start with a texture record (an already cooked file).
pub fn is_record(bytes: &[u8]) -> bool {
    bytes.len() >= HEADER && &bytes[..8] == MAGIC && u32::from_le_bytes(bytes[8..12].try_into().unwrap()) == VERSION
}

/// A record a mod gives (M-168): what the game reads in place lies in it. A known layout, 1 to 32 levels of a size
/// within the cook's, and the record's size the header plus its levels, within the bytes.
pub fn verify_record(record: &[u8]) -> Result<()> {
    if !is_record(record) {
        bail!("not a texture record of this version");
    }
    let word = |at: usize| u32::from_le_bytes(record[at..at + 4].try_into().unwrap());
    let (size, width, height, levels, layout) = (word(12) as usize, word(16), word(20), word(24), record[28]);
    if layout > LAYOUT_BC7 || !(1..=MAX_LEVELS).contains(&levels) || !(1..=16384).contains(&width) || !(1..=16384).contains(&height) {
        bail!("a texture record of {width} by {height}, {levels} levels, layout {layout}");
    }
    let texels: usize = (0..levels).map(|l| record_level_bytes((width >> l).max(1), (height >> l).max(1), layout)).sum();
    if size != HEADER + texels || size > record.len() {
        bail!("a texture record of {size} bytes; its levels take {}, and {} are there", HEADER + texels, record.len());
    }
    Ok(())
}

/// The number of levels a record holds (0 where it is not a record).
pub fn record_level_count(record: &[u8]) -> u32 {
    if !is_record(record) || record.len() < 28 {
        return 0;
    }
    u32::from_le_bytes(record[24..28].try_into().unwrap_or([0; 4]))
}

/// The RGBA texels of a record's level 0 (tests and the cook check).
pub fn record_level0(record: &[u8]) -> Option<(u32, u32, Vec<[u8; 4]>)> {
    if !is_record(record) {
        return None;
    }
    let w = u32::from_le_bytes(record[16..20].try_into().ok()?);
    let h = u32::from_le_bytes(record[20..24].try_into().ok()?);
    let layout = record[28];
    let texels = &record[HEADER..];
    let n = (w * h) as usize;
    let out = match layout {
        LAYOUT_BC1 | LAYOUT_ASTC4 | LAYOUT_BC7 => block_texels(layout, texels, w, h)?,
        LAYOUT_L8 => texels.get(..n)?.iter().map(|&v| [v, v, v, v]).collect(),
        LAYOUT_LA8 => texels.get(..n * 2)?.chunks_exact(2).map(|p| [p[0], p[0], p[0], p[1]]).collect(),
        _ => texels.get(..n * 4)?.chunks_exact(4).map(|p| [p[0], p[1], p[2], p[3]]).collect(),
    };
    Some((w, h, out))
}

/// Every level of a record as RGBA8 texels, as the runtime samples them (expand_record_level): (width, height, texels)
/// a level. None for a record that is not one (too short, a bad layout).
pub fn record_levels(record: &[u8]) -> Option<Vec<(u32, u32, Vec<[u8; 4]>)>> {
    if record.len() < HEADER || &record[..8] != MAGIC {
        return None;
    }
    let word = |at: usize| u32::from_le_bytes([record[at], record[at + 1], record[at + 2], record[at + 3]]);
    let (width, height, levels, layout) = (word(16), word(20), word(24), record[28]);
    if width == 0 || height == 0 || levels == 0 || levels > MAX_LEVELS || layout > LAYOUT_BC7 {
        return None;
    }
    let mut at = HEADER;
    let mut out = Vec::with_capacity(levels as usize);
    for l in 0..levels {
        let (w, h) = ((width >> l).max(1), (height >> l).max(1));
        let bytes = record_level_bytes(w, h, layout);
        let src = record.get(at..at + bytes)?;
        out.push((w, h, expand_record_level(layout, src, w, h)));
        at += bytes;
    }
    Some(out)
}

/// A cutout's levels made to keep its coverage (Castaño 2010, "Computing alpha mipmaps"): each level below the first
/// has its alpha scaled so that the share of its texels the alpha test keeps is the first level's share, and every
/// texel the test drops takes the colour of the nearest texel it keeps (so filtering at the cut's edge mixes in no
/// colour from the dropped side). `passes[a]`: whether the test keeps texel alpha a; `rising`: whether more alpha keeps
/// more (alpha at or above a threshold) rather than less.
///
/// A record whose levels were drawn by hand (NEBULA_TEXTURE_AUTHORED_LEVELS) keeps its levels' alpha as drawn and
/// takes the colour pass alone; an L8 record (alpha is its luminance) is widened to LA8 first, so its colour stays its
/// own. The record is rebuilt through record_of, so the hand-drawn judgement is made again on the bytes it now holds,
/// the same one the runtime would make. Returns whether anything changed.
pub fn preserve_cutout_coverage(record: &mut Vec<u8>, passes: &[bool; 256], rising: bool) -> Result<bool> {
    let Some(mut levels) = record_levels(record) else { return Ok(false) };
    let layout = record[28];
    if is_block_layout(layout) {
        // Blocks are opaque (cook_with keeps only opaque CMPR blocks): no texel to cut.
        return Ok(false);
    }
    let (format, flags) = (record[29], record[30]);
    let authored = flags & AUTHORED_LEVELS != 0;
    let hashes = [u64::from_le_bytes(record[32..40].try_into().unwrap()), u64::from_le_bytes(record[40..48].try_into().unwrap())];
    let keep = |a: u8| passes[a as usize];
    let first_share = {
        let level = &levels[0].2;
        level.iter().filter(|t| keep(t[3])).count() as f64 / level.len() as f64
    };
    let mut changed = false;
    if !authored && first_share > 0.0 && first_share < 1.0 {
        for (_, _, level) in levels.iter_mut().skip(1) {
            let share_at = |scale: f64| -> f64 {
                level.iter().filter(|t| keep(scaled_alpha(t[3], scale, rising))).count() as f64 / level.len() as f64
            };
            // Coverage grows with the scale (rising) or with its inverse (falling, in scaled_alpha): bisect for the
            // scale whose share is nearest the first level's, then take the nearer of the two bracketing scales.
            let (mut lo, mut hi) = (0.0f64, 64.0f64);
            for _ in 0..40 {
                let mid = 0.5 * (lo + hi);
                if share_at(mid) < first_share {
                    lo = mid;
                } else {
                    hi = mid;
                }
            }
            let scale = if (share_at(lo) - first_share).abs() <= (share_at(hi) - first_share).abs() { lo } else { hi };
            let before = level.iter().filter(|t| keep(t[3])).count() as f64 / level.len() as f64;
            if (share_at(scale) - first_share).abs() < (before - first_share).abs() {
                for t in level.iter_mut() {
                    let a = scaled_alpha(t[3], scale, rising);
                    if a != t[3] {
                        t[3] = a;
                        changed = true;
                    }
                }
            }
        }
    }
    for (w, h, level) in levels.iter_mut() {
        changed |= bleed_kept_colour(level, *w as usize, *h as usize, &keep);
    }
    if !changed {
        return Ok(false);
    }
    // L8 holds alpha as its luminance: a level whose alpha now differs from its colour needs LA8 (or RGBA8, where its
    // colour channels differ).
    let texels: Vec<Vec<[u8; 4]>> = levels.into_iter().map(|(_, _, t)| t).collect();
    let fits = fitting_layout(&texels);
    let layout = if rank(fits) > rank(layout) { fits } else { layout };
    let width = u32::from_le_bytes(record[16..20].try_into().unwrap());
    let height = u32::from_le_bytes(record[20..24].try_into().unwrap());
    *record = record_of(width, height, format, flags & GENERATED_LEVELS, layout, hashes, &[], &texels)?;
    Ok(true)
}

/// Alpha `a` scaled for coverage: up by `scale` where the test keeps high alpha, and its distance from 255 scaled
/// where it keeps low alpha (scale above 1 keeps more texels either way).
fn scaled_alpha(a: u8, scale: f64, rising: bool) -> u8 {
    if rising {
        (a as f64 * scale).round().clamp(0.0, 255.0) as u8
    } else {
        (255.0 - ((255 - a) as f64 / scale.max(1e-9)).round()).clamp(0.0, 255.0) as u8
    }
}

/// Every texel the test drops takes the colour of the nearest kept texel (by steps across the level, breadth first,
/// ties to the first found in row order): its alpha stays. Whether any colour changed.
fn bleed_kept_colour(level: &mut [[u8; 4]], w: usize, h: usize, keep: &dyn Fn(u8) -> bool) -> bool {
    let mut from: Vec<u32> = vec![u32::MAX; level.len()];
    let mut queue = std::collections::VecDeque::new();
    for (i, t) in level.iter().enumerate() {
        if keep(t[3]) {
            from[i] = i as u32;
            queue.push_back(i);
        }
    }
    if queue.is_empty() || queue.len() == level.len() {
        return false;
    }
    while let Some(i) = queue.pop_front() {
        let (x, y) = (i % w, i / w);
        let source = from[i];
        for (dx, dy) in [(-1i64, 0i64), (1, 0), (0, -1), (0, 1)] {
            let (nx, ny) = (x as i64 + dx, y as i64 + dy);
            if nx < 0 || ny < 0 || nx >= w as i64 || ny >= h as i64 {
                continue;
            }
            let n = ny as usize * w + nx as usize;
            if from[n] == u32::MAX {
                from[n] = source;
                queue.push_back(n);
            }
        }
    }
    let mut changed = false;
    for i in 0..level.len() {
        let s = from[i] as usize;
        if s != i && s < level.len() {
            let c = level[s];
            let t = &mut level[i];
            if t[0] != c[0] || t[1] != c[1] || t[2] != c[2] {
                t[0] = c[0];
                t[1] = c[1];
                t[2] = c[2];
                changed = true;
            }
        }
    }
    changed
}

#[cfg(test)]
mod tests {
    /// M-166 (withdrawn, closed by this test): record_level0 multiplies a record's sides in 32 bits, and that is safe because
    /// every record a mod gives meets verify_record first (the cook's bti path, M-168), whose sides are at most 16384: 2^28
    /// texels. A record of 65536 by 65536, whose texels would wrap to 0 in 32 bits, is refused before any level is read.
    /// A cutout's levels keep the first level's coverage (Castaño 2010), and dropped texels take kept colour.
    #[test]
    fn cutout_levels_keep_the_first_levels_coverage() {
        // A 16x16 level 0: an off-centre ellipse of alpha 255 on alpha 0, red inside, black outside; its generated
        // levels filtered in linear light, so the edge goes soft (at many different alphas: the shape has no symmetry) and a
        // GEQUAL 200 test loses coverage in the levels below.
        let mut first = vec![[0u8, 0, 0, 0]; 256];
        for y in 0..16 {
            for x in 0..16 {
                let (dx, dy) = (x as f32 - 6.3, (y as f32 - 8.7) * 1.3);
                if dx * dx + dy * dy < 30.0 {
                    first[y * 16 + x] = [255, 0, 0, 255];
                }
            }
        }
        let mut texels = vec![first];
        super::add_generated_levels(&mut texels, 16, 16, super::LevelMix::Colour);
        let mut record = super::record_of(16, 16, super::Format::Rgba8 as u8, super::GENERATED_LEVELS, super::LAYOUT_RGBA8, [0, 0], &[], &texels).unwrap();
        let passes: [bool; 256] = std::array::from_fn(|a| a >= 200);
        let share = |level: &[[u8; 4]]| level.iter().filter(|t| t[3] >= 200).count() as f64 / level.len() as f64;
        let before = super::record_levels(&record).unwrap();
        let first_share = share(&before[0].2);
        assert!(super::preserve_cutout_coverage(&mut record, &passes, true).unwrap());
        let after = super::record_levels(&record).unwrap();
        assert_eq!(after[0].2.iter().map(|t| t[3]).collect::<Vec<_>>(), before[0].2.iter().map(|t| t[3]).collect::<Vec<_>>(), "the first level's alpha is untouched");
        let (mut error_before, mut error_after) = (0.0, 0.0);
        for l in 1..after.len() {
            let kept = (share(&after[l].2) - first_share).abs();
            let was = (share(&before[l].2) - first_share).abs();
            assert!(kept <= was, "level {l}: {kept} vs {was}");
            error_before += was;
            error_after += kept;
        }
        assert!(error_after < error_before, "coverage restored: {error_after} against {error_before}");
        // Every dropped texel of every level is the kept red now.
        for (_, _, level) in &after {
            for t in level {
                if t[3] < 200 {
                    assert_eq!(&t[..3], &[255, 0, 0]);
                }
            }
        }
        assert_eq!(record[30] & super::GENERATED_LEVELS, super::GENERATED_LEVELS);
    }

    /// A record whose levels were drawn by hand keeps their alpha; an L8 record widens before its alpha may move.
    #[test]
    fn hand_drawn_levels_keep_their_alpha_and_l8_widens() {
        let fills = [[200, 200, 200, 255], [10, 10, 10, 0], [10, 10, 10, 0]];
        let mut texels: Vec<Vec<[u8; 4]>> = (0..3).map(|l| vec![fills[l]; (16usize >> l) * (16usize >> l)]).collect();
        texels[0][0] = [0, 0, 0, 0];
        let mut record = super::record_of(16, 16, super::Format::Rgba8 as u8, 0, super::LAYOUT_RGBA8, [1, 2], &[], &texels).unwrap();
        assert_ne!(record[30] & super::AUTHORED_LEVELS, 0, "levels unlike the first: drawn by hand");
        let passes: [bool; 256] = std::array::from_fn(|a| a >= 128);
        super::preserve_cutout_coverage(&mut record, &passes, true).unwrap();
        let after = super::record_levels(&record).unwrap();
        assert!(after[1].2.iter().all(|t| t[3] == 0), "hand-drawn alpha kept");
        assert_eq!(u64::from_le_bytes(record[32..40].try_into().unwrap()), 1, "the image id stays");
        // L8: alpha is the luminance; a dropped texel's colour moves, so the record widens to LA8.
        let l8: Vec<Vec<[u8; 4]>> = vec![(0..64).map(|i| if i < 32 { [255, 255, 255, 255] } else { [40, 40, 40, 40] }).collect()];
        let mut record = super::record_of(8, 8, super::Format::I8 as u8, 0, super::LAYOUT_L8, [0, 0], &[], &l8).unwrap();
        assert!(super::preserve_cutout_coverage(&mut record, &passes, true).unwrap());
        assert_eq!(record[28], super::LAYOUT_LA8);
        let after = super::record_levels(&record).unwrap();
        assert_eq!(after[0].2[40], [255, 255, 255, 40]);
    }

    #[test]
    fn a_records_sides_are_bounded_before_any_level_is_read() {
        let mut record = super::record_of(1, 1, 1, 0, super::LAYOUT_L8, [0, 0], &[], &[vec![[7, 7, 7, 255]]]).unwrap();
        super::verify_record(&record).unwrap();
        record[16..20].copy_from_slice(&65536u32.to_le_bytes());
        record[20..24].copy_from_slice(&65536u32.to_le_bytes());
        assert!(super::verify_record(&record).is_err());
        let mut file = vec![0u8; 0x20];
        file.extend_from_slice(&record);
        let error = super::super::cook_file("ObjectData/Big.bti", file, &mut super::super::Stats::default()).unwrap_err();
        assert!(format!("{error:#}").contains("65536 by 65536"), "{error:#}");
        assert!(16384u64 * 16384 <= u64::from(u32::MAX));
    }

    #[test]
    fn a_normal_map_is_swapped_once_at_the_cook_as_the_game_swapped_it() {
        // Two levels of RGBA8: 2 x 1 and 1 x 1. Each texel's x (alpha), y (blue), z (green) about 128.
        let texels: Vec<Vec<[u8; 4]>> = vec![vec![[9, 200, 0, 255], [1, 128, 127, 0]], vec![[0, 64, 192, 129]]];
        let mut record = super::record_of(2, 1, 6, 0, super::LAYOUT_RGBA8, [0, 0], &[], &texels).unwrap();
        assert!(super::is_swapped_normal_map("SubmarineColumnZormal") && !super::is_swapped_normal_map("SubmarineColumnNormal"));
        super::swap_normal_map(&mut record);
        let at = super::HEADER;
        // The game's arithmetic (NormalMapBase::swapColorGB): (s32)(128 + 127 * (s8)(v - 128) / 128.0f).
        let game = |v: u8| ((128.0f32 + 127.0f32 * (((v as i32 - 128) as i8) as f32 / 128.0f32)) as i32) as u8;
        assert_eq!(&record[at..at + 4], &[0, game(0), game(200), game(255)]);
        assert_eq!(&record[at..at + 4], &[0, 1, 199, 254]);
        assert_eq!(&record[at + 4..at + 8], &[0, game(127), game(128), game(0)]);
        assert_eq!(&record[at + 8..at + 12], &[0, game(192), game(64), game(129)]);
        // Another layout is left as it is.
        let mut grey = super::record_of(1, 1, 1, 0, super::LAYOUT_L8, [0, 0], &[], &[vec![[7, 7, 7, 255]]]).unwrap();
        let before = grey.clone();
        super::swap_normal_map(&mut grey);
        assert_eq!(grey, before);
    }

    use super::*;

    #[test]
    fn native_texture_dimensions_do_not_stop_at_source_or_short_limits() {
        let rgba = [255, 0, 127, 255].repeat(70000);
        let record = cook_rgba(70000, 1, &rgba).unwrap();
        let (width, height, values) = record_level0(&record).unwrap();
        assert_eq!((width, height), (70000, 1));
        assert_eq!(values.len(), 70000);
        assert_eq!(values[69999], [255, 0, 127, 255]);
        assert!(cook_rgba(70000, 1, &rgba[..rgba.len()-4]).is_err());
    }

    #[test]
    fn names_hash_without_case() {
        assert_eq!(name_hash(""), 0xcbf2_9ce4_8422_2325);
        assert_eq!(name_hash("a"), 0xaf63_dc4c_8601_ec8c);
        assert_eq!(name_hash("Kuribo/KuriboBody"), name_hash("kuribo/kuribobody"));
        assert_ne!(name_hash("Kuribo/KuriboBody"), name_hash("Kuribo/KuriboBody2"));
    }

    #[test]
    fn a_named_record_holds_its_hash_and_gives_a_row() {
        let data: Vec<u8> = (0..32).collect();
        let image = Image { format: Format::I8, width: 8, height: 4, levels: 1, data: &data, palette: None };
        let mut record = cook(&image).unwrap();
        let image_id = u64::from_le_bytes(record[IMAGE_ID_AT..IMAGE_ID_AT + 8].try_into().unwrap());
        assert_eq!(image_id, xxh64(&data), "the image id is the source's level 0");
        *NAMES.lock().unwrap_or_else(|e| e.into_inner()) = Some(Vec::new());
        {
            let _file = NamingFile::set("ObjectData/NameTest.arc");
            name_record(&mut record, "NameTest/Body", 0);
        }
        let rows = NAMES.lock().unwrap_or_else(|e| e.into_inner()).take().unwrap_or_default();
        assert_eq!(u64::from_le_bytes(record[NAME_HASH_AT..NAME_HASH_AT + 8].try_into().unwrap()), name_hash("NameTest/Body"));
        // Other tests may cook at the same time: only this one's row is looked at.
        let mut mine: Vec<NameRow> = rows.into_iter().filter(|r| r.name == "NameTest/Body").collect();
        assert_eq!(mine.len(), 1);
        assert_eq!(mine[0], NameRow {
            name: "NameTest/Body".into(),
            file: "ObjectData/NameTest.arc".into(),
            image_id,
            palette: 0,
            width: 8,
            height: 4,
            format: Format::I8 as u8,
        });
        mine.push(mine[0].clone());
        let table = String::from_utf8(names_table(&mut mine)).unwrap();
        assert_eq!(
            table,
            format!("name\timage\tpalette\twidth\theight\tformat\tfile\nNameTest/Body\t{image_id:016x}\t0000000000000000\t8\t4\t{}\tObjectData/NameTest.arc\n", Format::I8 as u8),
            "one row (duplicates go), tab separated, the header first"
        );
    }

    /// A 16x16 RGBA8 record of three levels (16, 8, 4): a checker first level whose smaller copies are its mean, then the
    /// given fill per level (texture_pack_tests.cpp test_authored_levels, the runtime's judge on the same chains).
    fn checker_chain(fills: [[u8; 4]; 3]) -> Vec<u8> {
        let mut texels = vec![Vec::new(), Vec::new(), Vec::new()];
        for (l, level) in texels.iter_mut().enumerate() {
            let side = 16usize >> l;
            for i in 0..side * side {
                let c = fills[l];
                level.push(if l != 0 {
                    c
                } else if ((i % side) + i / side) % 2 == 1 {
                    [c[0] + 20, c[1] + 20, c[2] + 20, c[3]]
                } else {
                    [c[0] - 20, c[1] - 20, c[2] - 20, c[3]]
                });
            }
        }
        record_of(16, 16, Format::Rgba8 as u8, 0, LAYOUT_RGBA8, [0, 0], &[], &texels).unwrap()
    }

    #[test]
    fn the_cook_marks_levels_drawn_by_hand() {
        let sand = [200, 180, 120, 255];
        let copies = checker_chain([sand, sand, sand]);
        assert!(!authored_levels(&copies) && copies[30] & AUTHORED_LEVELS == 0, "smaller copies of the first level are not drawn by hand");
        let tinted = checker_chain([sand, sand, [60, 140, 200, 255]]);
        assert!(authored_levels(&tinted) && tinted[30] & AUTHORED_LEVELS != 0, "a level tinted for the distance is drawn by hand");
        let faded = checker_chain([sand, [200, 180, 120, 120], [200, 180, 120, 40]]);
        assert!(authored_levels(&faded) && faded[30] & AUTHORED_LEVELS != 0, "levels fading out for the distance are drawn by hand");
        // Levels the cook made are never marked.
        let mut generated = Vec::new();
        for l in 0..3 {
            generated.push(vec![[60u8, 140, 200, 255]; (16usize >> l) * (16usize >> l)]);
        }
        generated[2] = vec![[200, 20, 20, 255]; 16];
        let record = record_of(16, 16, Format::Rgba8 as u8, GENERATED_LEVELS, LAYOUT_RGBA8, [0, 0], &[], &generated).unwrap();
        assert_eq!(record[30], GENERATED_LEVELS, "generated levels are not judged");
    }

    #[test]
    fn xxh64_matches_the_reference_values() {
        // python-xxhash 3.x, xxh64(data, seed=0) (texture_pack_tests.cpp).
        assert_eq!(xxh64(b""), 0xef46db3751d8e999);
        assert_eq!(xxh64(b"abc"), 0x44bc2cf5ad770999);
        assert_eq!(xxh64(b"Nobody inspects the spammish repetition"), 0xfbcea83c8a378bf1);
        // In parts of any size it is the same.
        let bytes: Vec<u8> = (0..1000u32).map(|n| (n * n >> 3) as u8).collect();
        for length in [0, 1, 31, 32, 33, 64, 100, 1000] {
            for part in [1, 3, 7, 8, 31, 32, 33, 65, 999] {
                let mut hash = Xxh64::default();
                bytes[..length].chunks(part).for_each(|part| hash.add(part));
                assert_eq!((hash.finish(), hash.length()), (xxh64(&bytes[..length]), length as u64), "{length} bytes in parts of {part}");
            }
        }
    }

    /// Made levels mix in linear light: a fine checker of black and white is a mid grey of half the light (sRGB 188), not
    /// the half of the sRGB values (128) a box over the stored values gives.
    #[test]
    fn made_levels_mix_in_linear_light() {
        let rgba: Vec<u8> = (0..16 * 16).flat_map(|i| {
            let v = if (i % 16 + i / 16) % 2 == 0 { 255 } else { 0 };
            [v, v, v, 255]
        }).collect();
        let record = cook_rgba(16, 16, &rgba).unwrap();
        assert_eq!(record[30] & GENERATED_LEVELS, GENERATED_LEVELS);
        let levels = record_levels(&record).unwrap();
        assert_eq!(levels.len(), 5, "16, 8, 4, 2 and 1 texels a side");
        for (w, _, level) in &levels[1..] {
            for t in level {
                // Within four of 188: the window lets a little of the checker's frequency through near the edges.
                assert!((184..=192).contains(&t[0]) && t[0] == t[1] && t[1] == t[2] && t[3] == 255, "level {w}: {t:?}");
            }
        }
    }

    /// Colour is weighted by alpha: a transparent texel's colour does not bleed into the made level, and a level whose
    /// alpha is all nought keeps its colour.
    #[test]
    fn made_levels_weigh_colour_by_alpha() {
        let mut texels = vec![vec![[255u8, 0, 0, 255], [0, 255, 0, 0], [255, 0, 0, 255], [0, 255, 0, 0]]];
        super::add_generated_levels(&mut texels, 2, 2, super::LevelMix::Colour);
        assert_eq!(texels.len(), 2);
        let t = texels[1][0];
        assert_eq!(&t[..3], &[255, 0, 0], "the opaque red alone: {t:?}");
        assert!(t[3].abs_diff(128) <= 1, "{t:?}");
        let mut clear = vec![vec![[40u8, 90, 200, 0]; 4]];
        super::add_generated_levels(&mut clear, 2, 2, super::LevelMix::Colour);
        assert_eq!(clear[1][0], [40, 90, 200, 0]);
    }

    /// Every format and size of one level gets its chain: an 8x8 I8 (its value is its colour and its alpha, mixed alike
    /// and kept L8), an 8x8 IA8 (intensity in linear light, alpha apart: LA8) and a 4x4 RGB565.
    #[test]
    fn small_and_intensity_images_get_levels() {
        let data: Vec<u8> = (0..64).map(|i| (i * 4) as u8).collect();
        let image = Image { format: Format::I8, width: 8, height: 8, levels: 1, data: &data, palette: None };
        let record = cook(&image).unwrap();
        assert_eq!((record[28], record_level_count(&record), record[30] & GENERATED_LEVELS), (LAYOUT_L8, 4, GENERATED_LEVELS));
        let data: Vec<u8> = (0..128).map(|i| (i * 2) as u8).collect();
        let image = Image { format: Format::Ia8, width: 8, height: 8, levels: 1, data: &data, palette: None };
        let record = cook(&image).unwrap();
        assert_eq!((record[28], record_level_count(&record)), (LAYOUT_LA8, 4));
        let data: Vec<u8> = (0..32).map(|i| (i * 7) as u8).collect();
        let image = Image { format: Format::Rgb565, width: 4, height: 4, levels: 1, data: &data, palette: None };
        assert_eq!(record_level_count(&cook(&image).unwrap()), 3);
        // A sheet (a font's) keeps its one level.
        let image = Image { format: Format::I8, width: 8, height: 8, levels: 1, data: &[0u8; 64], palette: None };
        assert_eq!(record_level_count(&cook_sheet(&image, LAYOUT_L8).unwrap()), 1);
    }

    /// On a computer an opaque CMPR image cooks to BC7 blocks of its decoded texels and of its made levels: no level in
    /// RGB565, the first within a few 255ths of the console's colours.
    #[test]
    fn cmpr_cooks_to_bc7_on_a_computer() {
        if block_forms::device_form() != BlockForm::Bc7 {
            return;
        }
        // An 8x8 tile of four four-colour blocks (c0 > c1), each a different ramp.
        let mut data = vec![0u8; 32];
        for (b, (c0, c1)) in [(0xF800u16, 0x001Fu16), (0x07E0, 0x0041), (0xFFFF, 0x8410), (0xC618, 0x2104)].iter().enumerate() {
            data[b * 8..b * 8 + 2].copy_from_slice(&c0.to_be_bytes());
            data[b * 8 + 2..b * 8 + 4].copy_from_slice(&c1.to_be_bytes());
            data[b * 8 + 4..b * 8 + 8].copy_from_slice(&[0b0010_0111, 0b1011_0001, 0b0110_1100, 0b1101_1000]);
        }
        let image = Image { format: Format::Cmpr, width: 8, height: 8, levels: 1, data: &data, palette: None };
        let record = cook(&image).unwrap();
        assert_eq!(record[28], LAYOUT_BC7);
        assert_eq!(record_level_count(&record), 4);
        assert_eq!(record[30] & GENERATED_LEVELS, GENERATED_LEVELS);
        verify_record(&record).unwrap();
        let mut console = vec![[0u8; 4]; 64];
        decode_level(&image, &data, 8, 8, &[], &mut console);
        let (_, _, shown) = record_level0(&record).unwrap();
        for (a, b) in shown.iter().zip(&console) {
            assert!((0..4).all(|c| a[c].abs_diff(b[c]) <= 8), "{a:?} against the console's {b:?}");
        }
    }

    /// A surface's signature takes the same number for an image whatever block form the record holds it in: the one
    /// data/materials.tsv was reviewed by. A number made from the record's own texels moves with the form (BC7's are not
    /// BC1's), and with it every key of the table.
    #[test]
    fn a_surface_is_known_by_the_same_number_in_every_block_form() {
        let mut data = vec![0u8; 32];
        for (b, (c0, c1)) in [(0xF800u16, 0x001Fu16), (0x07E0, 0x0041), (0xFFFF, 0x8410), (0xC618, 0x2104)].iter().enumerate() {
            data[b * 8..b * 8 + 2].copy_from_slice(&c0.to_be_bytes());
            data[b * 8 + 2..b * 8 + 4].copy_from_slice(&c1.to_be_bytes());
            data[b * 8 + 4..b * 8 + 8].copy_from_slice(&[0b0010_0111, 0b1011_0001, 0b0110_1100, 0b1101_1000]);
        }
        let image = Image { format: Format::Cmpr, width: 8, height: 8, levels: 1, data: &data, palette: None };
        let mut disc = Vec::new();
        cmpr_blocks(&data, 8, 8, &mut disc);
        let shown = |form: BlockForm| {
            let (layout, blocks) = formed_blocks(form, &disc, &[]);
            texels_hash(8, 8, &block_texels(layout, &blocks, 8, 8).unwrap())
        };
        assert!(shown(BlockForm::Bc1) != shown(BlockForm::Bc7) && shown(BlockForm::Bc1) != shown(BlockForm::Astc), "each form shows other texels");
        let record = cook(&image).unwrap();
        assert_eq!(surface_hash(&image, &record).unwrap(), shown(BlockForm::Bc1), "the form the table was reviewed in");
        // A texel of nothing: no block form, so the record's own texels, which are the disc's.
        let mut clear = data.clone();
        clear[..5].copy_from_slice(&[0, 1, 0xFF, 0xFF, 0xFF]);
        let image = Image { format: Format::Cmpr, width: 8, height: 8, levels: 1, data: &clear, palette: None };
        let record = cook(&image).unwrap();
        assert_eq!(record[28], LAYOUT_RGBA8);
        let (w, h, texels) = record_level0(&record).unwrap();
        assert_eq!(surface_hash(&image, &record).unwrap(), texels_hash(w, h, &texels));
        // Another format: what its record holds.
        let grey: Vec<u8> = (0..32).collect();
        let image = Image { format: Format::I8, width: 8, height: 4, levels: 1, data: &grey, palette: None };
        let record = cook(&image).unwrap();
        let texels: Vec<[u8; 4]> = grey.iter().map(|&v| [v; 4]).collect();
        assert_eq!(surface_hash(&image, &record).unwrap(), texels_hash(8, 4, &texels));
    }

    #[test]
    fn i8_tile_lands_row_by_row() {
        let data: Vec<u8> = (0..32).collect();
        let image = Image { format: Format::I8, width: 8, height: 4, levels: 1, data: &data, palette: None };
        let record = cook(&image).unwrap();
        assert_eq!(record[28], LAYOUT_L8);
        assert_eq!(&record[HEADER..HEADER + 32], &data[..]);
        assert_eq!(u32::from_le_bytes(record[12..16].try_into().unwrap()) as usize, record.len());
    }

    #[test]
    fn cmpr_uses_five_eighths_and_three_colour_alpha() {
        // c0 white > c1 black: entry 2 = 5/8 white (159), as near as the device's form shows it: ASTC exactly (a block of
        // two colours), BC1 within the nearest 565 colour (its thirds would give 170).
        let mut data = vec![0u8; 32];
        data[0..2].copy_from_slice(&0xFFFFu16.to_be_bytes());
        data[4] = 0b1000_0000;
        let image = Image { format: Format::Cmpr, width: 8, height: 8, levels: 1, data: &data, palette: None };
        let record = cook(&image).unwrap();
        let (_, _, t) = record_level0(&record).unwrap();
        let bound = if record[28] == LAYOUT_ASTC4 { 0 } else { 4 };
        assert!(t[0][..3].iter().all(|&c| c.abs_diff(159) <= bound) && t[0][3] == 255, "{:?}", t[0]);
        for form in [BlockForm::Bc1, BlockForm::Astc] {
            let blocks: Vec<u8> = (0..4).flat_map(|_| [0xFF, 0xFF, 0, 0, 0x02, 0, 0, 0]).collect();
            let (layout, formed) = formed_blocks(form, &blocks, &[]);
            let shown = block_texels(layout, &formed, 8, 8).unwrap();
            let bound = if form == BlockForm::Astc { 0 } else { 4 };
            assert!(shown[0][..3].iter().all(|&c| c.abs_diff(159) <= bound), "{form:?}: {:?}", shown[0]);
        }
        // c0 == c1: three-colour mode, index 3 transparent.
        let mut data = vec![0u8; 32];
        data[4] = 0b1100_0000;
        let image = Image { format: Format::Cmpr, width: 8, height: 8, levels: 1, data: &data, palette: None };
        let (_, _, t) = record_level0(&cook(&image).unwrap()).unwrap();
        assert_eq!(t[0], [0, 0, 0, 0]);
    }

    #[test]
    fn c8_takes_its_palette_and_hashes_the_used_range() {
        let mut data = vec![3u8; 32];
        data[1] = 5;
        let mut palette = vec![0u8; 512];
        palette[6..8].copy_from_slice(&0xF800u16.to_be_bytes()); // entry 3: red (RGB565)
        let image = Image {
            format: Format::C8,
            width: 8,
            height: 4,
            levels: 1,
            data: &data,
            palette: Some((&palette, PaletteFormat::Rgb565)),
        };
        let record = cook(&image).unwrap();
        let (_, _, t) = record_level0(&record).unwrap();
        assert_eq!(t[0], [255, 0, 0, 255]);
        assert_eq!(source_palette_hash(&image), xxh64(&palette[6..12]), "the names table's palette: entries 3..5 used");
        assert_eq!(&record[NAME_HASH_AT..NAME_HASH_AT + 8], &[0u8; 8], "no name until what holds it names it");
    }

    #[test]
    fn palette_hash_covers_the_used_index_range() {
        // The renderer's cases before cooking (texture_pack_tests.cpp): C8 indices 3..7, C4 nibbles 1..14, C14X2's
        // indices 0x10..0x12 with the top two bits ignored.
        let palette: Vec<u8> = (0..512u32).map(|i| (i * 7 + 3) as u8).collect();
        let mut c8 = vec![5u8; 32];
        c8[0] = 3;
        c8[31] = 7;
        assert_eq!(palette_hash(Format::C8, &c8, &palette), xxh64(&palette[6..16]));
        let mut c4 = vec![0x55u8; 32];
        c4[3] = 0x1E;
        assert_eq!(palette_hash(Format::C4, &c4, &palette), xxh64(&palette[2..30]));
        let mut c14 = vec![0u8; 32];
        for pair in c14.chunks_exact_mut(2) {
            pair.copy_from_slice(&[0xC0, 0x10]);
        }
        c14[1] = 0x12;
        let big: Vec<u8> = (0..32768u32).map(|i| (i ^ (i >> 8)) as u8).collect();
        assert_eq!(palette_hash(Format::C14x2, &c14, &big), xxh64(&big[0x20..0x26]));
        assert_eq!(palette_hash(Format::Rgba8, &c8, &palette), 0);
    }
}
