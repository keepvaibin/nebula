//! A stage's fluid pak, NFLD v1 (audit 03 §4, §5.1, T10, T13, T14): every body FluidBodies.tsv describes (its kind,
//! frame and analytic size, its medium's optics, its waves' spectrum, its IceStep hosting, its rail and its waterfall
//! ribbon) and the bed depth fields under the planar bodies, in one versioned little-endian file the engine maps and
//! reads in place (runtime/src/render/water/water_pak.cpp: no copy, no parse beyond the validation).
//!
//! The file. Every section starts on a 16-byte boundary and every record is a multiple of 16 bytes:
//!
//! ```text
//!   header      96 bytes   magic "NFLD", version 1, flags (bit 0: the mobile tier), header bytes (96), file bytes,
//!                          body count, rail point count, field count, the stage's water clear (f32), the depth texels'
//!                          bytes, the four section offsets (bodies, rails, fields, data), a CRC-32 (IEEE 802.3) of the
//!                          whole file with these four bytes taken as zero, 0, then the stage's name (31 ASCII bytes at
//!                          most, the rest zero)
//!   bodies      256 bytes each (BODY_BYTES; the layout at `put_body`)
//!   rail points 80 bytes each: three points (the point and its two controls) and the eight point_arg values
//!   fields      96 bytes each: body, width, height, coarse width and height, coarse factor, texel, depth quantum,
//!                          origin, u, v, up, the fine and coarse texels' offsets
//!   data        each field's fine texels then its coarse texels, u16 each, each run from a 16-byte boundary
//! ```
//!
//! Canonical form. Every padding byte is zero and every section follows the one before at its first 16-byte boundary, so
//! a pack has exactly one encoding: `read` refuses any other, and `write(read(bytes)) == bytes` for every file `read`
//! accepts. The writer is deterministic (no map order, no time, no host state): the same stage gives the same bytes.
//!
//! The budgets. A stage's depth texels are held to 8 MiB on desktop and 2 MiB on mobile (fluid_bodies.rs's cook makes
//! them fit; the writer and the reader both refuse a pack past its tier's).

use super::fluid_bodies::{per_unit, BodyKind, DepthField, FluidClass, StageFluids, COARSE_FACTOR, DESKTOP_DEPTH_BYTES, MOBILE_DEPTH_BYTES};
use std::fmt;

// The packs of every stage in the game's store, with their SHA-256 manifest (fluid_embed.rs).
#[path = "fluid_embed.rs"]
pub mod embed;

pub const MAGIC: [u8; 4] = *b"NFLD";
/// The last layer a body may name (LayerAE: StageDataHolder.cpp cLayerDirName).
pub const LAYER_MOST: u8 = 31;

/// A zone's hash in the scenario key: FNV-1a 32 (offset 2166136261, prime 16777619) of its name as the stage's
/// StageObjInfo row gives it (the stage's own name for itself), ASCII letters lower-cased.
pub fn zone_hash(name: &str) -> u32 {
    name.bytes().fold(2_166_136_261u32, |h, c| (h ^ u32::from(c.to_ascii_lowercase())).wrapping_mul(16_777_619))
}

/// A layer folder's index in the scenario key: common 0, layera 1 ... layerz 26, layeraa 27 ... layerae 31; None for
/// any other name.
pub fn layer_index(layer: &str) -> Option<u8> {
    let l = layer.to_ascii_lowercase();
    if l == "common" {
        return Some(0);
    }
    let letters = l.strip_prefix("layer")?.as_bytes();
    let index = match letters {
        [a] if a.is_ascii_lowercase() => 1 + (a - b'a'),
        [b'a', b] if (b'a'..=b'e').contains(b) => 27 + (b - b'a'),
        _ => return None,
    };
    Some(index)
}
/// 2: each body names its zone and layer (the scenario key, agreed with Agent 1 12-17), 240 -> 256 bytes.
pub const VERSION: u32 = 2;
pub const ALIGN: usize = 16;
pub const HEADER_BYTES: usize = 96;
pub const BODY_BYTES: usize = 256;
pub const RAIL_POINT_BYTES: usize = 80;
pub const FIELD_BYTES: usize = 96;
/// The stage name's room in the header (the last byte always zero).
pub const NAME_BYTES: usize = 32;
/// Header flag: the pack holds the mobile tier's depth fields.
pub const FLAG_MOBILE: u32 = 1;
/// A depth texel's unit: a quarter unit (fluid_bodies.rs's bake).
pub const DEPTH_QUANTUM: f32 = 0.25;
/// The ribbon of a body that is no fall.
pub const NO_FALL: PackFall = PackFall { lip: [[0.0; 3]; 2], drop: 0.0, width: 0.0, v0: 0.0, scroll: [0.0; 2], aeration_length: 0.0, down: [0.0; 3] };
/// A body with no depth field.
pub const NO_FIELD: u32 = u32::MAX;
/// The header's checksum field.
const CRC_AT: usize = 56;

// Body flags.
pub const BODY_ICESTEP: u32 = 1 << 0;
pub const BODY_PHYSICS_OWNER: u32 = 1 << 1;
pub const BODY_FALL: u32 = 1 << 2;
pub const BODY_RAIL: u32 = 1 << 3;
pub const BODY_RAIL_CLOSED: u32 = 1 << 4;
const BODY_FLAGS: u32 = BODY_ICESTEP | BODY_PHYSICS_OWNER | BODY_FALL | BODY_RAIL | BODY_RAIL_CLOSED;

/// The open sea's wave spectrum (JONSWAP with cos^2s spreading over three Tessendorf cascades, audit 03 §5.3): the
/// engine's WaveSpectrum defaults (runtime/include/galaxy/render/water/water_types.h), which a body takes at its waves
/// share. Units: centimetres and seconds.
pub const WAVE_WIND_SPEED: f32 = 900.0;
pub const WAVE_FETCH: f32 = 300_000.0;
pub const WAVE_PEAK_ENHANCEMENT: f32 = 3.3;
pub const WAVE_SPREAD: f32 = 8.0;
pub const WAVE_CHOPPINESS: f32 = 0.8;
/// A lagoon's (rt_stages.tsv water lagoon: Beach Bowl, Sea Slide, the surfing slides): a light breeze over a short reach of
/// sheltered water, so its wind sea stands a little over a tenth of Mario from trough to crest (6 m/s over 1.5 km) where the
/// open sea's is a sixth, and the swell a body draws (runtime water_waves.h kSwell) carries the rest of its motion.
pub const LAGOON_WIND_SPEED: f32 = 600.0;
pub const LAGOON_FETCH: f32 = 150_000.0;
/// The wind and reach over a stage's water, by its kind.
pub fn sea_state(stage: &str) -> (f32, f32) {
    if super::rt_data::shipped_water(stage) == "lagoon" {
        (LAGOON_WIND_SPEED, LAGOON_FETCH)
    } else {
        (WAVE_WIND_SPEED, WAVE_FETCH)
    }
}
/// The cascades' tiles, incommensurate so no repeat lines up (water_types.h WaveSpectrum::kTiles).
pub const WAVE_TILES: [f32; 3] = [1931.0, 397.0, 83.0];
/// An IceStep tile's radius (IceStep.cpp: 90 x its scale, 1 for Ice Mario's steps).
pub const ICESTEP_RADIUS: f32 = 90.0;
/// A fall's aeration length L_a (§6.3: a(s) = 1 - exp(-s / L_a); water_types.h WaterfallRibbonDesc).
pub const FALL_AERATION_LENGTH: f32 = 400.0;

/// The depth fields' tier.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Tier {
    Desktop,
    Mobile,
}

impl Tier {
    pub fn budget(self) -> usize {
        match self {
            Tier::Desktop => DESKTOP_DEPTH_BYTES,
            Tier::Mobile => MOBILE_DEPTH_BYTES,
        }
    }
    fn flags(self) -> u32 {
        match self {
            Tier::Desktop => 0,
            Tier::Mobile => FLAG_MOBILE,
        }
    }
}

/// A body's wave spectrum (the engine's WaveSpectrum at the body's share).
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct PackWaves {
    pub wind_speed: f32,
    pub fetch: f32,
    /// Radians in the body's (side, front) plane.
    pub direction: f32,
    pub peak_enhancement: f32,
    pub spread: f32,
    pub choppiness: f32,
    pub tiles: [f32; 3],
}

/// A fall's ribbon (§6.1): the lip's two ends, its drop and width, its lip speed and art scroll, its aeration length.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct PackFall {
    pub lip: [[f32; 3]; 2],
    pub drop: f32,
    pub width: f32,
    pub v0: f32,
    pub scroll: [f32; 2],
    pub aeration_length: f32,
    /// The way down the fall (its placement's -up), unit.
    pub down: [f32; 3],
}

/// One body as the pack holds it.
#[derive(Clone, Debug, PartialEq)]
pub struct PackBody {
    pub kind: BodyKind,
    pub class: FluidClass,
    pub flags: u32,
    /// Its depth field's index in `FluidPack::fields`, NO_FIELD where it has none.
    pub field: u32,
    pub origin: [f32; 3],
    /// Side, up, front.
    pub axes: [[f32; 3]; 3],
    pub size: [f32; 3],
    pub waves: f32,
    pub area: f32,
    pub triangles: u32,
    pub ior: f32,
    /// Per unit (the stage's water clear taken).
    pub sigma_a: [f32; 3],
    pub sigma_s: [f32; 3],
    pub g: f32,
    pub spectrum: PackWaves,
    pub icestep_radius: f32,
    pub physics_count: u32,
    pub l_id: i32,
    /// The scenario key: its zone's hash (zone_hash) and its layer (layer_index).
    pub zone_hash: u32,
    pub layer: u8,
    /// Its rail's points: `FluidPack::rails[rail_first..rail_first + rail_count]`.
    pub rail_first: u32,
    pub rail_count: u32,
    /// The ribbon where flags has BODY_FALL (all zero otherwise).
    pub fall: PackFall,
}

#[derive(Clone, Copy, Debug, PartialEq)]
pub struct PackRailPoint {
    pub points: [[f32; 3]; 3],
    pub args: [i32; 8],
}

#[derive(Clone, Debug, PartialEq)]
pub struct PackField {
    pub body: u32,
    pub width: u32,
    pub height: u32,
    pub coarse_width: u32,
    pub coarse_height: u32,
    pub coarse_factor: u32,
    pub texel: f32,
    pub origin: [f32; 3],
    pub axis_u: [f32; 3],
    pub axis_v: [f32; 3],
    pub up: [f32; 3],
    pub fine: Vec<u16>,
    pub coarse: Vec<u16>,
}

impl PackField {
    pub fn bytes(&self) -> usize {
        2 * (self.fine.len() + self.coarse.len())
    }
}

/// A stage's pack, decoded.
#[derive(Clone, Debug, PartialEq)]
pub struct FluidPack {
    pub stage: String,
    pub tier: Tier,
    pub clarity: f32,
    pub bodies: Vec<PackBody>,
    pub rails: Vec<PackRailPoint>,
    pub fields: Vec<PackField>,
}

/// Why a pack was refused.
#[derive(Clone, Debug, PartialEq, Eq)]
pub enum PackError {
    TooSmall,
    BadMagic,
    BadVersion(u32),
    BadHeaderSize(u32),
    SizeMismatch { header: u32, actual: usize },
    BadChecksum { stored: u32, computed: u32 },
    BadFlags(u32),
    BadName,
    BadLayout(&'static str),
    BadPadding(usize),
    NonFinite(&'static str),
    BadBody { index: usize, what: &'static str },
    BadRail { index: usize, what: &'static str },
    BadField { index: usize, what: &'static str },
    OverBudget { bytes: usize, budget: usize },
    TooLarge(&'static str),
    BadLayer(String),
}

impl fmt::Display for PackError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            PackError::TooSmall => write!(f, "NFLD: shorter than its header"),
            PackError::BadMagic => write!(f, "NFLD: not an NFLD file"),
            PackError::BadVersion(v) => write!(f, "NFLD: version {v}, this reader knows {VERSION}"),
            PackError::BadHeaderSize(v) => write!(f, "NFLD: header of {v} bytes, not {HEADER_BYTES}"),
            PackError::SizeMismatch { header, actual } => write!(f, "NFLD: the header gives {header} bytes, the file has {actual}"),
            PackError::BadChecksum { stored, computed } => write!(f, "NFLD: checksum {stored:08x}, the bytes give {computed:08x}"),
            PackError::BadFlags(v) => write!(f, "NFLD: unknown flags {v:#x}"),
            PackError::BadName => write!(f, "NFLD: the stage name is not 1 to 31 ASCII bytes and zeros"),
            PackError::BadLayout(w) => write!(f, "NFLD: {w}"),
            PackError::BadPadding(at) => write!(f, "NFLD: a padding byte at {at} is not zero"),
            PackError::NonFinite(w) => write!(f, "NFLD: {w} is not finite"),
            PackError::BadBody { index, what } => write!(f, "NFLD: body {index}: {what}"),
            PackError::BadRail { index, what } => write!(f, "NFLD: rail point {index}: {what}"),
            PackError::BadField { index, what } => write!(f, "NFLD: depth field {index}: {what}"),
            PackError::OverBudget { bytes, budget } => write!(f, "NFLD: depth fields {bytes} bytes, past the tier's {budget}"),
            PackError::TooLarge(w) => write!(f, "NFLD: {w} past the format's u32 range"),
            PackError::BadLayer(l) => write!(f, "NFLD: a body from layer folder {l:?}, no layer of the scenario key"),
        }
    }
}

impl std::error::Error for PackError {}

// ---------------------------------------------------------------------------------------------------------------
// The checksum: CRC-32 (IEEE 802.3, reflected, polynomial 0xEDB88320), as zlib's crc32 and water_pak.cpp's.

const fn crc_table() -> [u32; 256] {
    let mut table = [0u32; 256];
    let mut i = 0;
    while i < 256 {
        let mut c = i as u32;
        let mut k = 0;
        while k < 8 {
            c = if c & 1 != 0 { 0xEDB8_8320 ^ (c >> 1) } else { c >> 1 };
            k += 1;
        }
        table[i] = c;
        i += 1;
    }
    table
}
const CRC_TABLE: [u32; 256] = crc_table();

/// CRC-32 of `bytes` with the header's checksum field taken as zero (when the slice covers it).
pub fn pack_crc(bytes: &[u8]) -> u32 {
    let mut c = 0xFFFF_FFFFu32;
    for (i, &b) in bytes.iter().enumerate() {
        let b = if (CRC_AT..CRC_AT + 4).contains(&i) { 0 } else { b };
        c = CRC_TABLE[((c ^ u32::from(b)) & 0xFF) as usize] ^ (c >> 8);
    }
    !c
}

/// Plain CRC-32 of `bytes` (the check value of "123456789" is 0xCBF43926).
pub fn crc32(bytes: &[u8]) -> u32 {
    let mut c = 0xFFFF_FFFFu32;
    for &b in bytes {
        c = CRC_TABLE[((c ^ u32::from(b)) & 0xFF) as usize] ^ (c >> 8);
    }
    !c
}

// ---------------------------------------------------------------------------------------------------------------
// Codes.

const KIND_CODES: [BodyKind; 12] = [
    BodyKind::Bowl,
    BodyKind::Ring,
    BodyKind::Sphere,
    BodyKind::Road,
    BodyKind::AreaBox,
    BodyKind::AreaSphere,
    BodyKind::AreaCylinder,
    BodyKind::Pool,
    BodyKind::River,
    BodyKind::Tunnel,
    BodyKind::Globe,
    BodyKind::Fall,
];
const CLASS_CODES: [FluidClass; 6] = [FluidClass::Water, FluidClass::Toxic, FluidClass::Lava, FluidClass::Honey, FluidClass::Quicksand, FluidClass::Mud];

/// The kind's code in the file (water_types.h FluidBodyKind's order).
pub fn kind_code(k: BodyKind) -> u32 {
    KIND_CODES.iter().position(|&c| c == k).unwrap() as u32
}
/// The class's code in the file (water_types.h FluidClass's order).
pub fn class_code(c: FluidClass) -> u32 {
    CLASS_CODES.iter().position(|&x| x == c).unwrap() as u32
}

fn align(n: usize) -> usize {
    n.div_ceil(ALIGN) * ALIGN
}

// ---------------------------------------------------------------------------------------------------------------
// From a cooked stage.

/// The pack of a cooked stage at a tier: its bodies in the cook's order, their optics per unit at the stage's water
/// clear, their rails, their falls, and that tier's depth fields.
pub fn from_stage(f: &StageFluids, tier: Tier) -> Result<FluidPack, PackError> {
    let fields_in: &[DepthField] = match tier {
        Tier::Desktop => &f.depth_desktop,
        Tier::Mobile => &f.depth_mobile,
    };
    let mut rails = Vec::new();
    let mut bodies = Vec::with_capacity(f.bodies.len());
    for (index, b) in f.bodies.iter().enumerate() {
        let (sigma_a, sigma_s) = per_unit(b.medium, f.clarity);
        let field = match fields_in.iter().position(|d| d.body == index) {
            Some(i) => u32::try_from(i).map_err(|_| PackError::TooLarge("field index"))?,
            None => NO_FIELD,
        };
        let mut flags = 0u32;
        if b.icestep {
            flags |= BODY_ICESTEP;
        }
        if !b.physics.is_empty() {
            flags |= BODY_PHYSICS_OWNER;
        }
        let rail_first = u32::try_from(rails.len()).map_err(|_| PackError::TooLarge("rail points"))?;
        let mut rail_count = 0u32;
        if let Some(rail) = &b.rail {
            flags |= BODY_RAIL;
            if rail.closed {
                flags |= BODY_RAIL_CLOSED;
            }
            for p in &rail.points {
                rails.push(PackRailPoint { points: p.points, args: p.args });
            }
            rail_count = u32::try_from(rail.points.len()).map_err(|_| PackError::TooLarge("rail points"))?;
        }
        let mut fall = NO_FALL;
        if let Some(d) = &b.fall {
            flags |= BODY_FALL;
            fall = PackFall { lip: d.lip, drop: d.drop, width: d.width, v0: d.v0, scroll: d.scroll, aeration_length: FALL_AERATION_LENGTH, down: d.down };
        }
        let share = b.waves.clamp(0.0, 1.0);
        let (wind_speed, fetch) = sea_state(&f.stage);
        bodies.push(PackBody {
            kind: b.kind,
            class: b.class,
            flags,
            field,
            origin: b.origin,
            axes: b.axes,
            size: b.size,
            waves: b.waves,
            area: b.area,
            triangles: b.triangles,
            ior: b.medium.ior,
            sigma_a,
            sigma_s,
            g: b.medium.g,
            spectrum: PackWaves {
                wind_speed,
                fetch,
                direction: 0.0,
                peak_enhancement: WAVE_PEAK_ENHANCEMENT,
                spread: WAVE_SPREAD,
                choppiness: WAVE_CHOPPINESS * share,
                tiles: WAVE_TILES,
            },
            icestep_radius: if b.icestep { ICESTEP_RADIUS } else { 0.0 },
            physics_count: u32::try_from(b.physics.len()).map_err(|_| PackError::TooLarge("physics links"))?,
            l_id: b.l_id,
            zone_hash: f.zones.get(b.zone).map_or(0, |z| zone_hash(&z.name)),
            layer: layer_index(&b.layer).ok_or_else(|| PackError::BadLayer(b.layer.clone()))?,
            rail_first: if rail_count == 0 { 0 } else { rail_first },
            rail_count,
            fall,
        });
    }
    let fields = fields_in
        .iter()
        .map(|d| -> Result<PackField, PackError> {
            Ok(PackField {
                body: u32::try_from(d.body).map_err(|_| PackError::TooLarge("field body"))?,
                width: d.width,
                height: d.height,
                coarse_width: d.coarse_width,
                coarse_height: d.coarse_height,
                coarse_factor: COARSE_FACTOR,
                texel: d.texel,
                origin: d.origin,
                axis_u: d.axis_u,
                axis_v: d.axis_v,
                up: d.up,
                fine: d.fine.clone(),
                coarse: d.coarse.clone(),
            })
        })
        .collect::<Result<Vec<_>, _>>()?;
    let pack = FluidPack { stage: f.stage.clone(), tier, clarity: f.clarity, bodies, rails, fields };
    validate(&pack)?;
    Ok(pack)
}

// ---------------------------------------------------------------------------------------------------------------
// Validation (the writer's and the reader's one rule set).

fn finite(v: &[f32], what: &'static str) -> Result<(), PackError> {
    if v.iter().all(|x| x.is_finite()) {
        Ok(())
    } else {
        Err(PackError::NonFinite(what))
    }
}

fn valid_name(name: &str) -> bool {
    !name.is_empty() && name.len() < NAME_BYTES && name.bytes().all(|b| b.is_ascii_graphic())
}

/// Everything a pack must hold to be written or read: a name, finite numbers, bodies whose rails and fields are in
/// range and whose flags agree with them, fields that name their body, sizes that agree with their texels, coarse
/// texels that are their blocks' deepest, and the tier's budget.
pub fn validate(p: &FluidPack) -> Result<(), PackError> {
    if !valid_name(&p.stage) {
        return Err(PackError::BadName);
    }
    if !(p.clarity.is_finite() && p.clarity > 0.0) {
        return Err(PackError::NonFinite("the water clear"));
    }
    for (index, b) in p.bodies.iter().enumerate() {
        let bad = |what| PackError::BadBody { index, what };
        if b.flags & !BODY_FLAGS != 0 {
            return Err(bad("unknown flags"));
        }
        for v in [&b.origin[..], &b.axes[0], &b.axes[1], &b.axes[2], &b.size, &b.sigma_a, &b.sigma_s, &b.spectrum.tiles, &b.fall.lip[0], &b.fall.lip[1], &b.fall.scroll, &b.fall.down] {
            finite(v, "a body's vector")?;
        }
        finite(
            &[b.waves, b.area, b.ior, b.g, b.spectrum.wind_speed, b.spectrum.fetch, b.spectrum.direction, b.spectrum.peak_enhancement, b.spectrum.spread, b.spectrum.choppiness, b.icestep_radius, b.fall.drop, b.fall.width, b.fall.v0, b.fall.aeration_length],
            "a body's scalar",
        )?;
        if !(b.ior >= 1.0) {
            return Err(bad("an index under 1"));
        }
        if !(-1.0..=1.0).contains(&b.g) {
            return Err(bad("an anisotropy outside -1 to 1"));
        }
        if b.sigma_a.iter().chain(&b.sigma_s).any(|&s| s < 0.0) {
            return Err(bad("a negative absorption or scattering"));
        }
        if !(0.0..=1.0).contains(&b.waves) {
            return Err(bad("a waves share outside 0 to 1"));
        }
        for a in &b.axes {
            let l = (a[0] * a[0] + a[1] * a[1] + a[2] * a[2]).sqrt();
            if (l - 1.0).abs() > 1e-3 {
                return Err(bad("an axis that is not unit"));
            }
        }
        if b.size.iter().any(|&s| s < 0.0) {
            return Err(bad("a negative size"));
        }
        let has_rail = b.flags & BODY_RAIL != 0;
        if has_rail != (b.rail_count > 0) || (!has_rail && (b.rail_first != 0 || b.flags & BODY_RAIL_CLOSED != 0)) {
            return Err(bad("its rail flags and its rail disagree"));
        }
        if u64::from(b.rail_first) + u64::from(b.rail_count) > p.rails.len() as u64 {
            return Err(bad("its rail runs past the rail points"));
        }
        let has_fall = b.flags & BODY_FALL != 0;
        if has_fall != (b.kind == BodyKind::Fall) {
            return Err(bad("a fall's ribbon on a body that is no fall, or a fall without one"));
        }
        if has_fall {
            if !(b.fall.drop > 0.0 && b.fall.width > 0.0 && b.fall.v0 >= 0.0 && b.fall.aeration_length > 0.0) {
                return Err(bad("a fall's drop, width, speed or aeration out of range"));
            }
            let d = b.fall.down;
            if ((d[0] * d[0] + d[1] * d[1] + d[2] * d[2]).sqrt() - 1.0).abs() > 1e-3 {
                return Err(bad("a fall's way down that is not unit"));
            }
        } else if b.fall != NO_FALL {
            return Err(bad("a ribbon on a body that is no fall"));
        }
        if (b.flags & BODY_ICESTEP != 0) != (b.icestep_radius > 0.0) {
            return Err(bad("its IceStep flag and radius disagree"));
        }
        if b.field != NO_FIELD {
            let Some(f) = p.fields.get(b.field as usize) else {
                return Err(bad("its depth field is past the fields"));
            };
            if f.body as usize != index {
                return Err(bad("its depth field names another body"));
            }
        }
    }
    let mut depth_bytes = 0usize;
    for (index, f) in p.fields.iter().enumerate() {
        let bad = |what| PackError::BadField { index, what };
        let Some(b) = p.bodies.get(f.body as usize) else {
            return Err(bad("its body is past the bodies"));
        };
        if b.field as usize != index {
            return Err(bad("its body does not name it"));
        }
        for v in [&f.origin, &f.axis_u, &f.axis_v, &f.up] {
            finite(v, "a field's vector")?;
        }
        if !(f.texel.is_finite() && f.texel > 0.0) {
            return Err(bad("a texel that is not above 0"));
        }
        if f.width == 0 || f.height == 0 || f.coarse_factor == 0 {
            return Err(bad("an empty size"));
        }
        if f.coarse_width != f.width.div_ceil(f.coarse_factor) || f.coarse_height != f.height.div_ceil(f.coarse_factor) {
            return Err(bad("a coarse size that is not the fine size over the coarse factor"));
        }
        let fine_n = f.width as u64 * f.height as u64;
        let coarse_n = f.coarse_width as u64 * f.coarse_height as u64;
        if f.fine.len() as u64 != fine_n || f.coarse.len() as u64 != coarse_n {
            return Err(bad("a texel count that is not its size"));
        }
        let (w, cw, k) = (f.width as usize, f.coarse_width as usize, f.coarse_factor as usize);
        let mut deepest = vec![0u16; f.coarse.len()];
        for (i, &d) in f.fine.iter().enumerate() {
            let c = (i / w / k) * cw + (i % w) / k;
            deepest[c] = deepest[c].max(d);
        }
        if deepest != f.coarse {
            return Err(bad("a coarse texel that is not its block's deepest"));
        }
        depth_bytes += f.bytes();
    }
    let budget = p.tier.budget();
    if depth_bytes > budget {
        return Err(PackError::OverBudget { bytes: depth_bytes, budget });
    }
    Ok(())
}

// ---------------------------------------------------------------------------------------------------------------
// Writing.

struct Out(Vec<u8>);

impl Out {
    fn u32(&mut self, v: u32) {
        self.0.extend_from_slice(&v.to_le_bytes());
    }
    fn i32(&mut self, v: i32) {
        self.0.extend_from_slice(&v.to_le_bytes());
    }
    fn f32(&mut self, v: f32) {
        self.0.extend_from_slice(&v.to_bits().to_le_bytes());
    }
    fn v3(&mut self, v: [f32; 3]) {
        for c in v {
            self.f32(c);
        }
    }
    fn pad_to(&mut self, at: usize) {
        debug_assert!(self.0.len() <= at);
        self.0.resize(at, 0);
    }
}

/// The body record (BODY_BYTES):
///
/// ```text
///     0 kind      4 class     8 flags     12 field
///    16 origin[3]                         28 waves
///    32 side[3]                           44 ior
///    48 up[3]                             60 g
///    64 front[3]                          76 area
///    80 size[3]                           92 triangles
///    96 sigma_a[3]                       108 rail first
///   112 sigma_s[3]                       124 rail count
///   128 wind speed  132 fetch  136 direction  140 peak enhancement
///   144 spread  148 choppiness  152 IceStep radius  156 physics count
///   160 tiles[3]                         172 l_id
///   176 lip[0][3]                        188 drop
///   192 lip[1][3]                        204 width
///   208 v0  212 scroll[2]                220 aeration length
///   224 down[3]                          236 zone hash
///   240 layer (byte)  241..256 zero
///
/// Its scenario key: the zone's hash (zone_hash: FNV-1a 32 of its lower-cased StageObjInfo name, the stage's own for
/// itself) and the layer folder it came from (layer_index: 0 Common, 1 LayerA ... 26 LayerZ, 27 LayerAA ... 31 LayerAE).
/// A body is live when the game's chosen scenario places that zone's layer (the frame list's zones, API 185).
/// ```
fn put_body(o: &mut Out, b: &PackBody) {
    let start = o.0.len();
    o.u32(kind_code(b.kind));
    o.u32(class_code(b.class));
    o.u32(b.flags);
    o.u32(b.field);
    o.v3(b.origin);
    o.f32(b.waves);
    o.v3(b.axes[0]);
    o.f32(b.ior);
    o.v3(b.axes[1]);
    o.f32(b.g);
    o.v3(b.axes[2]);
    o.f32(b.area);
    o.v3(b.size);
    o.u32(b.triangles);
    o.v3(b.sigma_a);
    o.u32(b.rail_first);
    o.v3(b.sigma_s);
    o.u32(b.rail_count);
    let s = &b.spectrum;
    for v in [s.wind_speed, s.fetch, s.direction, s.peak_enhancement, s.spread, s.choppiness, b.icestep_radius] {
        o.f32(v);
    }
    o.u32(b.physics_count);
    o.v3(s.tiles);
    o.i32(b.l_id);
    o.v3(b.fall.lip[0]);
    o.f32(b.fall.drop);
    o.v3(b.fall.lip[1]);
    o.f32(b.fall.width);
    o.f32(b.fall.v0);
    o.f32(b.fall.scroll[0]);
    o.f32(b.fall.scroll[1]);
    o.f32(b.fall.aeration_length);
    o.v3(b.fall.down);
    o.u32(b.zone_hash);
    o.u32(u32::from(b.layer));
    o.pad_to(start + BODY_BYTES);
    debug_assert_eq!(o.0.len() - start, BODY_BYTES);
}

fn put_rail(o: &mut Out, r: &PackRailPoint) {
    let start = o.0.len();
    for p in r.points {
        o.v3(p);
    }
    for a in r.args {
        o.i32(a);
    }
    o.pad_to(start + RAIL_POINT_BYTES);
}

/// The section offsets and the file's size for a pack's counts and fields.
struct Layout {
    bodies: usize,
    rails: usize,
    fields: usize,
    data: usize,
    runs: Vec<(usize, usize)>,
    end: usize,
}

fn layout(bodies: usize, rails: usize, fields: &[(usize, usize)]) -> Option<Layout> {
    let b_at = HEADER_BYTES;
    let r_at = b_at.checked_add(bodies.checked_mul(BODY_BYTES)?)?;
    let f_at = r_at.checked_add(rails.checked_mul(RAIL_POINT_BYTES)?)?;
    let d_at = f_at.checked_add(fields.len().checked_mul(FIELD_BYTES)?)?;
    let mut at = d_at;
    let mut runs = Vec::with_capacity(fields.len());
    for &(fine, coarse) in fields {
        let fine_at = at;
        at = align(fine_at.checked_add(fine.checked_mul(2)?)?);
        let coarse_at = at;
        at = align(coarse_at.checked_add(coarse.checked_mul(2)?)?);
        runs.push((fine_at, coarse_at));
    }
    Some(Layout { bodies: b_at, rails: r_at, fields: f_at, data: d_at, runs, end: at })
}

fn u32_of(v: usize, what: &'static str) -> Result<u32, PackError> {
    u32::try_from(v).map_err(|_| PackError::TooLarge(what))
}

/// The pack's bytes (NFLD v1, canonical). Refuses a pack `validate` refuses.
pub fn write(p: &FluidPack) -> Result<Vec<u8>, PackError> {
    validate(p)?;
    let counts: Vec<(usize, usize)> = p.fields.iter().map(|f| (f.fine.len(), f.coarse.len())).collect();
    let l = layout(p.bodies.len(), p.rails.len(), &counts).ok_or(PackError::TooLarge("the file"))?;
    let depth_bytes: usize = p.fields.iter().map(PackField::bytes).sum();
    let mut o = Out(Vec::with_capacity(l.end));
    o.0.extend_from_slice(&MAGIC);
    o.u32(VERSION);
    o.u32(p.tier.flags());
    o.u32(HEADER_BYTES as u32);
    o.u32(u32_of(l.end, "the file")?);
    o.u32(u32_of(p.bodies.len(), "the bodies")?);
    o.u32(u32_of(p.rails.len(), "the rail points")?);
    o.u32(u32_of(p.fields.len(), "the fields")?);
    o.f32(p.clarity);
    o.u32(u32_of(depth_bytes, "the depth texels")?);
    for at in [l.bodies, l.rails, l.fields, l.data] {
        o.u32(u32_of(at, "an offset")?);
    }
    o.u32(0); // the checksum, below
    o.u32(0);
    o.0.extend_from_slice(p.stage.as_bytes());
    o.pad_to(HEADER_BYTES);
    for b in &p.bodies {
        put_body(&mut o, b);
    }
    for r in &p.rails {
        put_rail(&mut o, r);
    }
    for (f, &(fine_at, coarse_at)) in p.fields.iter().zip(&l.runs) {
        let start = o.0.len();
        for v in [f.body, f.width, f.height, f.coarse_width, f.coarse_height, f.coarse_factor] {
            o.u32(v);
        }
        o.f32(f.texel);
        o.f32(DEPTH_QUANTUM);
        for v in [f.origin, f.axis_u, f.axis_v, f.up] {
            o.v3(v);
        }
        o.u32(u32_of(fine_at, "an offset")?);
        o.u32(u32_of(coarse_at, "an offset")?);
        o.pad_to(start + FIELD_BYTES);
    }
    debug_assert_eq!(o.0.len(), l.data);
    for (f, &(fine_at, coarse_at)) in p.fields.iter().zip(&l.runs) {
        o.pad_to(fine_at);
        for d in &f.fine {
            o.0.extend_from_slice(&d.to_le_bytes());
        }
        o.pad_to(coarse_at);
        for d in &f.coarse {
            o.0.extend_from_slice(&d.to_le_bytes());
        }
    }
    o.pad_to(l.end);
    let crc = pack_crc(&o.0);
    o.0[CRC_AT..CRC_AT + 4].copy_from_slice(&crc.to_le_bytes());
    Ok(o.0)
}

// ---------------------------------------------------------------------------------------------------------------
// Reading.

struct In<'a> {
    b: &'a [u8],
}

impl In<'_> {
    fn u32(&self, at: usize) -> u32 {
        u32::from_le_bytes(self.b[at..at + 4].try_into().unwrap())
    }
    fn i32(&self, at: usize) -> i32 {
        i32::from_le_bytes(self.b[at..at + 4].try_into().unwrap())
    }
    fn f32(&self, at: usize) -> f32 {
        f32::from_bits(self.u32(at))
    }
    fn v3(&self, at: usize) -> [f32; 3] {
        [self.f32(at), self.f32(at + 4), self.f32(at + 8)]
    }
    fn u16(&self, at: usize) -> u16 {
        u16::from_le_bytes(self.b[at..at + 2].try_into().unwrap())
    }
    fn zeros(&self, from: usize, to: usize) -> Result<(), PackError> {
        match self.b[from..to].iter().position(|&x| x != 0) {
            Some(i) => Err(PackError::BadPadding(from + i)),
            None => Ok(()),
        }
    }
}

fn read_body(r: &In, at: usize, index: usize) -> Result<PackBody, PackError> {
    let bad = |what| PackError::BadBody { index, what };
    r.zeros(at + 241, at + BODY_BYTES)?;
    let layer = r.b[at + 240];
    if layer > LAYER_MOST {
        return Err(bad("a layer past LayerAE"));
    }
    let kind = *KIND_CODES.get(r.u32(at) as usize).ok_or_else(|| bad("an unknown kind"))?;
    let class = *CLASS_CODES.get(r.u32(at + 4) as usize).ok_or_else(|| bad("an unknown class"))?;
    Ok(PackBody {
        kind,
        class,
        flags: r.u32(at + 8),
        field: r.u32(at + 12),
        origin: r.v3(at + 16),
        waves: r.f32(at + 28),
        axes: [r.v3(at + 32), r.v3(at + 48), r.v3(at + 64)],
        ior: r.f32(at + 44),
        g: r.f32(at + 60),
        area: r.f32(at + 76),
        size: r.v3(at + 80),
        triangles: r.u32(at + 92),
        sigma_a: r.v3(at + 96),
        rail_first: r.u32(at + 108),
        sigma_s: r.v3(at + 112),
        rail_count: r.u32(at + 124),
        spectrum: PackWaves {
            wind_speed: r.f32(at + 128),
            fetch: r.f32(at + 132),
            direction: r.f32(at + 136),
            peak_enhancement: r.f32(at + 140),
            spread: r.f32(at + 144),
            choppiness: r.f32(at + 148),
            tiles: r.v3(at + 160),
        },
        icestep_radius: r.f32(at + 152),
        physics_count: r.u32(at + 156),
        l_id: r.i32(at + 172),
        zone_hash: r.u32(at + 236),
        layer,
        fall: PackFall {
            lip: [r.v3(at + 176), r.v3(at + 192)],
            drop: r.f32(at + 188),
            width: r.f32(at + 204),
            v0: r.f32(at + 208),
            scroll: [r.f32(at + 212), r.f32(at + 216)],
            aeration_length: r.f32(at + 220),
            down: r.v3(at + 224),
        },
    })
}

/// A pack from its bytes. Refuses a file that is short, not NFLD, another version, the wrong size, a checksum that
/// does not match, an unknown flag, a stage name that is not 1 to 31 ASCII bytes, sections that are not where the
/// canonical layout puts them, a non-zero padding byte, and any pack `validate` refuses. What it accepts `write`
/// gives back byte for byte.
pub fn read(bytes: &[u8]) -> Result<FluidPack, PackError> {
    if bytes.len() < HEADER_BYTES {
        return Err(PackError::TooSmall);
    }
    let r = In { b: bytes };
    if bytes[..4] != MAGIC {
        return Err(PackError::BadMagic);
    }
    let version = r.u32(4);
    if version != VERSION {
        return Err(PackError::BadVersion(version));
    }
    let header = r.u32(12);
    if header as usize != HEADER_BYTES {
        return Err(PackError::BadHeaderSize(header));
    }
    let file_bytes = r.u32(16);
    if file_bytes as usize != bytes.len() {
        return Err(PackError::SizeMismatch { header: file_bytes, actual: bytes.len() });
    }
    let stored = r.u32(CRC_AT);
    let computed = pack_crc(bytes);
    if stored != computed {
        return Err(PackError::BadChecksum { stored, computed });
    }
    let flags = r.u32(8);
    if flags & !FLAG_MOBILE != 0 {
        return Err(PackError::BadFlags(flags));
    }
    let tier = if flags & FLAG_MOBILE != 0 { Tier::Mobile } else { Tier::Desktop };
    r.zeros(60, 64)?;
    let name_bytes = &bytes[64..HEADER_BYTES];
    let name_len = name_bytes.iter().position(|&b| b == 0).ok_or(PackError::BadName)?;
    r.zeros(64 + name_len, HEADER_BYTES).map_err(|_| PackError::BadName)?;
    let stage = std::str::from_utf8(&name_bytes[..name_len]).map_err(|_| PackError::BadName)?.to_string();
    if !valid_name(&stage) {
        return Err(PackError::BadName);
    }
    let (body_n, rail_n, field_n) = (r.u32(20) as usize, r.u32(24) as usize, r.u32(28) as usize);
    let clarity = r.f32(32);
    let depth_bytes = r.u32(36) as usize;
    let offsets = [r.u32(40) as usize, r.u32(44) as usize, r.u32(48) as usize, r.u32(52) as usize];
    // The records' counts must fit the file before any allocation follows them.
    let records = layout(body_n, rail_n, &[]).ok_or(PackError::BadLayout("the counts overflow"))?;
    let fields_end = records.fields.checked_add(field_n.checked_mul(FIELD_BYTES).ok_or(PackError::BadLayout("the counts overflow"))?).ok_or(PackError::BadLayout("the counts overflow"))?;
    if fields_end > bytes.len() {
        return Err(PackError::BadLayout("the records run past the file"));
    }
    if offsets != [records.bodies, records.rails, records.fields, fields_end] {
        return Err(PackError::BadLayout("a section is not where the canonical layout puts it"));
    }
    let mut bodies = Vec::with_capacity(body_n);
    for i in 0..body_n {
        bodies.push(read_body(&r, records.bodies + i * BODY_BYTES, i)?);
    }
    let mut rails = Vec::with_capacity(rail_n);
    for i in 0..rail_n {
        let at = records.rails + i * RAIL_POINT_BYTES;
        let mut args = [0i32; 8];
        for (k, a) in args.iter_mut().enumerate() {
            *a = r.i32(at + 36 + 4 * k);
        }
        r.zeros(at + 68, at + RAIL_POINT_BYTES)?;
        let p = PackRailPoint { points: [r.v3(at), r.v3(at + 12), r.v3(at + 24)], args };
        for v in p.points {
            finite(&v, "a rail point").map_err(|_| PackError::BadRail { index: i, what: "a point that is not finite" })?;
        }
        rails.push(p);
    }
    let mut fields = Vec::with_capacity(field_n);
    let mut expect_at = fields_end;
    for i in 0..field_n {
        let at = records.fields + i * FIELD_BYTES;
        let bad = |what| PackError::BadField { index: i, what };
        let (width, height, coarse_width, coarse_height) = (r.u32(at + 4), r.u32(at + 8), r.u32(at + 12), r.u32(at + 16));
        if r.f32(at + 28).to_bits() != DEPTH_QUANTUM.to_bits() {
            return Err(bad("a depth quantum that is not a quarter unit"));
        }
        r.zeros(at + 88, at + FIELD_BYTES)?;
        let fine_n = (width as u64).checked_mul(height as u64).ok_or_else(|| bad("a size that overflows"))?;
        let coarse_n = (coarse_width as u64).checked_mul(coarse_height as u64).ok_or_else(|| bad("a size that overflows"))?;
        let (fine_at, coarse_at) = (r.u32(at + 80) as usize, r.u32(at + 84) as usize);
        let fine_end = (fine_at as u64).checked_add(2 * fine_n).ok_or_else(|| bad("a run that overflows"))?;
        let coarse_end = (coarse_at as u64).checked_add(2 * coarse_n).ok_or_else(|| bad("a run that overflows"))?;
        if fine_at != expect_at || coarse_at as u64 != align(fine_end as usize) as u64 || coarse_end > bytes.len() as u64 {
            return Err(bad("its texels are not where the canonical layout puts them, or run past the file"));
        }
        r.zeros(expect_at.min(fine_at), fine_at)?;
        r.zeros(fine_end as usize, coarse_at)?;
        let fine = (0..fine_n as usize).map(|k| r.u16(fine_at + 2 * k)).collect();
        let coarse = (0..coarse_n as usize).map(|k| r.u16(coarse_at + 2 * k)).collect();
        expect_at = align(coarse_end as usize);
        if expect_at > bytes.len() {
            return Err(bad("its texels' padding runs past the file"));
        }
        r.zeros(coarse_end as usize, expect_at)?;
        fields.push(PackField {
            body: r.u32(at),
            width,
            height,
            coarse_width,
            coarse_height,
            coarse_factor: r.u32(at + 20),
            texel: r.f32(at + 24),
            origin: r.v3(at + 32),
            axis_u: r.v3(at + 44),
            axis_v: r.v3(at + 56),
            up: r.v3(at + 68),
            fine,
            coarse,
        });
    }
    if expect_at != bytes.len() {
        return Err(PackError::BadLayout("bytes after the last field's texels"));
    }
    let pack = FluidPack { stage, tier, clarity, bodies, rails, fields };
    if pack.fields.iter().map(PackField::bytes).sum::<usize>() != depth_bytes {
        return Err(PackError::BadLayout("the header's depth bytes are not the fields'"));
    }
    validate(&pack)?;
    Ok(pack)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_crc_is_ieee() {
        assert_eq!(crc32(b"123456789"), 0xCBF4_3926);
        assert_eq!(crc32(b""), 0);
    }

    #[test]
    fn the_codes_follow_the_engines_enums() {
        assert_eq!(kind_code(BodyKind::Bowl), 0);
        assert_eq!(kind_code(BodyKind::Fall), 11);
        assert_eq!(class_code(FluidClass::Water), 0);
        assert_eq!(class_code(FluidClass::Mud), 5);
    }

    #[test]
    fn an_empty_stage_packs_to_its_header_alone() {
        let p = FluidPack { stage: "FileSelect".into(), tier: Tier::Desktop, clarity: 2200.0, bodies: vec![], rails: vec![], fields: vec![] };
        let bytes = write(&p).unwrap();
        assert_eq!(bytes.len(), HEADER_BYTES);
        assert_eq!(read(&bytes).unwrap(), p);
    }
}
