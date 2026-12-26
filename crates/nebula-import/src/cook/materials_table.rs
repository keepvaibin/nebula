//! What each surface of the game is made of: the substances (data/substances.tsv), the rows that give each surface one
//! (data/materials.tsv), the particles' (data/particles_substances.tsv), and the 64-byte record a renderer reads
//! (runtime/include/galaxy/render/pbr/surface_record.h, the same words).
//!
//! A surface is known by its signature and by nothing else: the split program (art_split.rs), the contents of the maps
//! it keeps and the constants that are not a tint. A model's coarse copy, its twins and its colours share a signature,
//! so they share a row. A row may be narrowed to one model, or one material of it, by that model's own key, with a
//! reason; the key is compared whole, never searched for words.
//!
//! The types here know nothing of the importer: text in, rows out.

use std::collections::{BTreeMap, HashMap};
use std::fmt;

/// A fault in a table: its file, its line and what is wrong.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct TableError {
    pub file: &'static str,
    pub line: usize,
    pub what: String,
}

impl fmt::Display for TableError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        write!(f, "{} line {}: {}", self.file, self.line, self.what)
    }
}

impl std::error::Error for TableError {}

/// A tab-separated table with a header line; `#` starts a comment line. A row may be shorter than the header: the cells
/// it leaves out are empty.
pub struct Table<'a> {
    file: &'static str,
    columns: Vec<&'a str>,
    rows: Vec<(usize, Vec<&'a str>)>,
}

impl<'a> Table<'a> {
    pub fn read(file: &'static str, text: &'a str, wanted: &[&str]) -> Result<Table<'a>, TableError> {
        let mut lines = text
            .lines()
            .enumerate()
            .map(|(n, l)| (n + 1, l.trim_end_matches('\r')))
            .filter(|(_, l)| !l.is_empty() && !l.starts_with('#'));
        let (line, head) = lines.next().ok_or(TableError { file, line: 1, what: "no header".into() })?;
        let columns: Vec<&str> = head.split('\t').collect();
        if let Some(missing) = wanted.iter().find(|w| !columns.contains(w)) {
            return Err(TableError { file, line, what: format!("no column {missing:?}") });
        }
        if let Some(other) = columns.iter().find(|c| !wanted.contains(c)) {
            return Err(TableError { file, line, what: format!("unknown column {other:?}") });
        }
        let mut rows = Vec::new();
        for (line, l) in lines {
            let cells: Vec<&str> = l.split('\t').collect();
            if cells.len() > columns.len() {
                return Err(TableError { file, line, what: format!("{} cells under {} columns", cells.len(), columns.len()) });
            }
            rows.push((line, cells));
        }
        Ok(Table { file, columns, rows })
    }
    pub fn rows(&self) -> impl Iterator<Item = Cells<'_, 'a>> {
        self.rows.iter().map(|(line, cells)| Cells { table: self, line: *line, cells })
    }
}

/// One row of a table.
pub struct Cells<'t, 'a> {
    table: &'t Table<'a>,
    pub line: usize,
    cells: &'t [&'a str],
}

impl<'a> Cells<'_, 'a> {
    pub fn fault(&self, what: impl Into<String>) -> TableError {
        TableError { file: self.table.file, line: self.line, what: what.into() }
    }
    pub fn text(&self, column: &str) -> &'a str {
        self.table.columns.iter().position(|c| *c == column).and_then(|k| self.cells.get(k)).map_or("", |c| c.trim())
    }
    /// A cell of `N` numbers apart by spaces; None: empty.
    pub fn numbers<const N: usize>(&self, column: &str) -> Result<Option<[f32; N]>, TableError> {
        let text = self.text(column);
        if text.is_empty() {
            return Ok(None);
        }
        let mut out = [0.0f32; N];
        let mut words = text.split_ascii_whitespace();
        for v in &mut out {
            *v = words
                .next()
                .and_then(|w| w.parse().ok())
                .filter(|v: &f32| v.is_finite())
                .ok_or_else(|| self.fault(format!("{column} {text:?} is not {N} numbers")))?;
        }
        if words.next().is_some() {
            return Err(self.fault(format!("{column} {text:?} is more than {N} numbers")));
        }
        Ok(Some(out))
    }
    pub fn number(&self, column: &str, or: f32, low: f32, high: f32) -> Result<f32, TableError> {
        let v = self.numbers::<1>(column)?.map_or(or, |v| v[0]);
        if (low..=high).contains(&v) {
            Ok(v)
        } else {
            Err(self.fault(format!("{column} {v} is not between {low} and {high}")))
        }
    }
}

/// What kind of thing a substance is.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash, PartialOrd, Ord)]
pub enum Family {
    Leaf,
    Earth,
    Stone,
    Wood,
    Metal,
    Paint,
    Plastic,
    Rubber,
    Cloth,
    Skin,
    Hair,
    Fur,
    Shell,
    Eye,
    Membrane,
    Ghost,
    Food,
    Glass,
    Gem,
    Ice,
    Snow,
    Liquid,
    Film,
    Water,
    Cloud,
    Lava,
    Star,
    Light,
    Mark,
    Sky,
    None,
}

const FAMILIES: [(&str, Family); 31] = [
    ("leaf", Family::Leaf),
    ("earth", Family::Earth),
    ("stone", Family::Stone),
    ("wood", Family::Wood),
    ("metal", Family::Metal),
    ("paint", Family::Paint),
    ("plastic", Family::Plastic),
    ("rubber", Family::Rubber),
    ("cloth", Family::Cloth),
    ("skin", Family::Skin),
    ("hair", Family::Hair),
    ("fur", Family::Fur),
    ("shell", Family::Shell),
    ("eye", Family::Eye),
    ("membrane", Family::Membrane),
    ("ghost", Family::Ghost),
    ("food", Family::Food),
    ("glass", Family::Glass),
    ("gem", Family::Gem),
    ("ice", Family::Ice),
    ("snow", Family::Snow),
    ("liquid", Family::Liquid),
    ("film", Family::Film),
    ("water", Family::Water),
    ("cloud", Family::Cloud),
    ("lava", Family::Lava),
    ("star", Family::Star),
    ("light", Family::Light),
    ("mark", Family::Mark),
    ("sky", Family::Sky),
    ("none", Family::None),
];

/// How light goes through a surface. The numbers are the record's.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash, PartialOrd, Ord)]
pub enum Transport {
    Opaque = 0,
    Thin = 1,
    Solid = 2,
    Medium = 3,
}

/// A surface's colour as its art gives it, in the art's own encoded values (sRGB): its map times a gain, and a base
/// the map stands on, each times the mesh's vertex colour or not. The game's programs mix nearly every surface so.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct ArtColour {
    /// -ART_MOST to ART_MOST: a map can darken what it lies on.
    pub gain: [f32; 3],
    pub base: [f32; 3],
    pub vertex_on_map: bool,
    pub vertex_on_base: bool,
    /// How much of its map's own light and dark it shows, 0 (white wherever the map is read) to 1 (the map as it is): a
    /// faint pattern the game lays over a painted mesh.
    pub detail: f32,
}

impl ArtColour {
    /// The map alone.
    pub const MAP: ArtColour = ArtColour { gain: [1.0; 3], base: [0.0; 3], vertex_on_map: false, vertex_on_base: false, detail: 1.0 };

    /// One colour (linear) and no map.
    pub fn even(colour: [f32; 3]) -> ArtColour {
        ArtColour { gain: colour.map(|v| encoded(f64::from(v)) as f32), ..ArtColour::MAP }
    }

    /// The art times `tint` (linear): in the art's own encoded values that is the factor's sRGB power, gain and base alike.
    pub fn tinted(&self, tint: [f32; 3]) -> ArtColour {
        let by = tint.map(|t| t.max(0.0).powf(1.0 / 2.4));
        let times = |v: [f32; 3]| [0, 1, 2].map(|k| v[k] * by[k]);
        ArtColour { gain: times(self.gain), base: times(self.base), ..*self }
    }

    /// The art over `under` (linear): what it adds to a dark grey of the picture (UNDER_ON). A record adds its base to
    /// the map in the art's own encoded values, so the same step barely moves a bright colour (a yellow patch keeps its
    /// hue) and turns a dark grey. A base that takes much of the map away (a steep line) stays with the corners' colour, as the
    /// map does: whole under a dark corner's map it took all of it (Freezeflame's snow terraces were black by their dark corners).
    pub fn over(&self, under: [f32; 3]) -> ArtColour {
        let takes = (0..3).any(|k| -self.base[k] > 0.25 * self.gain[k].abs());
        let base = [0, 1, 2].map(|k| self.base[k] + (encoded(UNDER_ON + f64::from(under[k])) - encoded(UNDER_ON)) as f32);
        ArtColour { base, vertex_on_base: self.vertex_on_base && takes, ..*self }
    }

    /// The colour where its map and its mesh are white: the albedo a furnace takes.
    pub fn open(&self) -> [f32; 3] {
        self.at([1.0; 3], [1.0; 3]).map(|v| v as f32)
    }

    /// The colour, linear, where the map is `texel` and the vertex colour `vertex`, both encoded: past white it comes down
    /// whole, its hue kept (surface_closure.hlsli pbr_art).
    pub fn at(&self, texel: [f64; 3], vertex: [f64; 3]) -> [f64; 3] {
        let c = self.mixed(texel, vertex).map(|v| v.max(0.0));
        let most = c[0].max(c[1]).max(c[2]).max(1.0);
        c.map(|v| super::debake::srgb_to_linear(v / most))
    }

    /// The same as light: each channel stops at white by itself, as the console's does (surface_closure.hlsli
    /// pbr_art_light).
    pub fn light_at(&self, texel: [f64; 3], vertex: [f64; 3]) -> [f64; 3] {
        self.mixed(texel, vertex).map(|v| super::debake::srgb_to_linear(v.clamp(0.0, 1.0)))
    }

    fn mixed(&self, texel: [f64; 3], vertex: [f64; 3]) -> [f64; 3] {
        let on = |flag: bool, k: usize| if flag { vertex[k] } else { 1.0 };
        let texel = texel.map(|t| 1.0 + (t - 1.0) * f64::from(self.detail));
        [0, 1, 2].map(|k| f64::from(self.gain[k]) * texel[k] * on(self.vertex_on_map, k) + f64::from(self.base[k]) * on(self.vertex_on_base, k))
    }
}

/// The dark grey (linear) a row's `under=` is measured on.
pub const UNDER_ON: f64 = 0.06;

/// sRGB's own curve, 0 to 1.
pub fn encoded(v: f64) -> f64 {
    let v = v.clamp(0.0, 1.0);
    if v <= 0.0031308 { v * 12.92 } else { 1.055 * v.powf(1.0 / 2.4) - 0.055 }
}

/// A surface's numbers, whole: what the closure takes (surface_closure.h `Surface`) before maps.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Surface {
    pub art: ArtColour,
    pub roughness: f32,
    pub metalness: f32,
    pub ior: f32,
    /// A metal's reflectance straight on and its tint near the edge.
    pub f0: [f32; 3],
    pub edge_tint: [f32; 3],
    /// The metal's reflectance is the art's own colour and not `f0`. A metal that is not holds no base of its art: a
    /// record has one word for the two.
    pub f0_from_art: bool,
    pub anisotropy: f32,
    /// Where the brush or the fibre runs, in turns of the tangent.
    pub brush: f32,
    pub coat: f32,
    pub coat_roughness: f32,
    pub coat_ior: f32,
    pub sheen: [f32; 3],
    pub sheen_roughness: f32,
    pub transport: Transport,
    pub through: [f32; 3],
    pub thin_spread: f32,
    pub depth: f32,
    pub scatter: [f32; 3],
    pub g: f32,
    pub film_nm: f32,
    /// cd/m2.
    pub emission: [f32; 3],
    /// How much of the cooked cavity the surface takes (0 to 1); it never touches direct light.
    pub cavity: f32,
    pub cover: u8,
    pub two_sided: bool,
    /// The mask map's green is how wet the surface is: the coat and the roughness follow it.
    pub wet_mask: bool,
    /// Two highlights along the fibre (hair).
    pub fibre: bool,
    /// The emission follows an animated colour.
    pub pulse: bool,
    /// Bindless slots (TextureSlot words): albedo, mask, normal, emission.
    pub texture: [u32; 4],
    /// The material's coordinate the albedo's map is read through, from 1, where that is not the first its stages read a colour through
    /// (rt_measure.rs base_coordinate, which the tracer moves a picture by); 0: that one.
    pub read_by: u8,
    pub height: Height,
    /// A thick liquid, whose own picture is its relief (rt_thick.hlsli); with a height map of a pack's there it is none.
    pub thick: Option<Thick>,
}

/// A thick liquid as the record names it, in the upper half of its height word where that names no height map.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Thick {
    pub kind: ThickKind,
    /// How light its colour map is in its hollows and on its ridges, 0 to 1 in 31 steps; either may be the lighter.
    pub hollow: f32,
    pub ridge: f32,
}

/// The kinds and their numbers are rt_thick.hlsli's (kThick*).
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum ThickKind {
    Slime = 1,
    Mud = 2,
    DarkMatter = 3,
    Honey = 4,
    /// Ice the game draws as solid (rt_ice.hlsli): the clear and the white, full of bubbles. Its hollows and ridges say how
    /// light its picture is where it is bare and where it is frosted; it may have none.
    Ice = 5,
    IceWhite = 6,
    Lava = 8,
    LavaCrust = 9,
}

/// Ice's index, and its skin's roughness where nothing lies on it (rt_ice.hlsli gives each place its own).
const ICE_INDEX: f32 = 1.31;
const ICE_SKIN: f32 = 0.15;

const THICK_KINDS: [(&str, ThickKind); 8] = [
    ("slime", ThickKind::Slime),
    ("mud", ThickKind::Mud),
    ("dark-matter", ThickKind::DarkMatter),
    ("honey", ThickKind::Honey),
    ("ice", ThickKind::Ice),
    ("ice-white", ThickKind::IceWhite),
    ("lava", ThickKind::Lava),
    ("lava-crust", ThickKind::LavaCrust),
];

impl Thick {
    /// Lava, whose colour map is the cook's own picture of it (lava_picture.rs).
    pub fn is_lava(&self) -> bool {
        matches!(self.kind, ThickKind::Lava | ThickKind::LavaCrust)
    }
    /// Ice, which is one body with a picture or without.
    pub fn is_ice(&self) -> bool {
        matches!(self.kind, ThickKind::Ice | ThickKind::IceWhite)
    }
    /// Ice the game draws as solid is one body whatever the row's substance: opaque (its depth is in its colour, rt_ice.hlsli),
    /// of ice's index, no second skin, and light that wanders in it: red the least and blue the most. By its bubbles and its
    /// own spectrum light goes 54, 94 and 306 units in the clear ice (1 / sqrt(3 taken (taken + turned back)), rt_ice.hlsli);
    /// the closure's wrap about a bend stands for less, so these are held short.
    fn settles(&self, s: &mut Surface) {
        (s.transport, s.through, s.depth, s.thin_spread) = (Transport::Opaque, [0.0; 3], 0.0, 0.0);
        (s.ior, s.roughness, s.metalness, s.coat, s.coat_roughness) = (ICE_INDEX, ICE_SKIN, 0.0, 0.0, 0.0);
        s.scatter = if self.kind == ThickKind::IceWhite { [6.0, 12.0, 20.0] } else { [8.0, 22.0, 55.0] };
        s.g = 0.0;
    }
    /// `KIND:HOLLOW:RIDGE`, or an ice's KIND alone, whose frost no picture says; then the picture of the model that is its relief where that is no map of its own material (a
    /// body whose lines lie on another layer over it).
    fn parse(text: &str) -> Option<(Thick, Option<String>)> {
        let mut parts = text.split(':');
        let name = parts.next()?;
        let kind = THICK_KINDS.iter().find(|k| k.0 == name)?.1;
        let bare = Thick { kind, hollow: 0.0, ridge: 0.0 };
        if bare.is_ice() && !text.contains(':') {
            return Some((bare, None));
        }
        let (hollow, ridge) = (parts.next()?, parts.next()?);
        let picture = parts.next().map(str::to_string);
        let light = |t: &str| t.parse::<f32>().ok().filter(|v| (0.0..=1.0).contains(v));
        let of = Thick { kind, hollow: light(hollow)?, ridge: light(ridge)? };
        // Two lights that fall on one step give no relief.
        let whole = parts.next().is_none() && picture.as_ref().is_none_or(|p| !p.is_empty());
        (whole && unorm(of.hollow, 5) != unorm(of.ridge, 5)).then_some((of, picture))
    }
    fn word(&self) -> u32 {
        u32::from(NO_HEIGHT) | (self.kind as u32) << 16 | unorm(self.hollow, 5) << 20 | unorm(self.ridge, 5) << 25
    }
    fn of_word(word: u32) -> Option<Thick> {
        let kind = THICK_KINDS.iter().find(|k| k.1 as u32 == word >> 16 & 15)?.1;
        (word as u16 == NO_HEIGHT).then(|| Thick { kind, hollow: from_unorm(word >> 20, 5), ridge: from_unorm(word >> 25, 5) })
    }
}

/// A pack's height map (`<name>_height`), none by default and free then.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Height {
    /// 0xFFFF: none.
    pub slot: u16,
    /// Units from its lowest to its highest, 0 to 64.
    pub scale: f32,
    /// The level that lies on the mesh, 0 to 1.
    pub mid: f32,
    pub mode: HeightMode,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum HeightMode {
    Auto = 0,
    Geometry = 1,
    Parallax = 2,
}

pub const NO_HEIGHT: u16 = 0xFFFF;
/// No texture in a slot.
pub const NO_TEXTURE: u32 = 0x000F_FFFF;

/// The most an art's gain or base is, either way.
pub const ART_MOST: f32 = 8.0;

/// The bits of a texture's word that name it.
pub const SLOT_BITS: u32 = (1 << 27) - 1;
/// The steps `ArtColour::detail` is held in: what it lacks of 1, in the normal map's word over its slot's bits, so a record
/// that says nothing shows its map whole.
pub const DETAIL_STEPS: u32 = 31;

/// A texture as the record names it: its place in the heap (20 bits), the mesh's coordinate (3) and its wraps (2 each).
pub fn texture_slot(index: u32, coordinate: u8, wrap: [u8; 2]) -> u32 {
    index.min(NO_TEXTURE) | u32::from(coordinate & 7) << 20 | u32::from(wrap[0] & 3) << 23 | u32::from(wrap[1] & 3) << 25
}

impl Default for Surface {
    fn default() -> Surface {
        Surface {
            art: ArtColour::MAP,
            roughness: 0.8,
            metalness: 0.0,
            ior: 1.5,
            f0: [0.0; 3],
            edge_tint: [1.0; 3],
            f0_from_art: false,
            anisotropy: 0.0,
            brush: 0.0,
            coat: 0.0,
            coat_roughness: 0.0,
            coat_ior: 1.5,
            sheen: [0.0; 3],
            sheen_roughness: 0.0,
            transport: Transport::Opaque,
            through: [0.0; 3],
            thin_spread: 0.0,
            depth: 0.0,
            scatter: [0.0; 3],
            g: 0.0,
            film_nm: 0.0,
            emission: [0.0; 3],
            cavity: 1.0,
            cover: 0,
            two_sided: false,
            wet_mask: false,
            fibre: false,
            pulse: false,
            texture: [NO_TEXTURE; 4],
            read_by: 0,
            height: Height { slot: NO_HEIGHT, scale: 0.0, mid: 0.5, mode: HeightMode::Auto },
            thick: None,
        }
    }
}

/// The record a shader loads: four loads of four words. The words are surface_record.h's, bit for bit
/// (surface_record_golden.txt holds both to it).
#[repr(C, align(16))]
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct SurfaceRecord {
    pub words: [u32; 16],
}

const _: () = assert!(std::mem::size_of::<SurfaceRecord>() == 64 && std::mem::align_of::<SurfaceRecord>() == 16);

fn unorm(v: f32, bits: u32) -> u32 {
    let most = ((1u32 << bits) - 1) as f32;
    (v.clamp(0.0, 1.0) * most + 0.5) as u32
}
fn from_unorm(v: u32, bits: u32) -> f32 {
    let most = (1u32 << bits) - 1;
    (v & most) as f32 / most as f32
}
/// A colour of 0 to 1 in ten bits a channel, by its square root: dark colours keep their steps.
fn colour10(c: [f32; 3]) -> u32 {
    unorm(c[0].max(0.0).sqrt(), 10) | unorm(c[1].max(0.0).sqrt(), 10) << 10 | unorm(c[2].max(0.0).sqrt(), 10) << 20
}
fn from_colour10(w: u32) -> [f32; 3] {
    [0, 10, 20].map(|s| from_unorm(w >> s, 10).powi(2))
}
/// Three numbers of -1 to 1 in ten bits each, evenly.
fn signed10(c: [f32; 3]) -> u32 {
    let part = |v: f32| ((v.clamp(-1.0, 1.0) * 511.0).round() as i32 as u32) & 1023;
    part(c[0]) | part(c[1]) << 10 | part(c[2]) << 20
}
fn from_signed10(w: u32) -> [f32; 3] {
    [0, 10, 20].map(|s| (((w >> s) << 22) as i32 >> 22).max(-511) as f32 / 511.0)
}
fn snorm8(v: f32) -> u32 {
    ((v.clamp(-1.0, 1.0) * 127.0).round() as i32 as u32) & 255
}
fn from_snorm8(v: u32) -> f32 {
    f32::from((v & 255) as u8 as i8).max(-127.0) / 127.0
}
/// Three numbers of one exponent (RGB9E5): 0 to 65,408.
pub fn shared_exponent(c: [f32; 3]) -> u32 {
    let c = c.map(|v| if v > 0.0 { v.min(65408.0) } else { 0.0 });
    let most = c[0].max(c[1]).max(c[2]).max(1.0 / 65536.0);
    // The power of two at or under it stands in its own bits: no logarithm is asked for, millions of times a sky.
    let mut e = (most.to_bits() >> 23) - 127 + 16;
    let step = |e: u32| f32::from_bits((e + 127 - 24) << 23);
    if (most / step(e) + 0.5) as u32 == 512 {
        e += 1;
    }
    let m = c.map(|v| (v / step(e) + 0.5) as u32);
    m[0] | m[1] << 9 | m[2] << 18 | e << 27
}
pub fn from_shared_exponent(w: u32) -> [f32; 3] {
    let step = 2f32.powi((w >> 27) as i32 - 24);
    [0, 9, 18].map(|s| ((w >> s) & 511) as f32 * step)
}

impl SurfaceRecord {
    pub fn pack(s: &Surface) -> SurfaceRecord {
        let bit = |b: bool, at: u32| u32::from(b) << at;
        let mut w = [0u32; 16];
        // The art's numbers over the least of 1, 2, 4 and 8 that holds them (bits 28 and 29 of word 11).
        let own_metal = s.metalness > 0.0 && !s.f0_from_art;
        let base = if own_metal { [0.0; 3] } else { s.art.base };
        let most = s.art.gain.iter().chain(&base).fold(0.0f32, |m, v| m.max(v.abs()));
        let step = [1.0, 2.0, 4.0].iter().take_while(|&&v| most > v).count() as u32;
        let held = |c: [f32; 3]| signed10(c.map(|v| v / (1u32 << step) as f32));
        w[0] = held(s.art.gain) | (s.transport as u32) << 30;
        w[1] = if own_metal { colour10(s.f0) } else { held(base) } | bit(s.f0_from_art, 30) | bit(s.fibre, 31);
        w[2] = colour10(s.edge_tint) | u32::from(s.cover & 3) << 30;
        w[3] = unorm(s.roughness, 8) | unorm(s.metalness, 8) << 8 | unorm(s.ior - 1.0, 8) << 16 | unorm(s.cavity, 8) << 24;
        w[4] = snorm8(s.anisotropy) | unorm(s.brush, 8) << 8 | unorm(s.coat, 8) << 16 | unorm(s.coat_roughness, 8) << 24;
        w[5] = unorm(s.coat_ior - 1.0, 8) | unorm(s.sheen_roughness, 8) << 8 | unorm(s.thin_spread, 8) << 16 | snorm8(s.g) << 24;
        w[6] = colour10(s.sheen) | bit(s.two_sided, 30) | bit(s.wet_mask, 31);
        w[7] = colour10(s.through) | bit(s.pulse, 30);
        // The depth in sixteenths of a unit, the film in sixteenths of a nanometre.
        w[8] = (s.depth * 16.0 + 0.5).clamp(0.0, 65535.0) as u32 | ((s.film_nm * 16.0 + 0.5).clamp(0.0, 65535.0) as u32) << 16;
        w[9] = shared_exponent(s.scatter);
        w[10] = shared_exponent(s.emission);
        w[11..15].copy_from_slice(&s.texture);
        w[11] = w[11] & SLOT_BITS | bit(s.art.vertex_on_map, 27) | step << 28 | bit(s.art.vertex_on_base, 30);
        w[12] = w[12] & SLOT_BITS | u32::from(s.read_by & 15) << 27;
        w[13] = w[13] & SLOT_BITS | unorm(1.0 - s.art.detail, 5) << 27;
        w[15] = u32::from(s.height.slot)
            | unorm((s.height.scale.max(0.0) / 64.0).sqrt(), 8) << 16
            | unorm(s.height.mid, 6) << 24
            | (s.height.mode as u32) << 30;
        if let Some(thick) = s.thick.filter(|_| s.height.slot == NO_HEIGHT) {
            w[15] = thick.word();
        }
        SurfaceRecord { words: w }
    }

    pub fn unpack(&self) -> Surface {
        let w = &self.words;
        let bit = |k: usize, at: u32| w[k] >> at & 1 != 0;
        let own_metal = w[3] >> 8 & 255 != 0 && !bit(1, 30);
        let opened = |w11: u32, w: u32| from_signed10(w).map(|v| v * (1u32 << (w11 >> 28 & 3)) as f32);
        let thick = Thick::of_word(w[15]);
        Surface {
            art: ArtColour {
                gain: opened(w[11], w[0]),
                base: if own_metal { [0.0; 3] } else { opened(w[11], w[1]) },
                vertex_on_map: bit(11, 27),
                vertex_on_base: bit(11, 30),
                detail: 1.0 - from_unorm(w[13] >> 27, 5),
            },
            transport: [Transport::Opaque, Transport::Thin, Transport::Solid, Transport::Medium][(w[0] >> 30) as usize],
            f0: if own_metal { from_colour10(w[1]) } else { [0.0; 3] },
            f0_from_art: bit(1, 30),
            fibre: bit(1, 31),
            edge_tint: from_colour10(w[2]),
            cover: (w[2] >> 30) as u8,
            roughness: from_unorm(w[3], 8),
            metalness: from_unorm(w[3] >> 8, 8),
            ior: 1.0 + from_unorm(w[3] >> 16, 8),
            cavity: from_unorm(w[3] >> 24, 8),
            anisotropy: from_snorm8(w[4]),
            brush: from_unorm(w[4] >> 8, 8),
            coat: from_unorm(w[4] >> 16, 8),
            coat_roughness: from_unorm(w[4] >> 24, 8),
            coat_ior: 1.0 + from_unorm(w[5], 8),
            sheen_roughness: from_unorm(w[5] >> 8, 8),
            thin_spread: from_unorm(w[5] >> 16, 8),
            g: from_snorm8(w[5] >> 24),
            sheen: from_colour10(w[6]),
            two_sided: bit(6, 30),
            wet_mask: bit(6, 31),
            through: from_colour10(w[7]),
            pulse: bit(7, 30),
            depth: (w[8] & 0xFFFF) as f32 / 16.0,
            film_nm: (w[8] >> 16) as f32 / 16.0,
            scatter: from_shared_exponent(w[9]),
            emission: from_shared_exponent(w[10]),
            texture: [w[11] & SLOT_BITS, w[12] & SLOT_BITS, w[13] & SLOT_BITS, w[14]],
            read_by: (w[12] >> 27 & 15) as u8,
            height: if thick.is_some() { Surface::default().height } else {
                Height {
                    slot: w[15] as u16,
                    scale: from_unorm(w[15] >> 16, 8).powi(2) * 64.0,
                    mid: from_unorm(w[15] >> 24, 6),
                    mode: [HeightMode::Auto, HeightMode::Geometry, HeightMode::Parallax, HeightMode::Auto][(w[15] >> 30) as usize],
                }
            },
            thick,
        }
    }
}

/// A substance.
#[derive(Clone, Debug, PartialEq)]
pub struct Substance {
    pub name: String,
    pub family: Family,
    /// The range of the mean albedo.
    pub albedo: [f32; 2],
    /// False: the enhanced and traced pictures do not draw it.
    pub drawn: bool,
    /// The least and the most light, cd/m2.
    pub emission: [f32; 2],
    pub surface: Surface,
    pub line: usize,
}

pub struct Substances {
    rows: Vec<Substance>,
    by_name: HashMap<String, usize>,
}

const SUBSTANCES: &str = "substances.tsv";

impl Substances {
    pub fn parse(text: &str) -> Result<Substances, TableError> {
        let table = Table::read(
            SUBSTANCES,
            text,
            &[
                "substance", "family", "albedo", "f0", "edge", "ior", "rough", "aniso", "coat", "sheen", "transport", "through", "spread",
                "depth", "scatter", "g", "film", "emission", "note",
            ],
        )?;
        let mut out = Substances { rows: Vec::new(), by_name: HashMap::new() };
        for c in table.rows() {
            let name = c.text("substance").to_string();
            if name.is_empty() {
                return Err(c.fault("no name"));
            }
            let family = FAMILIES
                .iter()
                .find(|(n, _)| *n == c.text("family"))
                .map(|f| f.1)
                .ok_or_else(|| c.fault(format!("unknown family {:?}", c.text("family"))))?;
            let albedo = c.numbers::<2>("albedo")?.ok_or_else(|| c.fault("no albedo range"))?;
            if !(0.02..=0.9).contains(&albedo[0]) || !(albedo[0]..=0.9).contains(&albedo[1]) {
                return Err(c.fault(format!("albedo {albedo:?} is not a range in 0.02 to 0.90")));
            }
            let f0 = c.numbers::<3>("f0")?;
            let (transport, drawn) = match c.text("transport") {
                "opaque" => (Transport::Opaque, true),
                "thin" => (Transport::Thin, true),
                "solid" => (Transport::Solid, true),
                "medium" => (Transport::Medium, true),
                "none" => (Transport::Opaque, false),
                other => return Err(c.fault(format!("unknown transport {other:?}"))),
            };
            let coat = c.numbers::<3>("coat")?.unwrap_or([0.0, 0.0, 1.5]);
            let sheen = c.numbers::<4>("sheen")?.unwrap_or([0.0; 4]);
            let through = c.numbers::<3>("through")?.unwrap_or([0.0; 3]);
            if transport != Transport::Opaque && through == [0.0; 3] {
                return Err(c.fault("light goes through it, but no colour is left"));
            }
            let depth = c.number("depth", 0.0, 0.0, 4095.0)?;
            if matches!(transport, Transport::Solid | Transport::Medium) && depth <= 0.0 {
                return Err(c.fault("a body needs a depth"));
            }
            let ends = [coat[0], coat[1], sheen[0], sheen[1], sheen[2], sheen[3]].into_iter().chain(through).chain(f0.unwrap_or_default());
            if ends.into_iter().any(|v| !(0.0..=1.0).contains(&v)) || !(1.0..=2.0).contains(&coat[2]) {
                return Err(c.fault("a share is not between 0 and 1"));
            }
            let emission = c.numbers::<2>("emission")?.unwrap_or([0.0; 2]);
            if !(0.0 <= emission[0] && emission[0] <= emission[1] && emission[1] <= 65408.0) {
                return Err(c.fault("the emission is not a range of cd/m2"));
            }
            let surface = Surface {
                roughness: c.number("rough", 0.8, 0.0, 1.0)?,
                metalness: if f0.is_some() { 1.0 } else { 0.0 },
                ior: c.number("ior", 1.5, 1.0, 2.0)?,
                f0: f0.unwrap_or_default(),
                edge_tint: c.numbers::<3>("edge")?.unwrap_or([1.0; 3]),
                anisotropy: c.number("aniso", 0.0, -1.0, 1.0)?,
                coat: coat[0],
                coat_roughness: coat[1],
                coat_ior: coat[2],
                sheen: [sheen[0], sheen[1], sheen[2]],
                sheen_roughness: sheen[3],
                transport,
                through,
                thin_spread: c.number("spread", 0.0, 0.0, 1.0)?,
                depth,
                scatter: c.numbers::<3>("scatter")?.unwrap_or([0.0; 3]),
                g: c.number("g", 0.0, -0.99, 0.99)?,
                film_nm: c.number("film", 0.0, 0.0, 4000.0)?,
                fibre: matches!(family, Family::Hair),
                ..Surface::default()
            };
            if out.by_name.insert(name.clone(), out.rows.len()).is_some() {
                return Err(c.fault(format!("{name:?} is in the table twice")));
            }
            out.rows.push(Substance { name, family, albedo, drawn, emission, surface, line: c.line });
        }
        Ok(out)
    }

    pub fn get(&self, name: &str) -> Option<&Substance> {
        self.by_name.get(name).map(|&k| &self.rows[k])
    }

    pub fn iter(&self) -> impl Iterator<Item = &Substance> {
        self.rows.iter()
    }
}

/// A surface's signature: the split program's hash, the kept maps' content hashes in the order the program names them,
/// and the constants that are not a tint, as bytes.
pub fn signature(program: u64, maps: &[u64], constants: &[u8], hash: &dyn Fn(&[u8]) -> u64) -> u64 {
    let mut bytes = Vec::with_capacity(8 + maps.len() * 8 + constants.len());
    bytes.extend(program.to_le_bytes());
    for m in maps {
        bytes.extend(m.to_le_bytes());
    }
    bytes.extend(constants);
    hash(&bytes)
}

/// Whether a person has looked at what a row says.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum State {
    Proposed,
    Verified,
}

/// What a row changes of its substance.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct Overrides {
    pub roughness: Option<f32>,
    pub anisotropy: Option<f32>,
    pub brush: Option<f32>,
    pub coat: Option<f32>,
    pub coat_roughness: Option<f32>,
    pub spread: Option<f32>,
    pub film: Option<f32>,
    pub depth: Option<f32>,
    /// cd/m2 at the art's brightest.
    pub emission: Option<f32>,
    /// A colour of its own, for an asset that has none (its only map was a painted reflection), linear.
    pub albedo: Option<[f32; 3]>,
    /// A colour under the art's own (linear), for a grey picture whose colour the game gave by its coloured lights alone
    /// (ArtColour::over).
    pub under: Option<[f32; 3]>,
    /// What the art's own colour is multiplied by (linear, 16 at most: a pale art under a dark base, the boss's egg; bright
    /// chrome whose art is dark, Space Junk's raft), before `under` (ArtColour::tinted).
    pub tint: Option<[f32; 3]>,
    pub through: Option<[f32; 3]>,
    /// The metal's reflectance is the art's colour.
    pub f0_from_art: bool,
    /// The metal's own reflectance (linear), for one that is a coloured metal of its own: a coin's dark face, a green wall.
    pub f0: Option<[f32; 3]>,
    /// The metal's own reflectance by the paint on its corners, for one whose only picture is its reflection
    /// (`f0=paint`): taken as its art it was traced black.
    pub f0_paint: bool,
    /// The picture that pushes the painted reflection about is the surface's pattern (`art=warp`): Freezeflame's
    /// slabs showed their tiles only by that push, and the reflection goes with the tracer.
    pub art_warp: bool,
    /// How many times that picture's light and dark is taken about its mean (`art=warp:4`): a bending map is faint.
    /// Below none (`art=warp:-2`) the two are turned over.
    pub warp_contrast: Option<f32>,
    /// The picture that pushes the painted reflection about is the surface's relief (`relief=warp:32`, units from its lowest
    /// to its highest): Melty Molten's rocks are a wet, cracked skin only by that push, and flat clay without it.
    pub relief: Option<f32>,
    /// Its own picture is the surface's grain (`art=grain`, `art=grain:2` at twice the contrast): a saucer's brushed lines,
    /// read through a coordinate the record cannot move and so left out of it as a flat colour.
    pub art_grain: bool,
    /// Its layers are one picture standing still (`art=still`, finished.rs plan): bricks and the arrows over them.
    pub art_still: bool,
    /// The paint on its corners is its own colour, none of it light (`art=whole`): the Observatory's floor, whose cream disc is a bright corner paint
    /// on white stone, lost over a third of it as painted light and was olive.
    pub art_whole: bool,
    /// The painted reflection's own mask says where the surface is wet.
    pub wet: bool,
    /// Its own picture is its relief, under a slow swell.
    pub thick: Option<Thick>,
    /// The model's picture that is the relief: in the record's place for the emission's map, whose light is 0.
    pub thick_picture: Option<String>,
    /// `open=PICTURE`: a mask the game moves over the surface to take it away (the library's door). At the game's rest it
    /// hides nothing, and the art is read as if the mask were white.
    pub open: Option<String>,
    /// A tube, a ring or a spot stands for the surface when its light is sampled.
    pub proxy: Option<Proxy>,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Proxy {
    Tube,
    Ring,
    Spot,
    Quad,
}

impl Overrides {
    fn parse(text: &str) -> Result<Overrides, String> {
        let mut out = Overrides::default();
        for word in text.split_ascii_whitespace() {
            let (key, value) = word.split_once('=').unwrap_or((word, ""));
            let number = |low: f32, high: f32| -> Result<Option<f32>, String> {
                match value.parse::<f32>() {
                    Ok(v) if (low..=high).contains(&v) => Ok(Some(v)),
                    _ => Err(format!("{word:?}: not a number between {low} and {high}")),
                }
            };
            let colour_to = |most: f32| -> Result<Option<[f32; 3]>, String> {
                let v: Vec<f32> = value.split(',').filter_map(|w| w.parse().ok()).filter(|v| (0.0..=most).contains(v)).collect();
                <[f32; 3]>::try_from(v).map(Some).map_err(|_| format!("{word:?}: not three numbers between 0 and {most}"))
            };
            let colour = || colour_to(1.0);
            match key {
                "rough" => out.roughness = number(0.0, 1.0)?,
                "aniso" => out.anisotropy = number(-1.0, 1.0)?,
                "brush" => out.brush = number(0.0, 1.0)?,
                "coat" => out.coat = number(0.0, 1.0)?,
                "coat_rough" => out.coat_roughness = number(0.0, 1.0)?,
                "spread" => out.spread = number(0.0, 1.0)?,
                "film" => out.film = number(0.0, 4000.0)?,
                "depth" => out.depth = number(0.0, 4095.0)?,
                "emission" => out.emission = number(0.0, 65408.0)?,
                "albedo" => out.albedo = colour()?,
                "under" => out.under = colour()?,
                "tint" => out.tint = colour_to(16.0)?,
                "through" => out.through = colour()?,
                "f0" if value == "art" => out.f0_from_art = true,
                "f0" if value == "paint" => (out.f0_from_art, out.f0_paint) = (true, true),
                "f0" => out.f0 = colour()?,
                "art" if value == "warp" => out.art_warp = true,
                "art" if value.starts_with("warp:") => match value[5..].parse::<f32>() {
                    // Under 1 the map's light and dark are weaker than it has them: a grain the game shows as sparse flecks.
                    Ok(v) if (0.2..=32.0).contains(&v.abs()) => (out.art_warp, out.warp_contrast) = (true, Some(v)),
                    _ => return Err(format!("{word:?}: not a contrast between 0.2 and 32, either way")),
                },
                "relief" => match value.strip_prefix("warp:").and_then(|v| v.parse::<f32>().ok()) {
                    Some(v) if (1.0..=64.0).contains(&v) => out.relief = Some(v),
                    _ => return Err(format!("{word:?}: not warp: and a height of 1 to 64 units")),
                },
                "art" if value == "grain" => out.art_grain = true,
                "art" if value.starts_with("grain:") => match value[6..].parse::<f32>() {
                    Ok(v) if (0.2..=8.0).contains(&v) => (out.art_grain, out.warp_contrast) = (true, Some(v)),
                    _ => return Err(format!("{word:?}: not a contrast between 0.2 and 8")),
                },
                "art" if value == "still" => out.art_still = true,
                "art" if value == "whole" => out.art_whole = true,
                "open" if !value.is_empty() => out.open = Some(value.to_string()),
                "wet" if value == "mask" => out.wet = true,
                "thick" => {
                    let (thick, picture) = Thick::parse(value).ok_or_else(|| {
                        format!("{word:?}: not a thick liquid's kind, then how light its picture is in its hollows and on its ridges, two lights that differ")
                    })?;
                    (out.thick, out.thick_picture) = (Some(thick), picture);
                }
                "proxy" => {
                    out.proxy = Some(match value {
                        "tube" => Proxy::Tube,
                        "ring" => Proxy::Ring,
                        "spot" => Proxy::Spot,
                        "quad" => Proxy::Quad,
                        _ => return Err(format!("{word:?}: not tube, ring, spot or quad")),
                    })
                }
                _ => return Err(format!("{word:?}: no such setting")),
            }
        }
        Ok(out)
    }
}

/// A row of materials.tsv.
#[derive(Clone, Debug, PartialEq)]
pub struct Row {
    pub signature: u64,
    /// Empty: every surface of the signature. Else the one model, or the one `model/material`, it is for.
    pub only: String,
    pub substance: String,
    pub set: Overrides,
    pub state: State,
    pub reason: String,
    /// The census's rules this row is excused from, by number: `C-03 C-08: why` in the reason.
    pub excused: Vec<u8>,
    pub line: usize,
}

/// The rules a reason excuses its row from: the words before its first colon, when each is `C-` and a number of 1 to 15.
fn excuses(reason: &str) -> Vec<u8> {
    let Some((words, why)) = reason.split_once(": ") else { return Vec::new() };
    let rules: Option<Vec<u8>> =
        words.split(' ').map(|w| w.strip_prefix("C-").filter(|n| n.len() == 2).and_then(|n| n.parse().ok()).filter(|n| (1..=15).contains(n))).collect();
    if why.trim().is_empty() { Vec::new() } else { rules.unwrap_or_default() }
}

/// The material a numbered copy is a copy of: `Metal_v(2)` of `Metal_v`; None for a name with no number. A row for a name
/// holds for its copies too, unless they have a row of their own.
pub fn copy_of(name: &str) -> Option<&str> {
    // C-13: the number a model file puts on a repeated material name, nothing about what the surface is.
    let (base, number) = name.strip_suffix(')')?.rsplit_once('(')?;
    (!base.is_empty() && !number.is_empty() && number.bytes().all(|b| b.is_ascii_digit())).then_some(base)
}

pub struct Materials {
    rows: Vec<Row>,
    by_key: HashMap<(u64, String), usize>,
}

const MATERIALS: &str = "materials.tsv";

impl Materials {
    pub fn parse(text: &str, substances: &Substances) -> Result<Materials, TableError> {
        let table = Table::read(MATERIALS, text, &["signature", "only", "substance", "set", "state", "reason", "seen on"])?;
        let mut out = Materials { rows: Vec::new(), by_key: HashMap::new() };
        for c in table.rows() {
            let signature = u64::from_str_radix(c.text("signature"), 16)
                .ok()
                .filter(|_| c.text("signature").len() == 16)
                .ok_or_else(|| c.fault("the signature is not 16 hex digits"))?;
            let substance = c.text("substance").to_string();
            let Some(of) = substances.get(&substance) else {
                return Err(c.fault(format!("no substance {substance:?}")));
            };
            let only = c.text("only").to_string();
            let reason = c.text("reason").to_string();
            if !only.is_empty() && reason.is_empty() {
                return Err(c.fault("a row for one model needs a reason"));
            }
            let set = Overrides::parse(c.text("set")).map_err(|e| c.fault(e))?;
            if let Some(e) = set.emission.filter(|e| !(of.emission[0]..=of.emission[1]).contains(e)) {
                return Err(c.fault(format!("{e} cd/m2 is outside what {substance} gives, {} to {}", of.emission[0], of.emission[1])));
            }
            let excused = excuses(&reason);
            if excused.is_empty() && reason.starts_with("C-") {
                return Err(c.fault("the reason begins as an excuse and is none: C-nn: and why"));
            }
            let row = Row {
                signature,
                only: only.clone(),
                substance,
                set,
                state: match c.text("state") {
                    "verified" => State::Verified,
                    "proposed" => State::Proposed,
                    other => return Err(c.fault(format!("state {other:?} is not proposed or verified"))),
                },
                reason,
                excused,
                line: c.line,
            };
            if out.by_key.insert((signature, only), out.rows.len()).is_some() {
                return Err(c.fault("the signature has a row already"));
            }
            out.rows.push(row);
        }
        Ok(out)
    }

    /// Rows made elsewhere than in a table's text (a test's). Of two with one key the later stands.
    pub fn from_rows(rows: Vec<Row>) -> Materials {
        let by_key = rows.iter().enumerate().map(|(k, r)| ((r.signature, r.only.clone()), k)).collect();
        Materials { rows, by_key }
    }

    /// The row of a surface: its material's own, its model's, or its signature's. A numbered copy with no row of its own
    /// takes the row of the material it copies (`copy_of`).
    pub fn row(&self, signature: u64, model: &str, material: &str) -> Option<&Row> {
        let get = |only: String| self.by_key.get(&(signature, only)).map(|&k| &self.rows[k]);
        get(format!("{model}/{material}"))
            .or_else(|| get(format!("{model}/{}", copy_of(material)?)))
            .or_else(|| get(model.to_string()))
            .or_else(|| get(String::new()))
    }

    pub fn iter(&self) -> impl Iterator<Item = &Row> {
        self.rows.iter()
    }
}

/// A surface's numbers: its substance's with the row's changes, and its art's colour. What gives light gives it in the
/// art's colour: a record whose emission is read by the albedo's own map (or neither by one) says so.
pub fn surface(row: &Row, substance: &Substance, art: ArtColour) -> Surface {
    let mut s = substance.surface;
    let set = &row.set;
    s.art = set.albedo.map_or(art, ArtColour::even);
    s.roughness = set.roughness.unwrap_or(s.roughness);
    s.anisotropy = set.anisotropy.unwrap_or(s.anisotropy);
    s.brush = set.brush.unwrap_or(s.brush);
    s.coat = set.coat.unwrap_or(s.coat);
    s.coat_roughness = set.coat_roughness.unwrap_or(s.coat_roughness);
    s.thin_spread = set.spread.unwrap_or(s.thin_spread);
    s.film_nm = set.film.unwrap_or(s.film_nm);
    s.depth = set.depth.unwrap_or(s.depth);
    s.through = set.through.unwrap_or(s.through);
    // A sheet its row says lets nothing through (`through=0,0,0`) is opaque: a lawn over the ground, a hedge's face, a
    // canopy's or a cactus's skin over its body. No light comes through it from behind, and its blades send light back
    // from many deep: cooked thin, its front took (1 - through) of its colour and the light behind came back grey (Beach
    // Bowl's and Honeyhive's lawns grey-olive, owner 12-17). What the row says, not how the game culls the draw: a leaf
    // card, a petal or a wing drawn one-sided still lets light through, its far side's own (rt_shade.hlsli rt_rear_light).
    if s.transport == Transport::Thin && set.through == Some([0.0; 3]) {
        s.transport = Transport::Opaque;
    }
    s.f0_from_art = set.f0_from_art;
    s.f0 = set.f0.unwrap_or(s.f0);
    s.wet_mask = set.wet;
    s.thick = set.thick;
    if let Some(ice) = s.thick.filter(Thick::is_ice) {
        ice.settles(&mut s);
    }
    // With none given, the middle of what the substance gives, by its steps and not its sum.
    let give = set.emission.unwrap_or((substance.emission[0] * substance.emission[1]).sqrt());
    s.emission = [give; 3];
    s
}

/// What a particle is made of, as its effect's row says it.
#[derive(Clone, Debug, PartialEq)]
pub struct Particle {
    pub effect: String,
    pub substance: String,
    pub light: ParticleLight,
    /// cd/m2 at the brightest of its sprite, or 0.
    pub emission: f32,
    /// The models whose own surface gives this light already: started on one of them the particle is seen and adds none.
    pub owners: Vec<String>,
    pub line: usize,
}

/// Where a particle's light goes.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum ParticleLight {
    /// It gives none.
    None,
    /// One light for the emitter, by the area and the radiance of its live particles.
    Own,
    /// The same along its ribbon, or round its ring.
    Tube,
    Ring,
}

/// A particle's substance: its shading by kind.
#[derive(Clone, Copy, Debug, PartialEq, Eq, PartialOrd, Ord, Hash)]
pub enum ParticleKind {
    /// Smoke, steam, dust, powder, the faint trail of something fast: a medium.
    Puff,
    /// Drops and splash.
    Drop,
    /// Leaves, shards, feathers, stones: the parent's surface on a card.
    Debris,
    Fire,
    Spark,
    Beam,
    /// A puff that takes light away.
    Dark,
    /// An emote, a counter, a mark: at paper white, after the tone map.
    Mark,
}

/// The particle substances by name, and whether each gives light.
pub const PARTICLE_SUBSTANCES: [(&str, ParticleKind, bool); 15] = [
    ("smoke", ParticleKind::Puff, false),
    ("steam", ParticleKind::Puff, false),
    ("dust", ParticleKind::Puff, false),
    ("streak", ParticleKind::Puff, false),
    ("drops", ParticleKind::Drop, false),
    ("bubbles", ParticleKind::Drop, false),
    ("debris", ParticleKind::Debris, false),
    ("leaves", ParticleKind::Debris, false),
    ("ice-chips", ParticleKind::Debris, false),
    ("fire", ParticleKind::Fire, true),
    ("sparkle", ParticleKind::Spark, true),
    ("glow", ParticleKind::Spark, true),
    ("beam", ParticleKind::Beam, true),
    ("dark-puff", ParticleKind::Dark, false),
    ("mark", ParticleKind::Mark, false),
];

pub struct Particles {
    rows: BTreeMap<String, Particle>,
}

const PARTICLES: &str = "particles_substances.tsv";

impl Particles {
    pub fn parse(text: &str) -> Result<Particles, TableError> {
        let table = Table::read(PARTICLES, text, &["effect", "substance", "light", "emission", "owner", "note"])?;
        let mut rows = BTreeMap::new();
        for c in table.rows() {
            let effect = c.text("effect").to_string();
            let substance = c.text("substance").to_string();
            let Some(&(_, _, gives)) = PARTICLE_SUBSTANCES.iter().find(|s| s.0 == substance) else {
                return Err(c.fault(format!("no particle substance {substance:?}")));
            };
            let owners: Vec<String> = c.text("owner").split_ascii_whitespace().map(str::to_string).collect();
            let light = match c.text("light") {
                "" => ParticleLight::None,
                "own" => ParticleLight::Own,
                "tube" => ParticleLight::Tube,
                "ring" => ParticleLight::Ring,
                other => return Err(c.fault(format!("light {other:?} is not own, tube or ring"))),
            };
            let emission = c.number("emission", 0.0, 0.0, 65408.0)?;
            if (emission > 0.0) != gives || (light != ParticleLight::None && !gives) {
                return Err(c.fault(format!("{substance} {} light", if gives { "gives" } else { "gives no" })));
            }
            if light == ParticleLight::None && !owners.is_empty() {
                return Err(c.fault("it lights nothing, so no model gives its light for it"));
            }
            if rows.insert(effect.clone(), Particle { effect, substance, light, emission, owners, line: c.line }).is_some() {
                return Err(c.fault("the effect has a row already"));
            }
        }
        Ok(Particles { rows })
    }
    pub fn get(&self, effect: &str) -> Option<&Particle> {
        self.rows.get(effect)
    }
    pub fn iter(&self) -> impl Iterator<Item = &Particle> {
        self.rows.values()
    }
    pub fn kind(substance: &str) -> Option<ParticleKind> {
        PARTICLE_SUBSTANCES.iter().find(|s| s.0 == substance).map(|s| s.1)
    }
}

/// The tables the importer ships.
pub struct Shipped {
    pub substances: Substances,
    pub materials: Materials,
    pub particles: Particles,
}

pub fn shipped() -> Result<Shipped, TableError> {
    let substances = Substances::parse(include_str!("../../data/substances.tsv"))?;
    let materials = Materials::parse(include_str!("../../data/materials.tsv"), &substances)?;
    let particles = Particles::parse(include_str!("../../data/particles_substances.tsv"))?;
    Ok(Shipped { substances, materials, particles })
}

#[cfg(test)]
mod tests {
    use super::*;

    /// The exponent out of a number's bits is the logarithm's, whatever the number.
    #[test]
    fn a_shared_exponent_is_the_logarithms() {
        let rule = |c: [f32; 3]| -> u32 {
            let c = c.map(|v| if v > 0.0 { v.min(65408.0) } else { 0.0 });
            let most = c[0].max(c[1]).max(c[2]);
            let mut e = (most.max(1.0 / 65536.0).log2().floor() as i32).max(-16) + 1 + 15;
            if (most / 2f32.powi(e - 24) + 0.5) as u32 == 512 {
                e += 1;
            }
            let step = 2f32.powi(e - 24);
            let m = c.map(|v| (v / step + 0.5) as u32);
            m[0] | m[1] << 9 | m[2] << 18 | (e as u32) << 27
        };
        let mut n = 0x9E37_79B9u32;
        let mut any = || {
            n = n.wrapping_mul(1_664_525).wrapping_add(1_013_904_223);
            n
        };
        // Both sides of every power of two, by some steps of the last bit; then numbers of any bits.
        for power in -20..20 {
            for off in -40_000i32..=40_000 {
                let v = f32::from_bits((2f32.powi(power).to_bits() as i32 + off * if off % 2 == 0 { 1 } else { 97 }) as u32);
                for c in [[v; 3], [v, v * 0.7, 0.0], [0.0, v * 0.01, v]] {
                    assert_eq!(shared_exponent(c), rule(c), "{c:?}");
                }
            }
        }
        for _ in 0..1_000_000 {
            let c = [any(), any(), any()].map(f32::from_bits);
            assert_eq!(shared_exponent(c), rule(c), "{c:?}");
        }
        for c in [[0.0; 3], [-0.0; 3], [f32::NAN, 1.0, f32::INFINITY], [f32::MIN_POSITIVE / 2.0; 3], [65408.0, 65407.9, 1e30]] {
            assert_eq!(shared_exponent(c), rule(c), "{c:?}");
        }
    }

    const HEAD: &str = "substance\tfamily\talbedo\tf0\tedge\tior\trough\taniso\tcoat\tsheen\ttransport\tthrough\tspread\tdepth\tscatter\tg\tfilm\temission\tnote\n";

    fn two() -> Substances {
        Substances::parse(&format!("{HEAD}rock\tstone\t0.05 0.5\t\t\t1.5\t0.85\t\t\t\topaque\ngem\tgem\t0.02 0.9\t\t\t1.55\t0.05\t\t\t\tsolid\t0.5 0.5 0.5\t\t40\t\t\t\t0 80\n")).unwrap()
    }

    #[test]
    fn the_shipped_substances_are_read_and_are_more_than_thirty() {
        let s = Substances::parse(include_str!("../../data/substances.tsv")).unwrap();
        assert!(s.iter().count() >= 30);
        for x in s.iter() {
            // What the record holds is what the table says, to its steps.
            let back = SurfaceRecord::pack(&x.surface).unpack();
            assert!((back.roughness - x.surface.roughness).abs() <= 0.5 / 255.0 + 1e-6, "{}", x.name);
            assert!((back.ior - x.surface.ior).abs() <= 0.5 / 255.0 + 1e-6, "{}", x.name);
            assert!((back.depth - x.surface.depth).abs() <= 1.0 / 32.0 && (back.film_nm - x.surface.film_nm).abs() <= 1.0 / 32.0);
            assert_eq!((back.transport, back.fibre), (x.surface.transport, x.surface.fibre));
        }
    }

    #[test]
    fn a_faulty_table_is_refused_by_its_line() {
        let bad = |row: &str| Substances::parse(&format!("# a note\n{HEAD}{row}\n")).err().unwrap();
        assert_eq!(bad("rock\tstone\t0.0 0.5\t\t\t1.5\t0.9\t\t\t\topaque").line, 3);
        assert!(bad("rock\tpebble\t0.1 0.5").what.contains("family"));
        assert!(bad("glass\tglass\t0.1 0.5\t\t\t1.5\t0\t\t\t\tsolid\t1 1 1").what.contains("depth"));
        assert!(bad("glass\tglass\t0.1 0.5\t\t\t1.5\t0\t\t\t\tthin").what.contains("colour"));
        let s = two();
        let rows = |text: &str| Materials::parse(&format!("signature\tonly\tsubstance\tset\tstate\treason\tseen on\n{text}"), &s);
        assert!(rows("00000000000000aa\t\trock\t\tverified\n00000000000000aa\t\tgem\t\tverified\n").err().unwrap().what.contains("already"));
        assert!(rows("00000000000000aa\tcrate\trock\t\tverified\n").err().unwrap().what.contains("reason"));
        assert!(rows("00000000000000aa\t\tlead\t\tverified\n").err().unwrap().what.contains("no substance"));
        assert!(rows("00000000000000aa\t\trock\tshiny=1\tverified\n").err().unwrap().what.contains("no such setting"));
        // A dark art is lifted to bright chrome by a tint of 14 (Space Junk's raft); past 16 it is a slip of the pen.
        assert!(rows("00000000000000aa\t\trock\ttint=14.1,8.7,6.2\tverified\n").is_ok());
        assert!(rows("00000000000000aa\t\trock\ttint=17,1,1\tverified\n").is_err());
        assert!(rows("aa\t\trock\t\tverified\n").is_err() && rows("00000000000000aa\t\trock\t\tmaybe\n").is_err());
    }

    #[test]
    fn the_narrowest_row_is_taken() {
        let s = two();
        let m = Materials::parse(
            "signature\tonly\tsubstance\tset\tstate\treason\tseen on\n00000000000000aa\t\trock\trough=0.5\tverified\n00000000000000aa\tship/Hull\tgem\t\tproposed\tits hull is one\n",
            &s,
        )
        .unwrap();
        assert_eq!(m.row(0xaa, "ship", "Deck").unwrap().substance, "rock");
        assert_eq!(m.row(0xaa, "ship", "Hull").unwrap().substance, "gem");
        assert!(m.row(0xab, "ship", "Hull").is_none());
        let row = m.row(0xaa, "a", "b").unwrap();
        let x = surface(row, s.get("rock").unwrap(), ArtColour::even([0.2, 0.3, 0.4]));
        assert_eq!((x.roughness, x.emission), (0.5, [0.0; 3]));
        let colour = x.art.at([1.0; 3], [0.0; 3]);
        assert!(colour.iter().zip([0.2, 0.3, 0.4]).all(|(a, b)| (a - b).abs() < 1e-6), "{colour:?}");
    }

    #[test]
    fn a_numbered_copy_takes_its_materials_row_unless_it_has_its_own() {
        let s = two();
        let m = Materials::parse(
            "signature\tonly\tsubstance\tset\tstate\treason\tseen on\n00000000000000aa\t\trock\t\tverified\n00000000000000aa\tship/Hull\tgem\t\tproposed\tits hull is one\n00000000000000aa\tship/Hull(3)\trock\trough=0.1\tproposed\tthe third is not\n",
            &s,
        )
        .unwrap();
        assert_eq!(m.row(0xaa, "ship", "Hull(2)").unwrap().substance, "gem");
        assert_eq!(m.row(0xaa, "ship", "Hull(3)").unwrap().set.roughness, Some(0.1));
        assert_eq!(m.row(0xaa, "ship", "Deck(2)").unwrap().substance, "rock");
        assert_eq!((copy_of("Hull(2)"), copy_of("Hull"), copy_of("Hull(x)"), copy_of("(2)")), (Some("Hull"), None, None, None));
    }

    #[test]
    fn a_particles_light_is_its_own_or_its_owners() {
        let p = |row: &str| Particles::parse(&format!("effect\tsubstance\tlight\temission\towner\tnote\n{row}\n"));
        assert_eq!(p("Torch\tfire\town\t500\tlamp post").unwrap().get("Torch").unwrap().owners, ["lamp", "post"]);
        assert!(p("Torch\tfire\t\t500\tlamp").is_err() && p("Torch\tsmoke\town\t0").is_err() && p("Torch\tsmoke\t\t5").is_err());
    }

    #[test]
    fn the_record_is_the_golden_file_s() {
        let golden = include_str!("../../../../runtime/src/render/pbr/surface_record_golden.txt");
        let mut count = 0;
        let substances = Substances::parse(include_str!("../../data/substances.tsv")).unwrap();
        for line in golden.lines().filter(|l| !l.starts_with('#') && !l.is_empty()) {
            let (name, words) = line.split_once('\t').unwrap();
            let want: Vec<u32> = words.split(' ').map(|w| u32::from_str_radix(w, 16).unwrap()).collect();
            let s = golden_surface(&substances, name);
            assert_eq!(SurfaceRecord::pack(&s).words.to_vec(), want, "{name}");
            assert_eq!(SurfaceRecord::pack(&SurfaceRecord::pack(&s).unpack()).words.to_vec(), want, "{name}: packing what was unpacked");
            count += 1;
        }
        assert_eq!(count, substances.iter().count() + 1, "one line a substance, and the full one");
    }

    /// A substance's own record, or `every field`: one with every field set.
    fn golden_surface(substances: &Substances, name: &str) -> Surface {
        if name != "every field" {
            let x = substances.get(name).unwrap();
            return Surface { emission: [x.emission[1]; 3], ..x.surface };
        }
        Surface {
            art: ArtColour { gain: [0.4, -2.0, 3.6], base: [0.25, 1.5, -0.5], vertex_on_map: true, vertex_on_base: true, detail: 1.0 },
            roughness: 0.3,
            metalness: 1.0,
            ior: 1.66,
            edge_tint: [0.9, 0.8, 0.7],
            f0_from_art: true,
            anisotropy: -0.5,
            brush: 0.25,
            coat: 0.8,
            coat_roughness: 0.2,
            coat_ior: 1.333,
            sheen: [0.05, 0.1, 0.15],
            sheen_roughness: 0.4,
            transport: Transport::Medium,
            through: [0.85, 0.45, 0.05],
            thin_spread: 0.9,
            depth: 12.5,
            scatter: [8.0, 5.0, 2.0],
            g: -0.25,
            film_nm: 320.5,
            emission: [3000.0, 900.0, 40.0],
            cavity: 0.75,
            cover: 2,
            two_sided: true,
            wet_mask: true,
            fibre: true,
            pulse: true,
            texture: [texture_slot(17, 1, [1, 0]), texture_slot(18, 0, [2, 1]), NO_TEXTURE, texture_slot(0xFFFFE, 7, [1, 1])],
            height: Height { slot: 42, scale: 4.0, mid: 0.5, mode: HeightMode::Parallax },
            ..Surface::default()
        }
    }

    /// The art's two colours are held to half a step of the range they need, and a metal's own reflectance keeps its word.
    #[test]
    fn an_arts_colour_is_held_to_its_steps() {
        for (gain, base, step) in [([1.0, 0.5, -1.0], [0.0, 0.3, 1.0], 1.0f32), ([1.6, 0.2, 0.0], [-0.502, 0.1, 0.0], 2.0), ([2.0, 4.0, 1.0], [0.5; 3], 4.0), ([8.0, 1.0, 9.0], [-7.0, 0.0, 0.0], 8.0)] {
            let s = Surface { art: ArtColour { gain, base, vertex_on_map: step == 2.0, vertex_on_base: step == 4.0, detail: if step == 8.0 { 5.0 / 31.0 } else { 1.0 } }, ..Surface::default() };
            let back = SurfaceRecord::pack(&s).unpack();
            for (want, got) in gain.iter().chain(&base).zip(back.art.gain.iter().chain(&back.art.base)) {
                assert!((want.clamp(-8.0, 8.0) - got).abs() <= step * 0.5 / 511.0 + 1e-6, "{want} is held as {got}");
            }
            assert_eq!((back.art.vertex_on_map, back.art.vertex_on_base, back.f0), (step == 2.0, step == 4.0, [0.0; 3]));
            // The map's strength is beside the normal map's slot, 0 where it is whole (pbr_tests.cpp holds the same word).
            let word = SurfaceRecord::pack(&s).words[13];
            assert_eq!((word, back.texture), (if step == 8.0 { 0xD00F_FFFF } else { NO_TEXTURE }, [NO_TEXTURE; 4]));
            assert!((back.art.detail - s.art.detail).abs() < 1e-6);
        }
        let gold = Surface { metalness: 1.0, f0: [1.0, 0.78, 0.34], art: ArtColour { base: [0.5; 3], ..ArtColour::MAP }, ..Surface::default() };
        let back = SurfaceRecord::pack(&gold).unpack();
        assert!(back.f0.iter().zip(gold.f0).all(|(a, b)| (a - b).abs() < 0.002) && back.art == ArtColour::MAP);
    }

    /// A thick liquid lies in the upper half of a height word that names no map, and nowhere else in the record; with a
    /// pack's height map it gives way. rt_thick.hlsli reads the same bits (thick_kind, thick_level_of).
    #[test]
    fn a_thick_liquid_is_named_beside_no_height_map() {
        let set = Overrides::parse("thick=slime:1:0.15").unwrap();
        let of = set.thick.unwrap();
        let (none, slime) = (Surface::default(), Surface { thick: Some(of), ..Surface::default() });
        let (a, b) = (SurfaceRecord::pack(&none), SurfaceRecord::pack(&slime));
        assert_eq!((a.words[15], b.words[15], &a.words[..15]), (0x2000_FFFF, 0x0BF1_FFFF, &b.words[..15]));
        assert_eq!((a.unpack().thick, b.unpack().height), (None, none.height));
        let back = b.unpack().thick.unwrap();
        assert!(back.kind == ThickKind::Slime && back.hollow == 1.0 && (back.ridge - 0.15).abs() < 0.5 / 31.0 + 1e-6);
        let mapped = Surface { height: Height { slot: 42, scale: 4.0, mid: 0.5, mode: HeightMode::Parallax }, ..slime };
        assert_eq!(SurfaceRecord::pack(&mapped), SurfaceRecord::pack(&Surface { thick: None, ..mapped }));
        for (name, kind) in THICK_KINDS {
            let t = Thick { kind, hollow: 0.0, ridge: 1.0 };
            assert_eq!((Thick::parse(&format!("{name}:0:1")), Thick::of_word(t.word())), (Some((t, None)), Some(t)));
        }
        for (text, kind) in [("ice", ThickKind::Ice), ("ice-white", ThickKind::IceWhite)] {
            let bare = Thick { kind, hollow: 0.0, ridge: 0.0 };
            assert_eq!((Thick::parse(text), Thick::of_word(bare.word())), (Some((bare, None)), Some(bare)), "ice needs no picture");
        }
        assert_eq!(Overrides::parse("thick=dark-matter:1:0.47:B_Numa").unwrap().thick_picture.as_deref(), Some("B_Numa"));
        let honey = Overrides::parse("thick=honey:0.58:0.77").unwrap().thick.unwrap();
        assert_eq!((honey.kind, honey.word() >> 16 & 15, Thick::of_word(honey.word()).unwrap().kind), (ThickKind::Honey, 4, ThickKind::Honey));
        for bad in ["thick=water:0:1", "thick=slime", "thick=slime:0:2", "thick=slime:0.5:0.51", "thick=slime:0:1:", "thick=slime:0:1:a:b", "thick=slime:NaN:1"] {
            assert!(Overrides::parse(bad).is_err(), "{bad} is taken");
        }
    }

    /// Writes surface_record_golden.txt anew (`cargo test -- --ignored write_the_golden_records`) after the layout or a
    /// substance is changed on purpose; the C++ test reads the same file.
    #[test]
    #[ignore = "writes surface_record_golden.txt"]
    fn write_the_golden_records() {
        let substances = Substances::parse(include_str!("../../data/substances.tsv")).unwrap();
        let mut text = String::from("# A surface's name and its record's sixteen words: materials_table.rs and surface_record.h both make these.\n");
        for name in substances.iter().map(|s| s.name.as_str()).chain(["every field"]) {
            let words = SurfaceRecord::pack(&golden_surface(&substances, name)).words.map(|w| format!("{w:08x}")).join(" ");
            text.push_str(&format!("{name}\t{words}\n"));
        }
        std::fs::write(concat!(env!("CARGO_MANIFEST_DIR"), "/../../runtime/src/render/pbr/surface_record_golden.txt"), text).unwrap();
    }

    /// A row's `under=` colours a grey picture and leaves its bright colours their hue (the penguin coach: a slate body,
    /// a yellow face patch).
    #[test]
    fn a_colour_under_a_steep_line_never_blackens_its_dark_corners() {
        // Freezeflame's snow terrace as cooked: a steep line, map and base both times the corners' colour.
        let snow = ArtColour { gain: [7.311, 7.577, 8.0], base: [-6.137, -6.356, -6.622], vertex_on_map: true, vertex_on_base: true, detail: 1.0 };
        let over = snow.over([0.30, 0.22, 0.10]);
        for corner in [1.0, 0.8, 0.6, 0.4] {
            let (was, is) = (snow.at([0.94; 3], [corner; 3]), over.at([0.94; 3], [corner; 3]));
            assert!((0..3).all(|k| is[k] >= was[k]), "corner {corner}: {was:?} fell to {is:?}");
        }
        // A base that adds is the same at every corner, as it was.
        let plain = ArtColour { vertex_on_base: true, vertex_on_map: true, base: [0.1; 3], ..ArtColour::MAP };
        assert!(!plain.over([0.1; 3]).vertex_on_base);
    }

    #[test]
    fn a_colour_under_the_art_turns_grey_and_keeps_yellow() {
        let art = ArtColour { gain: [0.969; 3], ..ArtColour::MAP }.over([0.0, 0.004, 0.075]);
        let hue = |c: [f64; 3]| {
            let (most, least) = (c[0].max(c[1]).max(c[2]), c[0].min(c[1]).min(c[2]));
            let d = most - least;
            let h = if most == c[0] { (c[1] - c[2]) / d } else if most == c[1] { 2.0 + (c[2] - c[0]) / d } else { 4.0 + (c[0] - c[1]) / d };
            (60.0 * h.rem_euclid(6.0), d / most)
        };
        let shown = |texel: [f64; 3]| art.at(texel.map(|v| v / 255.0), [1.0; 3]).map(encoded);
        let (h, s) = hue(shown([72.0; 3]));
        assert!((220.0..=240.0).contains(&h) && (0.25..=0.4).contains(&s), "the grey body: hue {h:.0}, saturation {s:.2}");
        let yellow = [200.0, 168.0, 8.0];
        let (was, now) = (hue(yellow.map(|v| v / 255.0)).0, hue(shown(yellow)).0);
        assert!((was - now).abs() <= 15.0, "the face patch: hue {was:.0} to {now:.0}");
    }

    /// The cake's swirl on Toy Time: dark chocolate, ground and marbling, in the light and in the shade its corners are painted with. Over a
    /// lighter `under=` the painted shade kept that colour whole and turned the swirl grey and olive, and a cream's range made milk of it.
    #[test]
    fn the_cakes_swirl_is_dark_chocolate_in_light_and_shade() {
        let shipped = shipped().unwrap();
        let row = shipped.materials.row(0xa74e_d90e_1c07_57ca, "choconveyorplaneta", "cream06_v").expect("the swirl's row");
        let of = shipped.substances.get(&row.substance).expect("its substance");
        assert!(of.albedo[0] <= 0.03 && of.albedo[1] >= 0.2, "a dark thing's range: {:?}", of.albedo);
        let art = ArtColour { vertex_on_map: true, ..ArtColour::MAP }.over(row.set.under.unwrap());
        for texel in [[96.0, 0.0, 0.0], [144.0, 32.0, 0.0]] {
            for corner in [1.0, 0.3] {
                let shown = art.at(texel.map(|v: f64| v / 255.0), [corner; 3]).map(|v| encoded(v) * 255.0);
                assert!(shown[0] > 1.25 * shown[1] && shown[1] >= shown[2] && shown[2] < 30.0, "{texel:?} at {corner}: {shown:?}");
            }
        }
    }
}
