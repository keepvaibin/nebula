//! Layouts (BRLYT) and their animations (BRLAN) to the store's cooked layouts: `NLYT` and `NLAN`
//! (native/petari/include/Game/Ui/UiData.hpp), flat, host order, read in place.
//!
//! The source is read from the disc's bytes at the positions the game's loader read (Layout::Build, the pane, picture,
//! text box, window, group and material constructors, AnimTransformBasic). Bit fields become plain fields, a pane's
//! place in the tree becomes indices, names become a string pool with a hash table per kind, group members become
//! pane indices, a material's stages become its four cooked forms. An animation keeps only its animation block, the
//! one the game binds (the tag and share blocks are not read).

use super::material::layout as material_layout;
use anyhow::{bail, Context, Result};
use std::collections::HashMap;

pub const LAYOUT_MAGIC: u32 = 0x5459_4C4E; // NLYT
pub const ANIMATION_MAGIC: u32 = 0x4E41_4C4E; // NLAN
pub const VERSION: u32 = 4;

pub const KIND_PANE: u8 = 0;
pub const KIND_PICTURE: u8 = 1;
pub const KIND_TEXT_BOX: u8 = 2;
pub const KIND_WINDOW: u8 = 3;
pub const KIND_BOUNDING: u8 = 4;

/// No pane, material or font (cUiNone in UiData.hpp).
pub const NONE: u32 = u32::MAX;

const LAYOUT_HEADER: usize = 92;
/// A pane record's size and the fields others edit in place (layout_patch).
pub const PANE: usize = 88;
pub const PANE_KIND: usize = 20;
pub const PANE_ALPHA: usize = 22;
pub const PANE_VISIBLE: usize = 23;
pub const PANE_NAME: usize = 28;
pub const PANE_TRANSLATE: usize = 40;
pub const PANE_ROTATE: usize = 52;
pub const PANE_SCALE: usize = 64;
pub const PANE_SIZE: usize = 72;
pub const PANE_PAYLOAD: usize = 80;
/// A text box record's fields others edit in place: its buffer and text bytes, its text, its colours, its text units.
pub const TEXT_BUFFER_BYTES: usize = 0;
pub const TEXT_BYTES: usize = 4;
pub const TEXT_AT: usize = 20;
pub const TEXT_COLOURS: usize = 24;
pub const TEXT_UNITS: usize = 48;
// A material: fixed fields, five counted lists, four forms (8-aligned: they hold 64-bit hashes). A form's three lists
// are counted too.
const MATERIAL: usize = 328;
const FORM: usize = 48;
const FORMS: usize = 4;
const MAP: usize = 8;
const GENERATOR: usize = 4;
const PICTURE: usize = 28;
const TEXT_BOX: usize = 52;
const WINDOW: usize = 28;
const WINDOW_FRAME: usize = 8;

/// The renderer's blend and compare codes (nebula_game_api.h NEBULA_BLEND_*, NEBULA_FACTOR_*).
const BLEND_REPLACE: u8 = 0;
const BLEND_ADD: u8 = 1;
const BLEND_SUBTRACT: u8 = 2;
const FACTOR_SRC_ALPHA: u8 = 4;
const FACTOR_INV_SRC_ALPHA: u8 = 5;
const FACTOR_DST_COLOR: u8 = 8;
const FACTOR_INV_DST_COLOR: u8 = 9;
/// A layout file's codes (ModelFileNumbers.h): blend types, the source factors that name the destination's colour,
/// the 2x4 coordinate generator and the matrix slots.
const SOURCE_BLEND_ADD: u8 = 1;
const SOURCE_BLEND_SUBTRACT: u8 = 3;
const SOURCE_FACTOR_DST_COLOR: u8 = 2;
const SOURCE_FACTOR_INV_DST_COLOR: u8 = 3;
const SOURCE_TEXGEN_2X4: u8 = 1;
const SOURCE_MATRIX_FIRST: u8 = 30;
const SOURCE_MATRIX_IDENTITY: u8 = 60;
/// A generator with no matrix of its own (the identity).
const NO_MATRIX: u8 = 255;

/// Material flags (UiMaterialFlag_* in UiData.hpp).
const MATERIAL_CHANNEL: u8 = 1;
const MATERIAL_COLOR: u8 = 2;
const MATERIAL_ALPHA_COMPARE: u8 = 4;
const MATERIAL_BLEND: u8 = 8;
const MATERIAL_STAGES: u8 = 16;

fn u16_at(b: &[u8], at: usize, le: bool) -> Result<u16> {
    let raw: [u8; 2] = b.get(at..at + 2).context("a field past the file's end")?.try_into()?;
    Ok(if le { u16::from_le_bytes(raw) } else { u16::from_be_bytes(raw) })
}

fn u32_at(b: &[u8], at: usize, le: bool) -> Result<u32> {
    let raw: [u8; 4] = b.get(at..at + 4).context("a field past the file's end")?.try_into()?;
    Ok(if le { u32::from_le_bytes(raw) } else { u32::from_be_bytes(raw) })
}

fn f32_at(b: &[u8], at: usize, le: bool) -> Result<f32> {
    Ok(f32::from_bits(u32_at(b, at, le)?))
}

fn floats_at<const N: usize>(b: &[u8], at: usize, le: bool) -> Result<[f32; N]> {
    let mut v = [0.0f32; N];
    for (i, x) in v.iter_mut().enumerate() {
        *x = f32_at(b, at + 4 * i, le)?;
    }
    Ok(v)
}

fn bytes4(b: &[u8], at: usize) -> Result<[u8; 4]> {
    Ok(b.get(at..at + 4).context("a field past the file's end")?.try_into()?)
}

/// A fixed-size name field: the bytes before the first zero.
fn name_field(b: &[u8], at: usize, len: usize) -> Result<String> {
    let field = b.get(at..at + len).context("a name past the file's end")?;
    let end = field.iter().position(|&c| c == 0).unwrap_or(len);
    Ok(String::from_utf8_lossy(&field[..end]).into_owned())
}

/// A zero-terminated string at `at`.
fn c_string(b: &[u8], at: usize) -> Result<String> {
    let rest = b.get(at..).context("a string past the file's end")?;
    let end = rest.iter().position(|&c| c == 0).context("an unterminated string")?;
    Ok(String::from_utf8_lossy(&rest[..end]).into_owned())
}

#[derive(Clone, Debug, Default, PartialEq)]
pub struct UiMap {
    pub texture: u16,
    pub wrap_s: u8,
    pub wrap_t: u8,
    pub min_filter: u8,
    pub mag_filter: u8,
}

#[derive(Clone, Debug, PartialEq)]
pub struct UiMaterial {
    pub name: String,
    pub registers: [[i16; 4]; 3],
    pub constants: [[u8; 4]; 4],
    pub maps: Vec<UiMap>,
    pub srts: Vec<[f32; 5]>,
    pub generators: Vec<[u8; 3]>,
    pub channel: Option<[u8; 2]>,
    pub material_color: Option<[u8; 4]>,
    pub indirect_srts: Vec<[f32; 5]>,
    /// comp (comp0 | comp1 << 4), op, ref0, ref1, as the file holds them.
    pub alpha_compare: Option<[u8; 4]>,
    /// type, source factor, destination factor, op.
    pub blend: Option<[u8; 4]>,
    /// The four cooked forms (raster stage, remap).
    pub forms: Vec<material_layout::LayoutForm>,
    /// Each coordinate's map, 255 none.
    pub coord_map: Vec<u8>,
    pub has_stages: bool,
}

#[derive(Clone, Debug, PartialEq)]
pub struct UiPicture {
    pub vertex_colors: [[u8; 4]; 4],
    pub material: u16,
    /// Per coordinate set, its four corners' (s, t).
    pub coords: Vec<[[f32; 2]; 4]>,
}

#[derive(Clone, Debug, PartialEq)]
pub struct UiTextBox {
    pub buffer_bytes: u16,
    pub text_bytes: u16,
    pub material: u16,
    pub font: u16,
    pub position: u8,
    pub alignment: u8,
    /// The text's UTF-16 units up to `text_bytes`, in host order: plain text (TextBox's constructor sets it as
    /// characters), a message tag refused.
    pub text: Vec<u16>,
    pub colors: [[u8; 4]; 2],
    pub font_size: [f32; 2],
    pub char_space: f32,
    pub line_space: f32,
}

#[derive(Clone, Debug, PartialEq)]
pub struct UiWindow {
    pub inflation: [f32; 4],
    pub content: UiPicture,
    /// Each frame's material and texture flip.
    pub frames: Vec<(u16, u8)>,
}

#[derive(Clone, Debug, PartialEq)]
pub enum UiPayload {
    Pane,
    Picture(UiPicture),
    TextBox(UiTextBox),
    Window(UiWindow),
    Bounding,
}

#[derive(Clone, Debug, PartialEq)]
pub struct UiPane {
    pub parent: Option<usize>,
    pub visible: bool,
    pub influenced_alpha: bool,
    pub location_adjust: bool,
    pub base_position: u8,
    pub alpha: u8,
    pub name: String,
    /// The pane's user data, any length (the disc's panes hold 8 bytes, zeros cut from the end).
    pub user_data: Vec<u8>,
    pub translate: [f32; 3],
    pub rotate: [f32; 3],
    pub scale: [f32; 2],
    pub size: [f32; 2],
    pub payload: UiPayload,
}

#[derive(Clone, Debug, PartialEq)]
pub struct UiGroup {
    pub name: String,
    /// Pane indices, in the file's order; a name with no pane is left out (Group::Group skips it).
    pub panes: Vec<usize>,
}

#[derive(Clone, Debug, Default, PartialEq)]
pub struct UiLayoutIr {
    pub centered: bool,
    /// The file has a root group (grp1), so the layout has a group container even with no groups in it.
    pub has_group_container: bool,
    pub size: [f32; 2],
    pub textures: Vec<String>,
    pub fonts: Vec<String>,
    pub materials: Vec<UiMaterial>,
    /// Tree order: a pane's children follow it, in the file's order.
    pub panes: Vec<UiPane>,
    pub groups: Vec<UiGroup>,
}

/// A string table block (txl1, fnl1): a count, then per entry a name offset (from the entries' start) and a type.
fn name_table(block: &[u8], le: bool) -> Result<Vec<String>> {
    let count = u16_at(block, 8, le)? as usize;
    let base = 12;
    (0..count).map(|i| c_string(block, base + u32_at(block, base + 8 * i, le)? as usize)).collect()
}

fn read_material(block: &[u8], at: usize, le: bool) -> Result<UiMaterial> {
    let m = block.get(at..).context("a material past its block")?;
    let name = name_field(m, 0, 20)?;
    let mut registers = [[0i16; 4]; 3];
    for (r, reg) in registers.iter_mut().enumerate() {
        for (c, v) in reg.iter_mut().enumerate() {
            *v = u16_at(m, 20 + r * 8 + c * 2, le)? as i16;
        }
    }
    let mut constants = [[0u8; 4]; 4];
    for (k, c) in constants.iter_mut().enumerate() {
        *c = bytes4(m, 44 + k * 4)?;
    }
    let bits = u32_at(m, 60, le)?;
    let map_count = (bits & 15) as usize;
    let srt_count = ((bits >> 4) & 15) as usize;
    let generator_count = ((bits >> 8) & 15) as usize;
    let has_swaps = (bits >> 12) & 1 != 0;
    let indirect_srt_count = ((bits >> 13) & 3) as usize;
    let indirect_stage_count = ((bits >> 15) & 7) as usize;
    let stage_count = ((bits >> 18) & 31) as usize;
    let has_alpha = (bits >> 23) & 1 != 0;
    let has_blend = (bits >> 24) & 1 != 0;
    let has_channel = (bits >> 25) & 1 != 0;
    let has_color = (bits >> 27) & 1 != 0;

    let mut o = 64;
    let mut maps = Vec::new();
    for i in 0..map_count {
        let t = o + 4 * i;
        let wrap_s_filter = *m.get(t + 2).context("a texture map past its material")?;
        let wrap_t_filter = *m.get(t + 3).context("a texture map past its material")?;
        // res::TexMap: wrap in bits 0-1; min filter (bits 2-4) and mag filter (bit 2) stored minus one.
        maps.push(UiMap {
            texture: u16_at(m, t, le)?,
            wrap_s: wrap_s_filter & 3,
            wrap_t: wrap_t_filter & 3,
            min_filter: (((wrap_s_filter >> 2) & 7) + 1) & 7,
            mag_filter: (((wrap_t_filter >> 2) & 1) + 1) & 1,
        });
    }
    o += 4 * map_count;
    let srts = (0..srt_count).map(|i| floats_at::<5>(m, o + 20 * i, le)).collect::<Result<Vec<_>>>()?;
    o += 20 * srt_count;
    let generators = (0..generator_count)
        .map(|i| -> Result<[u8; 3]> { Ok(m.get(o + 4 * i..o + 4 * i + 3).context("a generator past its material")?.try_into()?) })
        .collect::<Result<Vec<_>>>()?;
    o += 4 * generator_count;
    let channel = if has_channel {
        let c = bytes4(m, o)?;
        o += 4;
        Some([c[0], c[1]])
    } else {
        None
    };
    let material_color = if has_color {
        let c = bytes4(m, o)?;
        o += 4;
        Some(c)
    } else {
        None
    };
    if has_swaps {
        o += 4;
    }
    let indirect_srts = (0..indirect_srt_count).map(|i| floats_at::<5>(m, o + 20 * i, le)).collect::<Result<Vec<_>>>()?;
    o += 20 * indirect_srt_count + 4 * indirect_stage_count + 16 * stage_count;
    let alpha_compare = if has_alpha {
        let a = bytes4(m, o)?;
        o += 4;
        Some(a)
    } else {
        None
    };
    let blend = if has_blend { Some(bytes4(m, o)?) } else { None };

    let mut swapped_buf;
    let mat_for_layout = if le {
        let mut head = m.get(..64).context("a material past its block")?.to_vec();
        head[60..64].copy_from_slice(&bits.to_be_bytes());
        let size = material_layout::source_size(&head)?;
        swapped_buf = m.get(..size).context("a material past its block")?.to_vec();
        swapped_buf[60..64].copy_from_slice(&bits.to_be_bytes());
        &swapped_buf[..]
    } else {
        &m[..material_layout::source_size(m)?]
    };
    let forms = material_layout::programs(mat_for_layout)?
        .iter()
        .map(material_layout::form)
        .collect::<Result<Vec<_>>>()?;
    let (coord_map, has_stages) = material_layout::coord_map(mat_for_layout)?;
    Ok(UiMaterial {
        name,
        registers,
        constants,
        maps,
        srts,
        generators,
        channel,
        material_color,
        indirect_srts,
        alpha_compare,
        blend,
        forms,
        coord_map,
        has_stages,
    })
}

/// Vertex colours (four RGBA words), a material index and coordinate sets, as res::Picture and res::WindowContent
/// hold them from `at`; the sets follow the record.
fn read_picture(b: &[u8], at: usize, le: bool) -> Result<(UiPicture, usize)> {
    let mut vertex_colors = [[0u8; 4]; 4];
    for (i, c) in vertex_colors.iter_mut().enumerate() {
        *c = bytes4(b, at + 4 * i)?;
    }
    let material = u16_at(b, at + 16, le)?;
    let count = *b.get(at + 18).context("a coordinate count past its block")? as usize;
    let mut o = at + 20;
    let mut coords = Vec::with_capacity(count);
    for _ in 0..count {
        let f = floats_at::<8>(b, o, le)?;
        coords.push([[f[0], f[1]], [f[2], f[3]], [f[4], f[5]], [f[6], f[7]]]);
        o += 32;
    }
    Ok((UiPicture { vertex_colors, material, coords }, o))
}

/// A text box's UTF-16 text, each unit in host order. A layout's text is plain: a 0x1A unit (a message tag in a
/// message's text) is refused.
fn read_text(b: &[u8], at: usize, end: usize, le: bool) -> Result<Vec<u16>> {
    let bytes = b.get(at..end).context("text past its block")?;
    let mut out = Vec::with_capacity(bytes.len() / 2);
    for (i, pair) in bytes.chunks_exact(2).enumerate() {
        let unit = if le { u16::from_le_bytes([pair[0], pair[1]]) } else { u16::from_be_bytes([pair[0], pair[1]]) };
        if unit == 0x1A {
            bail!("text: a message tag at {:#x} (a layout's text is plain)", at + 2 * i);
        }
        out.push(unit);
    }
    Ok(out)
}

fn read_pane(block: &[u8], kind: &[u8; 4], parent: Option<usize>, le: bool) -> Result<UiPane> {
    let flag = *block.get(8).context("a short pane")?;
    let mut pane = UiPane {
        parent,
        visible: flag & 1 != 0,
        influenced_alpha: flag & 2 != 0,
        location_adjust: flag & 4 != 0,
        base_position: block[9],
        alpha: block[10],
        name: name_field(block, 12, 16)?,
        user_data: user_data(block.get(28..36).context("a short pane")?),
        translate: floats_at::<3>(block, 0x24, le)?,
        rotate: floats_at::<3>(block, 0x30, le)?,
        scale: floats_at::<2>(block, 0x3C, le)?,
        size: floats_at::<2>(block, 0x44, le)?,
        payload: UiPayload::Pane,
    };
    const BODY: usize = 0x4C;
    pane.payload = match kind {
        b"pan1" => UiPayload::Pane,
        b"bnd1" => UiPayload::Bounding,
        b"pic1" => UiPayload::Picture(read_picture(block, BODY, le)?.0),
        b"txt1" => {
            let text_bytes = u16_at(block, BODY + 2, le)?;
            let text_at = u32_at(block, BODY + 12, le)? as usize;
            let text = read_text(block, text_at, text_at + text_bytes as usize, le)?;
            UiPayload::TextBox(UiTextBox {
                buffer_bytes: u16_at(block, BODY, le)?,
                text_bytes,
                material: u16_at(block, BODY + 4, le)?,
                font: u16_at(block, BODY + 6, le)?,
                position: block[BODY + 8],
                alignment: block[BODY + 9],
                text,
                colors: [bytes4(block, BODY + 16)?, bytes4(block, BODY + 20)?],
                font_size: floats_at::<2>(block, BODY + 24, le)?,
                char_space: f32_at(block, BODY + 32, le)?,
                line_space: f32_at(block, BODY + 36, le)?,
            })
        }
        b"wnd1" => {
            let inflation = floats_at::<4>(block, BODY, le)?;
            let frame_count = *block.get(BODY + 16).context("a short window")? as usize;
            let content_at = u32_at(block, BODY + 20, le)? as usize;
            let table_at = u32_at(block, BODY + 24, le)? as usize;
            let content = read_picture(block, content_at, le)?.0;
            let frames = (0..frame_count)
                .map(|i| -> Result<(u16, u8)> {
                    let f = u32_at(block, table_at + 4 * i, le)? as usize;
                    Ok((u16_at(block, f, le)?, *block.get(f + 2).context("a short window frame")?))
                })
                .collect::<Result<Vec<_>>>()?;
            UiPayload::Window(UiWindow { inflation, content, frames })
        }
        _ => bail!("pane block {}", String::from_utf8_lossy(kind)),
    };
    Ok(pane)
}

/// A source pane's 8-byte user data field as the game reads it (a string, LayoutCoreUtil): the bytes before the zeros
/// that end it.
fn user_data(field: &[u8]) -> Vec<u8> {
    let end = field.iter().rposition(|&c| c != 0).map_or(0, |i| i + 1);
    field[..end].to_vec()
}

/// The first pane named `name` in tree order (Pane::FindPaneByName from the root, recursive).
fn find_pane(panes: &[UiPane], name: &str) -> Option<usize> {
    panes.iter().position(|p| p.name == name)
}

/// A source layout as the game's loader reads it (BE `RLYT` or Switch LE `TYLR`).
pub fn read_layout(bytes: &[u8]) -> Result<UiLayoutIr> {
    let le = if bytes.len() >= 16 && bytes.starts_with(b"RLYT") && bytes[4..6] == [0xFE, 0xFF] {
        false
    } else if bytes.len() >= 16 && bytes.starts_with(b"TYLR") && bytes[4..6] == [0xFF, 0xFE] {
        true
    } else {
        bail!("not a source layout");
    };
    let header = u16_at(bytes, 0xC, le)? as usize;
    let blocks = u16_at(bytes, 0xE, le)? as usize;
    let mut ir = UiLayoutIr::default();
    let mut parent: Option<usize> = None;
    let mut last: Option<usize> = None;
    let mut root_group_read = false;
    let mut group_level = 0;
    // Layout::Build: panes appended to the parent the last pas1 opened; the first pane is the root.
    let mut at = header;
    for _ in 0..blocks {
        let mut kind: [u8; 4] = bytes.get(at..at + 4).context("a block past the file's end")?.try_into()?;
        if le {
            kind.reverse();
        }
        let size = u32_at(bytes, at + 4, le)? as usize;
        let block = bytes.get(at..at + size).context("a block past the file's end")?;
        match &kind {
            b"lyt1" => {
                ir.centered = block[8] != 0;
                ir.size = floats_at::<2>(block, 12, le)?;
            }
            b"txl1" => ir.textures = name_table(block, le)?,
            b"fnl1" => ir.fonts = name_table(block, le)?,
            b"mat1" => {
                let count = u16_at(block, 8, le)? as usize;
                for i in 0..count {
                    ir.materials.push(read_material(block, u32_at(block, 12 + 4 * i, le)? as usize, le)?);
                }
            }
            b"pan1" | b"pic1" | b"txt1" | b"wnd1" | b"bnd1" => {
                if !ir.panes.is_empty() && parent.is_none() {
                    bail!("a second root pane");
                }
                ir.panes.push(read_pane(block, &kind, parent, le)?);
                last = Some(ir.panes.len() - 1);
            }
            b"pas1" => parent = last,
            b"pae1" => {
                last = parent;
                parent = parent.and_then(|p| ir.panes[p].parent);
            }
            b"grp1" => {
                if !root_group_read {
                    root_group_read = true;
                    ir.has_group_container = true;
                } else if group_level == 1 {
                    let name = name_field(block, 8, 16)?;
                    let count = u16_at(block, 24, le)? as usize;
                    let panes = (0..count)
                        .map(|i| name_field(block, 28 + 16 * i, 16))
                        .collect::<Result<Vec<_>>>()?
                        .iter()
                        .filter_map(|n| find_pane(&ir.panes, n))
                        .collect();
                    ir.groups.push(UiGroup { name, panes });
                }
            }
            b"grs1" => group_level += 1,
            b"gre1" => group_level -= 1,
            _ => {}
        }
        at += size;
    }
    // The tree order above holds only while every child block follows its parent's pas1: check it.
    for (i, p) in ir.panes.iter().enumerate() {
        if p.parent.is_some_and(|q| q >= i) {
            bail!("pane {} before its parent", p.name);
        }
    }
    Ok(ir)
}

/// Text in a pool, deduplicated; offsets from the pool's start.
#[derive(Default)]
struct Pool {
    bytes: Vec<u8>,
    at: HashMap<String, u32>,
}

impl Pool {
    fn add(&mut self, s: &str) -> u32 {
        if let Some(&at) = self.at.get(s) {
            return at;
        }
        let at = self.bytes.len() as u32;
        self.bytes.extend_from_slice(s.as_bytes());
        self.bytes.push(0);
        self.at.insert(s.to_owned(), at);
        at
    }
}

/// FNV-1a over a name's bytes: the game's lookup hashes the same way (Ui::nameHash).
pub fn name_hash(name: &str) -> u32 {
    let mut h = 0x811C_9DC5u32;
    for &b in name.as_bytes() {
        h = (h ^ u32::from(b)).wrapping_mul(0x0100_0193);
    }
    h
}

/// An open-addressed table over `names`: a power of two of slots, at least twice the count, each the first index
/// with that name plus one (0 empty); probing is linear. The same name later in the list is reached through the
/// record's next-same-name link, so the table holds a name once.
fn hash_table(names: &[&str]) -> Vec<u32> {
    let slots = (names.len() * 2).next_power_of_two().max(4);
    let mut table = vec![0u32; slots];
    let mut seen: HashMap<&str, ()> = HashMap::new();
    for (i, &n) in names.iter().enumerate() {
        if seen.insert(n, ()).is_some() {
            continue;
        }
        let mut s = name_hash(n) as usize & (slots - 1);
        while table[s] != 0 {
            s = (s + 1) & (slots - 1);
        }
        table[s] = i as u32 + 1;
    }
    table
}

/// For each name, the next index with the same name (NONE at the last).
fn same_name_links(names: &[&str]) -> Vec<u32> {
    let mut next = vec![NONE; names.len()];
    let mut last: HashMap<&str, usize> = HashMap::new();
    for (i, &n) in names.iter().enumerate() {
        if let Some(&p) = last.get(n) {
            next[p] = i as u32;
        }
        last.insert(n, i);
    }
    next
}

fn put32(out: &mut [u8], at: usize, v: u32) {
    out[at..at + 4].copy_from_slice(&v.to_le_bytes());
}

fn putf(out: &mut [u8], at: usize, v: &[f32]) {
    for (i, x) in v.iter().enumerate() {
        put32(out, at + 4 * i, x.to_bits());
    }
}

fn align(out: &mut Vec<u8>, n: usize) {
    while out.len() % n != 0 {
        out.push(0);
    }
}

fn append(out: &mut Vec<u8>, bytes: &[u8]) -> u32 {
    align(out, 4);
    let at = out.len() as u32;
    out.extend_from_slice(bytes);
    at
}

fn words16(v: &[u16]) -> Vec<u8> {
    v.iter().flat_map(|x| x.to_le_bytes()).collect()
}

fn words32(v: &[u32]) -> Vec<u8> {
    v.iter().flat_map(|x| x.to_le_bytes()).collect()
}

/// A counted list in a record: its length and, past 0 entries, the offset of its table.
fn put_list(out: &mut [u8], at: usize, count: usize, offset: u32) {
    put32(out, at, count as u32);
    put32(out, at + 4, if count == 0 { 0 } else { offset });
}

/// A table's bytes appended, its offset; 0 for none.
fn table(out: &mut Vec<u8>, bytes: &[u8]) -> u32 {
    if bytes.is_empty() {
        0
    } else {
        append(out, bytes)
    }
}

/// A form's record (UiFormData): its hashes, its three lists (the tables appended to `out`), the rows that are the
/// vertex program's, flags.
fn form_record(out: &mut Vec<u8>, f: &material_layout::LayoutForm) -> [u8; FORM] {
    let mut r = [0u8; FORM];
    r[0..8].copy_from_slice(&f.vertex.to_le_bytes());
    r[8..16].copy_from_slice(&f.pixel.to_le_bytes());
    put_list(&mut r, 16, f.rows.len(), table(out, &words32(&f.rows)));
    put_list(&mut r, 24, f.textures.len(), table(out, &f.textures));
    put_list(&mut r, 32, f.inputs.len(), table(out, &f.inputs));
    put32(&mut r, 40, f.vertex_rows as u32);
    r[44] = f.flags;
    r
}

fn picture_record(p: &UiPicture, out: &mut Vec<u8>) -> u32 {
    let mut r = vec![0u8; PICTURE];
    for (i, c) in p.vertex_colors.iter().enumerate() {
        r[4 * i..4 * i + 4].copy_from_slice(c);
    }
    put32(&mut r, 16, u32::from(p.material));
    let coords: Vec<f32> = p.coords.iter().flat_map(|q| q.iter().flat_map(|c| c.iter().copied())).collect();
    let coords_at = table(out, &words32(&coords.iter().map(|f| f.to_bits()).collect::<Vec<_>>()));
    put_list(&mut r, 20, p.coords.len(), coords_at);
    append(out, &r)
}

/// A material's blend in the renderer's terms (blend op, source factor, destination factor), as Material::Setup made it
/// at every draw before: none is source-alpha over; a layout's source factors 2 and 3 name the destination's colour;
/// a type other than add and subtract replaces.
fn blend_state(blend: Option<[u8; 4]>) -> [u8; 3] {
    match blend {
        None => [BLEND_ADD, FACTOR_SRC_ALPHA, FACTOR_INV_SRC_ALPHA],
        Some([kind, src, dst, _]) => [
            match kind {
                SOURCE_BLEND_ADD => BLEND_ADD,
                SOURCE_BLEND_SUBTRACT => BLEND_SUBTRACT,
                _ => BLEND_REPLACE,
            },
            match src {
                SOURCE_FACTOR_DST_COLOR => FACTOR_DST_COLOR,
                SOURCE_FACTOR_INV_DST_COLOR => FACTOR_INV_DST_COLOR,
                f => f,
            },
            dst,
        ],
    }
}

/// A coordinate generator as the draw uses it: whether it is a 2x4 matrix generator, and its matrix's slot among the
/// material's SRTs (NO_MATRIX for the identity).
fn generator_record(g: [u8; 3]) -> [u8; GENERATOR] {
    // A code below the first matrix names none: the identity, as the console's matrix list read it.
    let slot = if g[2] == SOURCE_MATRIX_IDENTITY || g[2] < SOURCE_MATRIX_FIRST { NO_MATRIX } else { (g[2] - SOURCE_MATRIX_FIRST) / 3 };
    [u8::from(g[0] == SOURCE_TEXGEN_2X4), slot, 0, 0]
}

/// Every index the layout's records hold, checked before it is written (P-230): a pane's parent before it, a picture's,
/// text box's and window frame's material, a text box's font, a map's texture, a coordinate's map, a group's panes.
fn check_indices(ir: &UiLayoutIr) -> Result<()> {
    let materials = ir.materials.len();
    let check_material = |what: &str, m: u16| -> Result<()> {
        if usize::from(m) >= materials {
            bail!("{what}: material {m} of {materials}");
        }
        Ok(())
    };
    for (i, p) in ir.panes.iter().enumerate() {
        if p.parent.is_some_and(|q| q >= i) {
            bail!("pane {}: its parent {} not before it", p.name, p.parent.unwrap_or(0));
        }
        if i > 0 && p.parent.is_none() {
            bail!("pane {}: a second root", p.name);
        }
        match &p.payload {
            UiPayload::Picture(pic) => check_material(&p.name, pic.material)?,
            UiPayload::TextBox(t) => {
                check_material(&p.name, t.material)?;
                if usize::from(t.font) >= ir.fonts.len() {
                    bail!("{}: font {} of {}", p.name, t.font, ir.fonts.len());
                }
            }
            UiPayload::Window(w) => {
                // A window's frames: one, two, four or eight (Window::GetFrameSize).
                if w.frames.len() > 8 {
                    bail!("{}: {} window frames", p.name, w.frames.len());
                }
                check_material(&p.name, w.content.material)?;
                for &(m, _) in &w.frames {
                    check_material(&p.name, m)?;
                }
            }
            UiPayload::Pane | UiPayload::Bounding => {}
        }
    }
    for m in &ir.materials {
        for map in &m.maps {
            if usize::from(map.texture) >= ir.textures.len() {
                bail!("material {}: texture {} of {}", m.name, map.texture, ir.textures.len());
            }
        }
        if let Some(&c) = m.coord_map.iter().find(|&&c| c != 255 && usize::from(c) >= m.maps.len()) {
            bail!("material {}: a coordinate's map {c} of {}", m.name, m.maps.len());
        }
    }
    for g in &ir.groups {
        if let Some(&p) = g.panes.iter().find(|&&p| p >= ir.panes.len()) {
            bail!("group {}: pane {p} of {}", g.name, ir.panes.len());
        }
    }
    Ok(())
}

/// The cooked layout.
///
/// Header (LAYOUT_HEADER bytes): magic, version, flags (bit 0 centred, bit 1 a group container), width, height; then (count, offset) for panes,
/// materials, textures, fonts, groups; the string pool's offset and size; the pane, material and group hash tables'
/// (slots, offset).
/// Material (MATERIAL bytes, in one run): name, next same name, flags, reserved[3], registers[3][4] (floats, the
/// renderer's: the file's signed register value / 255), constants[4][4], channel[2], reserved[2], material colour[4],
/// alpha compare (compare 0, compare 1, op, reference 0, reference 1, reserved[3]: the compares in the renderer's codes),
/// blend (op, source factor, destination factor in the renderer's codes, reserved), then the lists (count, offset): maps
/// (texture, wrap s, wrap t, min filter, mag filter, reserved[2]), SRTs (5 floats), generators (2x4, matrix slot or 255,
/// reserved[2]), indirect SRTs, coordinate map (a byte per coordinate); four forms (FORM bytes: shader pair hashes, lists
/// of rows (u32, the model's row codes), textures (u8) and inputs (u8), the count of rows that are the vertex program's,
/// flags).
/// Pane (PANE bytes): parent, first child, next sibling, subtree end (one past its last descendant), next same name
/// (u32, NONE none); kind, base position, alpha, visible, influenced alpha, location adjust, reserved[2]; name; user
/// data (count, offset); translate[3], rotate[3], scale[2], size[2]; payload offset; reserved.
pub fn write_layout(ir: &UiLayoutIr) -> Result<Vec<u8>> {
    let n = ir.panes.len();
    if n >= NONE as usize || ir.materials.len() >= NONE as usize {
        bail!("{n} panes, {} materials: past a 32-bit index", ir.materials.len());
    }
    check_indices(ir)?;
    let mut pool = Pool::default();
    let mut out = vec![0u8; LAYOUT_HEADER];

    // Tree links: children in file order.
    let mut first_child = vec![NONE; n];
    let mut next_sibling = vec![NONE; n];
    let mut last_child: Vec<Option<usize>> = vec![None; n];
    for (i, p) in ir.panes.iter().enumerate() {
        if let Some(q) = p.parent {
            match last_child[q] {
                Some(prev) => next_sibling[prev] = i as u32,
                None => first_child[q] = i as u32,
            }
            last_child[q] = Some(i);
        }
    }
    let mut subtree_end = vec![0u32; n];
    for i in (0..n).rev() {
        let mut end = i + 1;
        let mut c = first_child[i];
        while c != NONE {
            end = end.max(subtree_end[c as usize] as usize);
            c = next_sibling[c as usize];
        }
        subtree_end[i] = end as u32;
    }
    let pane_names: Vec<&str> = ir.panes.iter().map(|p| p.name.as_str()).collect();
    let pane_next = same_name_links(&pane_names);

    let mut payloads = Vec::with_capacity(n);
    for p in &ir.panes {
        let at = match &p.payload {
            UiPayload::Pane | UiPayload::Bounding => 0,
            UiPayload::Picture(pic) => picture_record(pic, &mut out),
            UiPayload::TextBox(t) => {
                let text_at = append(&mut out, &words16(&t.text));
                let mut r = vec![0u8; TEXT_BOX];
                put32(&mut r, 0, u32::from(t.buffer_bytes));
                put32(&mut r, 4, u32::from(t.text_bytes));
                put32(&mut r, 8, u32::from(t.material));
                put32(&mut r, 12, u32::from(t.font));
                r[16] = t.position;
                r[17] = t.alignment;
                put32(&mut r, 20, text_at);
                r[24..28].copy_from_slice(&t.colors[0]);
                r[28..32].copy_from_slice(&t.colors[1]);
                putf(&mut r, 32, &t.font_size);
                putf(&mut r, 40, &[t.char_space, t.line_space]);
                put32(&mut r, 48, t.text.len() as u32);
                append(&mut out, &r)
            }
            UiPayload::Window(w) => {
                let content = picture_record(&w.content, &mut out);
                let frames: Vec<u8> = w.frames.iter().flat_map(|&(m, flip)| {
                    let mut f = u32::from(m).to_le_bytes().to_vec();
                    f.extend_from_slice(&[flip, 0, 0, 0]);
                    f
                }).collect();
                debug_assert_eq!(frames.len(), WINDOW_FRAME * w.frames.len());
                let frames_at = table(&mut out, &frames);
                let mut r = vec![0u8; WINDOW];
                putf(&mut r, 0, &w.inflation);
                put32(&mut r, 16, content);
                put_list(&mut r, 20, w.frames.len(), frames_at);
                append(&mut out, &r)
            }
        };
        payloads.push(at);
    }

    let user_data: Vec<u32> = ir.panes.iter().map(|p| table(&mut out, &p.user_data)).collect();
    align(&mut out, 16);
    let panes_at = out.len();
    out.resize(panes_at + PANE * n, 0);
    for (i, p) in ir.panes.iter().enumerate() {
        let r = panes_at + PANE * i;
        put32(&mut out, r, p.parent.map_or(NONE, |q| q as u32));
        put32(&mut out, r + 4, first_child[i]);
        put32(&mut out, r + 8, next_sibling[i]);
        put32(&mut out, r + 12, subtree_end[i]);
        put32(&mut out, r + 16, pane_next[i]);
        out[r + 20] = match p.payload {
            UiPayload::Pane => KIND_PANE,
            UiPayload::Picture(_) => KIND_PICTURE,
            UiPayload::TextBox(_) => KIND_TEXT_BOX,
            UiPayload::Window(_) => KIND_WINDOW,
            UiPayload::Bounding => KIND_BOUNDING,
        };
        out[r + 21] = p.base_position;
        out[r + 22] = p.alpha;
        out[r + 23] = u8::from(p.visible);
        out[r + 24] = u8::from(p.influenced_alpha);
        out[r + 25] = u8::from(p.location_adjust);
        put32(&mut out, r + 28, pool.add(&p.name));
        put_list(&mut out, r + 32, p.user_data.len(), user_data[i]);
        putf(&mut out, r + 40, &p.translate);
        putf(&mut out, r + 52, &p.rotate);
        putf(&mut out, r + 64, &p.scale);
        putf(&mut out, r + 72, &p.size);
        put32(&mut out, r + 80, payloads[i]);
    }

    let material_names: Vec<&str> = ir.materials.iter().map(|m| m.name.as_str()).collect();
    let material_next = same_name_links(&material_names);
    // Each material's tables first (maps, SRTs, generators, indirect SRTs, coordinate map, and per form its rows,
    // textures and inputs), then the records in one run.
    let mut records = Vec::with_capacity(ir.materials.len());
    for (i, m) in ir.materials.iter().enumerate() {
        if m.forms.len() != FORMS {
            bail!("material {}: {} forms, not {FORMS}", m.name, m.forms.len());
        }
        let mut r = [0u8; MATERIAL];
        put32(&mut r, 0, pool.add(&m.name));
        put32(&mut r, 4, material_next[i]);
        r[8] = (u8::from(m.channel.is_some()) * MATERIAL_CHANNEL)
            | (u8::from(m.material_color.is_some()) * MATERIAL_COLOR)
            | (u8::from(m.alpha_compare.is_some()) * MATERIAL_ALPHA_COMPARE)
            | (u8::from(m.blend.is_some()) * MATERIAL_BLEND)
            | (u8::from(m.has_stages) * MATERIAL_STAGES);
        for (a, reg) in m.registers.iter().enumerate() {
            putf(&mut r, 12 + a * 16, &reg.map(|v| f32::from(v) / 255.0));
        }
        for (k, c) in m.constants.iter().enumerate() {
            r[60 + 4 * k..64 + 4 * k].copy_from_slice(c);
        }
        if let Some(c) = m.channel {
            r[76..78].copy_from_slice(&c);
        }
        if let Some(c) = m.material_color {
            r[80..84].copy_from_slice(&c);
        }
        if let Some([comp, op, ref0, ref1]) = m.alpha_compare {
            r[84..89].copy_from_slice(&[comp & 15, comp >> 4, op, ref0, ref1]);
        }
        r[92..95].copy_from_slice(&blend_state(m.blend));
        let maps: Vec<u8> = m
            .maps
            .iter()
            .flat_map(|map| {
                let mut b = u32::from(map.texture).to_le_bytes().to_vec();
                b.extend_from_slice(&[map.wrap_s, map.wrap_t, map.min_filter, map.mag_filter]);
                b
            })
            .collect();
        debug_assert_eq!(maps.len(), MAP * m.maps.len());
        let srts: Vec<u8> = words32(&m.srts.iter().flat_map(|s| s.iter().map(|f| f.to_bits())).collect::<Vec<_>>());
        let generators: Vec<u8> = m.generators.iter().flat_map(|&g| generator_record(g)).collect();
        let indirect: Vec<u8> = words32(&m.indirect_srts.iter().flat_map(|s| s.iter().map(|f| f.to_bits())).collect::<Vec<_>>());
        put_list(&mut r, 96, m.maps.len(), table(&mut out, &maps));
        put_list(&mut r, 104, m.srts.len(), table(&mut out, &srts));
        put_list(&mut r, 112, m.generators.len(), table(&mut out, &generators));
        put_list(&mut r, 120, m.indirect_srts.len(), table(&mut out, &indirect));
        put_list(&mut r, 128, m.coord_map.len(), table(&mut out, &m.coord_map));
        for (k, f) in m.forms.iter().enumerate() {
            let form = form_record(&mut out, f);
            r[136 + FORM * k..136 + FORM * (k + 1)].copy_from_slice(&form);
        }
        records.push(r);
    }
    align(&mut out, 16);
    let materials_at = out.len();
    for r in &records {
        out.extend_from_slice(r);
    }

    let textures: Vec<u32> = ir.textures.iter().map(|t| pool.add(t)).collect();
    let fonts: Vec<u32> = ir.fonts.iter().map(|f| pool.add(f)).collect();
    let textures_at = append(&mut out, &words32(&textures));
    let fonts_at = append(&mut out, &words32(&fonts));

    let group_names: Vec<&str> = ir.groups.iter().map(|g| g.name.as_str()).collect();
    let mut group_records = Vec::new();
    for g in &ir.groups {
        let members = table(&mut out, &words32(&g.panes.iter().map(|&p| p as u32).collect::<Vec<_>>()));
        group_records.push((pool.add(&g.name), g.panes.len() as u32, members));
    }
    let groups_at = append(&mut out, &group_records.iter().flat_map(|&(a, b, c)| words32(&[a, b, c])).collect::<Vec<_>>());

    let pane_table = hash_table(&pane_names);
    let material_table = hash_table(&material_names);
    let group_table = hash_table(&group_names);
    let pane_table_at = append(&mut out, &words32(&pane_table));
    let material_table_at = append(&mut out, &words32(&material_table));
    let group_table_at = append(&mut out, &words32(&group_table));
    let pool_at = append(&mut out, &pool.bytes);
    align(&mut out, 4);

    let header: [u32; 23] = [
        LAYOUT_MAGIC,
        VERSION,
        u32::from(ir.centered) | u32::from(ir.has_group_container) << 1,
        ir.size[0].to_bits(),
        ir.size[1].to_bits(),
        n as u32,
        panes_at as u32,
        ir.materials.len() as u32,
        materials_at as u32,
        ir.textures.len() as u32,
        textures_at,
        ir.fonts.len() as u32,
        fonts_at,
        ir.groups.len() as u32,
        groups_at,
        pool_at,
        pool.bytes.len() as u32,
        pane_table.len() as u32,
        pane_table_at,
        material_table.len() as u32,
        material_table_at,
        group_table.len() as u32,
        group_table_at,
    ];
    for (k, w) in header.iter().enumerate() {
        put32(&mut out, 4 * k, *w);
    }
    Ok(out)
}

#[derive(Clone, Debug, PartialEq)]
pub enum UiKeys {
    /// frame, value, slope.
    Hermite(Vec<[f32; 3]>),
    /// frame, value.
    Step(Vec<(f32, u16)>),
}

#[derive(Clone, Debug, PartialEq)]
pub struct UiTarget {
    pub id: u8,
    pub target: u8,
    pub keys: UiKeys,
}

#[derive(Clone, Debug, PartialEq)]
pub struct UiAnimInfo {
    /// 'RLPA', 'RLVI', 'RLVC', 'RLMC', 'RLTS', 'RLTP', 'RLIM' as the file's four characters.
    pub kind: [u8; 4],
    pub targets: Vec<UiTarget>,
}

#[derive(Clone, Debug, PartialEq)]
pub struct UiAnimContent {
    pub name: String,
    pub material: bool,
    pub infos: Vec<UiAnimInfo>,
}

#[derive(Clone, Debug, Default, PartialEq)]
pub struct UiAnimationIr {
    pub frame_size: u16,
    pub looped: bool,
    /// The texture-pattern files, by name.
    pub files: Vec<String>,
    pub contents: Vec<UiAnimContent>,
}

/// Step-key kinds (visibility and texture pattern); the rest are hermite (lyt_animation.cpp).
fn is_step(kind: &[u8; 4]) -> bool {
    kind == b"RLVI" || kind == b"RLTP"
}

/// A source layout animation's animation block (pai1), as AnimTransformBasic reads it (BE `RLAN` or Switch LE `NALR`).
pub fn read_animation(bytes: &[u8]) -> Result<UiAnimationIr> {
    let le = if bytes.len() >= 16 && bytes.starts_with(b"RLAN") && bytes[4..6] == [0xFE, 0xFF] {
        false
    } else if bytes.len() >= 16 && bytes.starts_with(b"NALR") && bytes[4..6] == [0xFF, 0xFE] {
        true
    } else {
        bail!("not a source layout animation");
    };
    let header = u16_at(bytes, 0xC, le)? as usize;
    let blocks = u16_at(bytes, 0xE, le)? as usize;
    let mut at = header;
    for _ in 0..blocks {
        let mut block_kind: [u8; 4] = bytes.get(at..at + 4).context("a block past the file's end")?.try_into()?;
        if le {
            block_kind.reverse();
        }
        let size = u32_at(bytes, at + 4, le)? as usize;
        let block = bytes.get(at..at + size).context("a block past the file's end")?;
        if &block_kind == b"pai1" {
            let frame_size = u16_at(block, 8, le)?;
            let looped = block[10] != 0;
            let file_count = u16_at(block, 12, le)? as usize;
            let content_count = u16_at(block, 14, le)? as usize;
            let contents_at = u32_at(block, 16, le)? as usize;
            // The file names: offsets from the table that follows the block header (detail::GetStrTableStr).
            let table = 20;
            let files = (0..file_count)
                .map(|i| c_string(block, table + u32_at(block, table + 4 * i, le)? as usize))
                .collect::<Result<Vec<_>>>()?;
            let mut contents = Vec::with_capacity(content_count);
            for c in 0..content_count {
                let ca = u32_at(block, contents_at + 4 * c, le)? as usize;
                let name = name_field(block, ca, 20)?;
                let info_count = *block.get(ca + 20).context("a short animation content")? as usize;
                let material = block[ca + 21] != 0;
                let mut infos = Vec::with_capacity(info_count);
                for k in 0..info_count {
                    let ia = ca + u32_at(block, ca + 24 + 4 * k, le)? as usize;
                    let mut kind: [u8; 4] = bytes4(block, ia)?;
                    if le {
                        kind.reverse();
                    }
                    let target_count = *block.get(ia + 4).context("a short animation info")? as usize;
                    let mut targets = Vec::with_capacity(target_count);
                    for t in 0..target_count {
                        let ta = ia + u32_at(block, ia + 8 + 4 * t, le)? as usize;
                        let key_count = u16_at(block, ta + 4, le)? as usize;
                        // Offsets may all name one record (M-157): each target read, and its keys, is charged.
                        super::budget::items(key_count as u64 + 1)?;
                        let keys_at = ta + u32_at(block, ta + 8, le)? as usize;
                        let keys = if is_step(&kind) {
                            UiKeys::Step(
                                (0..key_count)
                                    .map(|i| -> Result<(f32, u16)> {
                                        Ok((f32_at(block, keys_at + 8 * i, le)?, u16_at(block, keys_at + 8 * i + 4, le)?))
                                    })
                                    .collect::<Result<Vec<_>>>()?,
                            )
                        } else {
                            UiKeys::Hermite((0..key_count).map(|i| floats_at::<3>(block, keys_at + 12 * i, le)).collect::<Result<Vec<_>>>()?)
                        };
                        if key_count == 0 {
                            bail!("{name}: a curve with no keys");
                        }
                        targets.push(UiTarget { id: block[ta], target: block[ta + 1], keys });
                    }
                    infos.push(UiAnimInfo { kind, targets });
                }
                contents.push(UiAnimContent { name, material, infos });
            }
            return Ok(UiAnimationIr { frame_size, looped, files, contents });
        }
        at += size;
    }
    Ok(UiAnimationIr::default())
}

/// The cooked layout animation.
///
/// Header (40 bytes): magic, version, frame size, loop, file count and offset (string offsets), content count and
/// offset, pool offset and size. Content (16 bytes): name, material (0 pane, 1 material), info count, info offset.
/// Info (12 bytes): kind (the four characters as one word, 'RLPA' as C++ spells it), target count, target offset.
/// Target (16 bytes): id (u32), target, step (0 hermite, 1 step), reserved[2], key count, key offset. Hermite keys are
/// (frame, value, slope) floats; step keys (frame float, value u32). A texture-pattern key names one of the file's
/// images (checked: P-230).
pub fn write_animation(ir: &UiAnimationIr) -> Result<Vec<u8>> {
    for c in &ir.contents {
        for info in &c.infos {
            for t in &info.targets {
                let keys = match &t.keys {
                    UiKeys::Step(k) => k.len(),
                    UiKeys::Hermite(k) => k.len(),
                };
                if keys == 0 {
                    bail!("{}: a target without a key", c.name);
                }
            }
        }
        for info in c.infos.iter().filter(|i| &i.kind == b"RLTP") {
            for t in &info.targets {
                if let UiKeys::Step(keys) = &t.keys {
                    if let Some(&(_, v)) = keys.iter().find(|&&(_, v)| usize::from(v) >= ir.files.len()) {
                        bail!("{}: a texture-pattern key names image {v} of {}", c.name, ir.files.len());
                    }
                }
            }
        }
    }
    let mut pool = Pool::default();
    let mut out = vec![0u8; 40];
    let mut content_records = Vec::new();
    for c in &ir.contents {
        let mut info_records = Vec::new();
        for info in &c.infos {
            let mut target_records = Vec::new();
            for t in &info.targets {
                let (step, count, keys) = match &t.keys {
                    UiKeys::Hermite(k) => {
                        let flat: Vec<u32> = k.iter().flat_map(|x| x.iter().map(|f| f.to_bits())).collect();
                        (0u8, k.len(), append(&mut out, &words32(&flat)))
                    }
                    UiKeys::Step(k) => {
                        let flat: Vec<u8> = k
                            .iter()
                            .flat_map(|&(f, v)| {
                                let mut b = f.to_bits().to_le_bytes().to_vec();
                                b.extend_from_slice(&u32::from(v).to_le_bytes());
                                b
                            })
                            .collect();
                        (1u8, k.len(), append(&mut out, &flat))
                    }
                };
                let mut r = u32::from(t.id).to_le_bytes().to_vec();
                r.extend_from_slice(&[t.target, step, 0, 0]);
                r.extend_from_slice(&(count as u32).to_le_bytes());
                r.extend_from_slice(&keys.to_le_bytes());
                target_records.extend_from_slice(&r);
            }
            let targets_at = append(&mut out, &target_records);
            info_records.extend_from_slice(&words32(&[u32::from_be_bytes(info.kind), info.targets.len() as u32, targets_at]));
        }
        let infos_at = append(&mut out, &info_records);
        content_records.extend_from_slice(&words32(&[pool.add(&c.name), u32::from(c.material), c.infos.len() as u32, infos_at]));
    }
    let contents_at = append(&mut out, &content_records);
    let files: Vec<u32> = ir.files.iter().map(|f| pool.add(f)).collect();
    let files_at = append(&mut out, &words32(&files));
    let pool_at = append(&mut out, &pool.bytes);
    align(&mut out, 4);
    let header: [u32; 10] = [
        ANIMATION_MAGIC,
        VERSION,
        u32::from(ir.frame_size),
        u32::from(ir.looped),
        ir.files.len() as u32,
        files_at,
        ir.contents.len() as u32,
        contents_at,
        pool_at,
        pool.bytes.len() as u32,
    ];
    for (k, w) in header.iter().enumerate() {
        put32(&mut out, 4 * k, *w);
    }
    Ok(out)
}

#[cfg(test)]
#[path = "ui_layout_tests.rs"]
mod disc_tests;

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn hash_table_finds_every_first_name() {
        let names = ["RootPane", "PicA", "TxtB", "PicA", "N_Win"];
        let table = hash_table(&names);
        assert!(table.len().is_power_of_two() && table.len() >= 2 * names.len());
        for (i, n) in names.iter().enumerate() {
            let first = names.iter().position(|m| m == n).unwrap();
            let mut s = name_hash(n) as usize & (table.len() - 1);
            while table[s] != 0 && names[table[s] as usize - 1] != *n {
                s = (s + 1) & (table.len() - 1);
            }
            assert_eq!(table[s] as usize - 1, first, "{i} {n}");
        }
        assert_eq!(same_name_links(&names), vec![NONE, 3, NONE, NONE, NONE]);
    }

    #[test]
    fn name_hash_is_fnv1a() {
        assert_eq!(name_hash(""), 0x811C_9DC5);
        assert_eq!(name_hash("a"), 0xE40C_292C);
    }

    #[test]
    fn switch_tylr_and_nalr_cook_to_nlyt_and_nlan() {
        let romfs = std::path::Path::new(r"C:\Users\User\Downloads\Super Mario Galaxy (XCI)\romfs");
        if !romfs.exists() {
            return;
        }
        for rel in [
            "LayoutData/PictureBookChapter10.arc",
            "LayoutData/PictureBook.arc",
            "LayoutData/PictureBookButtons.arc",
            "LayoutData/PictureBookButton.arc",
        ] {
            let expanded = crate::cook::archive::expand(&std::fs::read(romfs.join(rel)).unwrap()).unwrap();
            let members = crate::cook::archive::members(&expanded).unwrap();
            for m in members {
                if m.bytes.starts_with(b"TYLR") {
                    let ir = read_layout(&m.bytes).unwrap();
                    assert!(!ir.panes.is_empty(), "{rel}/{}", m.path);
                    let nlyt = write_layout(&ir).unwrap();
                    assert_eq!(&nlyt[..4], b"NLYT", "{rel}/{}", m.path);
                } else if m.bytes.starts_with(b"NALR") {
                    let ir = read_animation(&m.bytes).unwrap();
                    let nlan = write_animation(&ir).unwrap();
                    assert_eq!(&nlan[..4], b"NLAN", "{rel}/{}", m.path);
                }
            }
        }
    }
}
